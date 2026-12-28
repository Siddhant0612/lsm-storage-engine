#include "lsm/db.hpp"
#include <algorithm>
#include <cctype>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace {
void help(){
    std::cout<<"PUT <key> <value> | GET <key> | DELETE <key>\n"
             <<"SCAN <start> <end> <limit> | CHECKPOINT <new-directory> | VERIFY\n"
             <<"BEGIN | COMMIT | ABORT | FLUSH | COMPACT | STATS | HELP | EXIT\n"
             <<"Wrap arguments containing spaces in double quotes.\n";
}
std::string arg(std::istringstream& in){
    std::string value;
    if(!(in>>std::quoted(value))) throw std::invalid_argument("missing/malformed argument");
    return value;
}
void end(std::istringstream& in){
    in>>std::ws;
    if(!in.eof()) throw std::invalid_argument("too many arguments");
}
std::size_t positive(const std::string& s){
    if(s.empty() || s.find_first_not_of("0123456789")!=std::string::npos)
        throw std::invalid_argument("expected a positive integer");
    auto n=std::stoull(s);
    if(!n || n>std::numeric_limits<std::size_t>::max()) throw std::invalid_argument("invalid size");
    return static_cast<std::size_t>(n);
}
}
int main(int argc,char** argv){
    try{
        std::filesystem::path path="data";
        lsm::Options options;
        bool has_path=false;
        for(int i=1;i<argc;++i){
            std::string a=argv[i];
            if(a=="--help"){
                std::cout<<"Usage: lsmdb [database-directory] [--memtable-bytes N] [--no-sync]\n";
                help(); return 0;
            } else if(a=="--memtable-bytes" && i+1<argc) options.memtable_bytes=positive(argv[++i]);
            else if(a=="--no-sync") options.sync_writes=false;
            else if(!has_path && !a.empty() && a[0]!='-'){path=a;has_path=true;}
            else throw std::invalid_argument("unknown or incomplete argument: "+a);
        }
        lsm::DB db(path,options);
        std::cout<<"LSMDB | "<<std::filesystem::absolute(path).string()<<"\n";
        if(!options.sync_writes) std::cout<<"WARNING: per-write fsync disabled; recent writes may be lost on system crash.\n";
        help();
        std::vector<lsm::Mutation> batch;
        bool batching=false;
        bool errors=false;
        std::string line;
        while(std::cout<<"> "<<std::flush,std::getline(std::cin,line)){
            try{
                std::istringstream in(line);
                std::string cmd;
                if(!(in>>cmd)) continue;
                std::transform(cmd.begin(),cmd.end(),cmd.begin(),[](unsigned char c){return std::toupper(c);});
                if(batching && cmd!="PUT" && cmd!="DELETE" && cmd!="DEL" &&
                   cmd!="COMMIT" && cmd!="ABORT")
                    throw std::invalid_argument("only PUT, DELETE, COMMIT and ABORT allowed in batch");
                if(cmd=="BEGIN"){
                    end(in); batching=true; std::cout<<"OK\n";
                } else if(cmd=="COMMIT" || cmd=="ABORT"){
                    end(in);
                    if(!batching) throw std::invalid_argument("no batch open");
                    if(cmd=="COMMIT") db.write(std::move(batch));
                    batch.clear(); batching=false; std::cout<<"OK\n";
                } else if(cmd=="SCAN"){
                    auto start=arg(in), stop=arg(in);
                    auto limit=positive(arg(in));end(in);
                    for(const auto& [k,v]:db.scan(start,stop,limit))
                        std::cout<<std::quoted(k)<<" "<<std::quoted(v)<<"\n";
                } else if(cmd=="CHECKPOINT"){
                    auto dest=arg(in);end(in);db.checkpoint(dest);std::cout<<"OK\n";
                } else if(cmd=="VERIFY"){
                    end(in);db.verify();std::cout<<"OK\n";
                } else if(cmd=="PUT"){
                    auto k=arg(in),v=arg(in);end(in);
                    if(batching){batch.push_back({k,v});std::cout<<"QUEUED\n";continue;}
                    db.put(std::move(k),std::move(v));std::cout<<"OK\n";
                } else if(cmd=="GET"){
                    auto k=arg(in);end(in);auto value=db.get(k);
                    if(value) std::cout<<std::quoted(*value)<<"\n"; else std::cout<<"KEY_NOT_FOUND\n";
                } else if(cmd=="DELETE" || cmd=="DEL"){
                    auto k=arg(in);end(in);
                    if(batching){batch.push_back({k,{}});std::cout<<"QUEUED\n";continue;}
                    db.erase(std::move(k));std::cout<<"OK\n";
                } else if(cmd=="FLUSH"){end(in);db.flush();std::cout<<"OK\n";}
                else if(cmd=="COMPACT"){end(in);db.compact();std::cout<<"OK\n";}
                else if(cmd=="STATS"){
                    end(in);auto s=db.stats();
                    std::cout<<"MemTable entries: "<<s.memtable_entries<<"\nMemTable estimated bytes: "<<s.memtable_bytes
                             <<"\nWAL bytes: "<<s.wal_bytes<<"\nSSTables: "<<s.sstables
                             <<"\nSSTable bytes: "<<s.sstable_bytes<<"\n"
                             <<"GET calls: "<<s.reads<<" | batches: "<<s.batches<<" | mutations: "<<s.mutations
                             <<" | flushes: "<<s.flushes<<" | compactions: "<<s.compactions
                             <<" | compacting: "<<s.compacting<<"\nRecovered batches: "<<s.recovered_batches
                             <<" | discarded tail bytes: "<<s.discarded_tail_bytes<<"\n";
                } else if(cmd=="HELP"){end(in);help();}
                else if(cmd=="EXIT" || cmd=="QUIT"){end(in);break;}
                else throw std::invalid_argument("unknown command. Type HELP.");
            }catch(const std::exception& e){errors=true;batching=false;batch.clear();std::cerr<<"ERROR: "<<e.what()<<"\n";}
        }
        if(batching){ std::cerr<<"Incomplete batch discarded\n";return 1; }
        return errors ? 1 : 0;
    }catch(const std::exception& e){std::cerr<<"FATAL: "<<e.what()<<"\n";return 1;}
}
