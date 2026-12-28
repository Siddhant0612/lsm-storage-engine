#include "lsm/db.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <random>
#include <stdexcept>
#include <vector>
#include <unistd.h>

namespace fs=std::filesystem;
using Clock=std::chrono::steady_clock;
struct Temp {
    fs::path path;
    Temp(){
        auto pattern=(fs::temp_directory_path()/"lsmdb-bench-XXXXXX").string();
        auto* p=::mkdtemp(pattern.data());
        if(!p)throw std::runtime_error("mkdtemp failed");
        path=p;
    }
    ~Temp(){std::error_code ec;fs::remove_all(path,ec);}
};
template<class F> void run(const std::string& name,std::size_t n,F fn){
    std::vector<double> micros;micros.reserve(n);
    auto start=Clock::now();
    for(std::size_t i=0;i<n;++i){
        auto a=Clock::now();fn(i);auto b=Clock::now();
        micros.push_back(std::chrono::duration<double,std::micro>(b-a).count());
    }
    auto seconds=std::chrono::duration<double>(Clock::now()-start).count();
    std::sort(micros.begin(),micros.end());
    std::cout<<std::left<<std::setw(18)<<name<<std::right<<std::fixed<<std::setprecision(2)
             <<std::setw(14)<<n/seconds<<" op/s  p50 "<<micros[(n-1)/2]<<" us  p95 "<<micros[(n-1)*95/100]<<" us  p99 "<<micros[(n-1)*99/100]<<" us  max "<<micros.back()<<" us\n";
}
std::string key(std::size_t n){return "key-"+std::to_string(n);}
int main(int argc,char** argv){
    try{
        std::size_t n=1000;
        bool sync=true,seen_n=false;
        for(int i=1;i<argc;++i){
            std::string a=argv[i];
            if(a=="--no-sync")sync=false;
            else if(!seen_n && !a.empty() && a.find_first_not_of("0123456789")==std::string::npos){
                auto count=std::stoull(a);
                if(count==0 || count>10000000)throw std::invalid_argument("operation count out of range (1..10000000)");
                n=static_cast<std::size_t>(count);seen_n=true;
            }else throw std::invalid_argument("usage: lsm_bench [operations] [--no-sync]");
        }
        Temp t;
        lsm::Options o;o.sync_writes=sync;o.memtable_bytes=64*1024;o.compaction_threshold=8;
        lsm::DB db(t.path,o);
        std::string value(100,'x');
        std::cout<<"Operations per phase: "<<n<<" | value: 100 bytes | WAL fsync: "<<(sync?"ON":"OFF")<<"\n";
        run("Sequential PUT",n,[&](auto i){db.put(key(i),value);});
        db.flush();
        db.compact();
        std::mt19937_64 rng(42);
        run("Random GET hit",n,[&](auto){if(db.get(key(rng()%n))!=value)throw std::runtime_error("wrong read");});
        run("Random GET miss",n,[&](auto){if(db.get(key(n+rng()%n)))throw std::runtime_error("unexpected key");});
        run("Sequential DELETE",n,[&](auto i){db.erase(key(i));});
        db.flush();
        db.compact();
        auto s=db.stats();
        std::cout<<"Final SSTables: "<<s.sstables<<", disk table bytes: "<<s.sstable_bytes<<"\n";
        db.verify();
        std::cout<<"Flush output bytes: "<<s.bytes_flushed<<" | compaction output bytes: "<<s.bytes_compacted<<"\n";
        std::cout<<"Stalls: "<<s.stalls<<" | stall us: "<<s.stall_us<<" | flush us: "<<s.flush_us
                 <<" | merge us: "<<s.merge_us<<" | compaction/flush: "
                 <<double(s.bytes_compacted)/std::max<std::uint64_t>(s.bytes_flushed,1)<<"\n";
        std::cout<<"Microbenchmark only; cache, OS, disk and durability mode affect results.\n";
    }catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
