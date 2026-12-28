#include "lsm/db.hpp"
#include "lsm/skip_list.hpp"
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <stdexcept>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace fs=std::filesystem;
#define CHECK(condition) do{if(!(condition))throw std::runtime_error(std::string("check failed: ")+#condition+" at line "+std::to_string(__LINE__));}while(false)
struct TempDir {
    fs::path path;
    TempDir(){
        auto pattern=(fs::temp_directory_path()/"lsmdb-test-XXXXXX").string();
        auto* p=::mkdtemp(pattern.data());
        if(!p) throw std::runtime_error("mkdtemp failed");
        path=p;
    }
    ~TempDir(){std::error_code ec;fs::remove_all(path,ec);}
};
template<class Fn> void throws(Fn fn){
    bool caught=false;
    try{fn();}catch(const std::exception&){caught=true;}
    CHECK(caught);
}
lsm::Options options(std::size_t capacity=1024*1024){
    lsm::Options o;o.memtable_bytes=capacity;o.compaction_threshold=0;return o;
}
void skip_list(){
    lsm::SkipList list;
    for(int i=200;i>=0;--i)list.upsert({std::to_string(1000+i),"v"});
    CHECK(list.size()==201);
    CHECK(!list.find("missing"));
    CHECK(list.find("1000")->value=="v");
    list.upsert({"1000","longer"});
    CHECK(list.size()==201 && list.find("1000")->value=="longer");
    list.upsert({"1001",std::nullopt});
    CHECK(list.find("1001") && !list.find("1001")->value);
    auto rows=list.entries();
    for(std::size_t i=1;i<rows.size();++i) CHECK(rows[i-1].key<rows[i].key);
    list.clear();CHECK(list.size()==0 && list.bytes()==0 && !list.find("1000"));
}
void wal_reopen(){
    TempDir t;
    {
        lsm::DB db(t.path,options());
        db.put("a","one");db.put("a","two");db.put("","");db.put("gone","x");db.erase("gone");
        db.put(std::string("bin\0key",7),std::string("v\0x",3));
        CHECK(db.stats().sstables==0 && db.stats().wal_bytes>0);
    }
    {
        lsm::DB db(t.path,options());
        CHECK(db.get("a")=="two" && db.get("")=="");
        CHECK(!db.get("gone") && !db.get("not-present"));
        CHECK(db.get(std::string("bin\0key",7))==std::string("v\0x",3));
        db.flush();CHECK(db.stats().wal_bytes==0 && db.stats().sstables==1);
    }
    {lsm::DB db(t.path);CHECK(db.get("a")=="two" && !db.get("gone"));}
}
void abrupt_exit(){
    TempDir t;
    auto pid=::fork();CHECK(pid>=0);
    if(pid==0){
        try{lsm::DB db(t.path,options());db.put("durable","yes");db.put("second","yes");::_exit(0);}
        catch(...){::_exit(1);}
    }
    int status=0;
    CHECK(::waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==0);
    lsm::DB db(t.path);
    CHECK(db.get("durable")=="yes" && db.get("second")=="yes");
}
void torn_wal(){
    TempDir t;
    {lsm::DB db(t.path,options());db.put("good","value");}
    auto wal=t.path/"active.wal";
    auto good_bytes=fs::file_size(wal);
    {std::ofstream f(wal,std::ios::binary|std::ios::app);f.write("\x10\x00\x00",3);}
    {
        lsm::DB db(t.path,options());CHECK(db.get("good")=="value");
        CHECK(db.stats().wal_bytes==good_bytes);db.put("after","ok");
    }
    {lsm::DB db(t.path);CHECK(db.get("after")=="ok");}
    // Full header, incomplete payload.
    auto valid=fs::file_size(wal);
    {std::ofstream f(wal,std::ios::binary|std::ios::app);
     const char partial[]={10,0,0,0,0,0,0,0,1,2};f.write(partial,sizeof(partial));}
    {lsm::DB db(t.path);CHECK(db.stats().wal_bytes==valid && db.get("after")=="ok");}
}
void corrupt_wal(){
    TempDir t;
    {lsm::DB db(t.path,options());db.put("a","hello");}
    auto wal=t.path/"active.wal";
    {std::fstream f(wal,std::ios::binary|std::ios::in|std::ios::out);f.seekp(-1,std::ios::end);f.put('X');}
    throws([&]{lsm::DB db(t.path);});
}
void flush_index_compaction(){
    TempDir t;
    {
        lsm::DB db(t.path,options());
        for(int i=0;i<150;++i)db.put(std::to_string(1000+i),"old");
        db.flush();
        for(int i=0;i<150;++i)CHECK(db.get(std::to_string(1000+i))=="old");
        CHECK(!db.get("0999") && !db.get("9999") && !db.get("1010x"));
        db.put("1032","new");db.erase("1033");db.flush();
        db.put("1050","newest");db.erase("missing");db.flush();
        CHECK(db.stats().sstables==3);
        CHECK(db.get("1032")=="new" && !db.get("1033"));
        db.compact();
        CHECK(db.stats().sstables==1 && db.get("1050")=="newest" && !db.get("1033"));
    }
    {
        lsm::DB db(t.path);
        for(int i=0;i<150;++i){
            auto key=std::to_string(1000+i);
            if(i==33)CHECK(!db.get(key));
            else CHECK(db.get(key)==(i==32?"new":i==50?"newest":"old"));
        }
        CHECK(!db.get("missing"));db.put("1033","reborn");CHECK(db.get("1033")=="reborn");
    }
}
void interrupted_flush_and_compaction(){
    TempDir t;
    std::string snapshot;
    fs::path old;
    {
        lsm::DB db(t.path,options());
        db.put("x","old");db.put("y","old");db.flush();
        for(const auto& f:fs::directory_iterator(t.path))if(f.path().extension()==".sst")old=f.path();
        db.put("x","new");db.erase("y");
        {std::ifstream f(t.path/"active.wal",std::ios::binary);snapshot.assign(std::istreambuf_iterator<char>(f),{});}
        db.flush(); // simulate durable table publication but WAL reset did not happen
    }
    {std::ofstream f(t.path/"active.wal",std::ios::binary|std::ios::trunc);f.write(snapshot.data(),snapshot.size());}
    auto backup=t.path/"backup";
    fs::copy_file(old,backup);
    {lsm::DB db(t.path,options());CHECK(db.get("x")=="new");db.flush();db.compact();CHECK(db.stats().sstables==1);}
    // Simulate old table remaining after a completed compaction publication.
    fs::copy_file(backup,old);
    {lsm::DB db(t.path,options());CHECK(db.get("x")=="new" && !db.get("y"));db.compact();CHECK(db.stats().sstables==1);}
}
void corrupt_sstable(){
    TempDir t;
    {lsm::DB db(t.path);db.put("key","value");db.flush();}
    for(const auto& f:fs::directory_iterator(t.path)){
        if(f.path().extension()==".sst")fs::resize_file(f.path(),fs::file_size(f.path())-8);
    }
    throws([&]{lsm::DB db(t.path);});
}
void randomized(){
    TempDir t;
    auto o=options(400); o.compaction_threshold=4;o.sync_writes=false;
    std::map<std::string,std::string> model;
    std::mt19937 rng(42);
    for(int batch=0;batch<5;++batch){
        lsm::DB db(t.path,o);
        for(int i=0;i<400;++i){
            auto key=std::to_string(rng()%100);
            auto action=rng()%3;
            if(action==0){auto v=std::to_string(rng());db.put(key,v);model[key]=v;}
            else if(action==1){db.erase(key);model.erase(key);}
            else{auto it=model.find(key);auto actual=db.get(key);CHECK(it==model.end()?!actual:actual==it->second);}
        }
        if(batch%2==0)db.flush();
        for(int i=0;i<100;++i){
            auto k=std::to_string(i);auto it=model.find(k);auto v=db.get(k);
            CHECK(it==model.end()?!v:v==it->second);
        }
    }
}
void locking_and_threads(){
    TempDir t;
    auto o=options(1024);o.sync_writes=false;o.compaction_threshold=4;
    lsm::DB db(t.path,o);
    throws([&]{lsm::DB second(t.path);});
    std::vector<std::thread> threads;
    for(int j=0;j<4;++j)threads.emplace_back([&,j]{
        for(int i=0;i<100;++i){
            auto key=std::to_string(j)+":"+std::to_string(i);db.put(key,"v");
        }
    });
    for(auto& thread:threads)thread.join();
    for(int j=0;j<4;++j)for(int i=0;i<100;++i)CHECK(db.get(std::to_string(j)+":"+std::to_string(i))=="v");
}
void oversized_record(){
    TempDir t;
    lsm::DB db(t.path);
    throws([&]{db.put("key",std::string(16*1024*1024,'x'));});
    CHECK(db.stats().wal_bytes==0);
    db.put("ok","yes");CHECK(db.get("ok")=="yes");
}
#include "advanced.inc"
int main(){
    const std::pair<const char*,void(*)()> cases[]={
        {"tiered deletes, scans and repeated recovery",tiered_recovery},
        {"compaction rewrite budget",rewrite_budget},
        {"batch, range and checkpoint isolation",batch_scan_checkpoint},
        {"every incomplete batch prefix and damaged header",torn_batch},
        {"missing/corrupt live files",fail_closed},
        {"atomic reader visibility during background merges",concurrency},
#ifdef LSM_TEST_FAULTS
        {"injected storage errors and fail-stop behavior",error_windows},
        {"seven forced exit boundaries",crash_windows},
#endif
        {"skip-list insert, overwrite, order, tombstone",skip_list},
        {"WAL reopen and binary keys/values",wal_reopen},
        {"abrupt process exit recovery",abrupt_exit},
        {"torn WAL tail recovery",torn_wal},
        {"WAL checksum corruption rejected",corrupt_wal},
        {"SSTable indexing, overwrite and compaction",flush_index_compaction},
        {"interrupted flush and compaction simulation",interrupted_flush_and_compaction},
        {"missing SSTable footer rejected",corrupt_sstable},
        {"randomized operations against std::map",randomized},
        {"exclusive directory lock and concurrent writes",locking_and_threads},
        {"oversized input rejected safely",oversized_record},
    };
    int passed=0;
    for(const auto& [name,fn]:cases){
        try{fn();++passed;std::cout<<"PASS: "<<name<<"\n";}
        catch(const std::exception& e){std::cerr<<"FAIL: "<<name<<": "<<e.what()<<"\n";}
    }
    std::cout<<passed<<"/"<<std::size(cases)<<" tests passed\n";
    return passed==static_cast<int>(std::size(cases))?0:1;
}
