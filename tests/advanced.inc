#include <atomic>
#include <chrono>
#include <iterator>
void batch_scan_checkpoint() {
    TempDir t;
    lsm::DB db(t.path/"db",options());
    db.write({{"a","1"},{"c","3"},{"b","2"},{"d","4"}});
    db.flush();
    db.write({{"a","old"},{"b",{}},{"a","new"},{"e","5"}});
    db.flush();
    db.write({{"c","updated"},{"d",{}},{"f",""}});
    lsm::Rows expected{{"a","new"},{"c","updated"},{"e","5"},{"f",""}};
    CHECK(db.scan("",{})==expected);
    CHECK(db.scan("b","f",1)==lsm::Rows({{"c","updated"}}));
    CHECK(db.scan("f","f").empty());
    CHECK(db.scan("",{},0).empty());
    db.verify();
    db.checkpoint(t.path/"copy");
    throws([&]{db.checkpoint(t.path/"copy");});
    db.erase("a");
    db.flush();
    db.compact();
    CHECK(!db.get("a") && !db.get("b"));
    lsm::DB copy(t.path/"copy");
    copy.verify();
    CHECK(copy.scan("",{})==expected);
}
void torn_batch() {
    TempDir t;
    auto path = t.path/"active.wal";
    { lsm::DB db(t.path); db.write({{"a","1"},{"b","2"},{"c","3"}}); }
    std::ifstream in(path,std::ios::binary);
    std::string bytes(std::istreambuf_iterator<char>{in},{});
    for (std::size_t cut=0; cut<bytes.size(); ++cut) {
        { std::ofstream out(path,std::ios::binary); out.write(bytes.data(),cut); }
        lsm::DB db(t.path,options());
        CHECK(db.scan("",{}).empty());
        CHECK(db.stats().discarded_tail_bytes==cut);
    }
    bytes[4]^=1;
    { std::ofstream out(path,std::ios::binary); out<<bytes; }
    throws([&]{lsm::DB db(t.path);});
}
void fail_closed() {
    for (int mode=0; mode<5; ++mode) {
        TempDir t;
        { lsm::DB db(t.path); db.put("live","value"); db.flush(); }
        auto m=t.path/"MANIFEST";
        if (mode==0) fs::remove(m);
        if (mode==1) fs::remove(t.path/"active.wal");
        if (mode==2) { std::ofstream f(m,std::ios::app); f.put('!'); }
        for (const auto& file : fs::directory_iterator(t.path)) {
            if (file.path().extension()!=".sst") continue;
            if (mode==3) fs::remove(file.path());
            if (mode==4) {
                std::fstream f(file.path(),std::ios::binary|std::ios::in|std::ios::out);
                f.seekp(24); f.put('!');
            }
        }
        throws([&]{lsm::DB db(t.path);});
    }
}
void concurrency() {
    TempDir t;
    auto o=options(150);
    o.sync_writes=false;
    o.compaction_threshold=3;
    {
        lsm::DB db(t.path,o);
        std::atomic<bool> done{false}, bad{false};
        std::thread reader([&]{
            do {
                auto rows=db.scan("A","C");
                if (!rows.empty() && (rows.size()!=2 || rows[0].second!=rows[1].second)) bad=true;
                std::this_thread::sleep_for(std::chrono::microseconds(5));
            } while (!done);
        });
        for (int i=0; i<900; ++i) {
            auto v=std::to_string(i);
            db.write({{"A",v},{"B",v},{"k"+v,v}});
        }
        done=true;
        reader.join();
        CHECK(!bad && db.stats().compactions>0);
        db.verify();
    }
    lsm::DB check(t.path);
    CHECK(check.get("A")=="899" && check.get("B")=="899");
    for (int i=0;i<900;++i) CHECK(check.get("k"+std::to_string(i))==std::to_string(i));
}
#ifdef LSM_TEST_FAULTS
void error_windows() {
    for (const char* point : {"wal_synced","flush_published","manifest_synced",
                              "manifest_renamed","flush_committed"}) {
        TempDir t;
        {
            auto o=options(1);
            lsm::DB db(t.path,o);
            db.put("before","safe");
            ::setenv("LSM_FAIL_AT",point,1);
            throws([&]{db.write({{"a","1"},{"b","2"}});});
            ::unsetenv("LSM_FAIL_AT");
            throws([&]{db.put("later","blocked");});
            throws([&]{db.get("before");});
        }
        lsm::DB recovered(t.path,options());
        CHECK(recovered.get("before")=="safe" && !recovered.get("later"));
        CHECK(recovered.get("a")=="1" && recovered.get("b")=="2");
        recovered.verify();
    }
}
void crash_windows() {
    for (std::string point : {"wal_synced","flush_published","manifest_synced",
            "manifest_renamed","flush_committed","merge_published","merge_committed"}) {
        TempDir t;
        { lsm::DB db(t.path,options()); db.write({{"a","old"},{"b","old"}}); db.flush(); }
        auto pid=::fork();
        CHECK(pid>=0);
        if (pid==0) {
            ::setenv("LSM_CRASH_AT",point.c_str(),1);
            lsm::DB db(t.path,options());
            db.write({{"a","new"},{"b",{}},{"c","live"}});
            db.flush();
            db.compact();
            ::_exit(12);
        }
        int status=0;
        CHECK(::waitpid(pid,&status,0)==pid && WIFEXITED(status) && WEXITSTATUS(status)==86);
        lsm::DB db(t.path,options());
        db.verify();
        CHECK(db.get("a")=="new" && !db.get("b") && db.get("c")=="live");
        db.flush();
        db.compact();
        db.verify();
    }
}
#endif

void tiered_recovery() {
    TempDir t;
    auto o=options(512);
    o.compaction_threshold=4;
    o.sync_writes=false;
    std::map<std::string,std::string> model;
    std::mt19937 gen(717);
    for (int cycle=0; cycle<4; ++cycle) {
        lsm::DB db(t.path,o);
        for (int i=0; i<1200; ++i) {
            auto key=std::to_string(gen()%400);
            if (gen()%3==0) {
                db.erase(key);
                model.erase(key);
            } else {
                auto value=std::to_string(gen());
                db.put(key,value);
                model[key]=value;
            }
            if (i%113==0) {
                CHECK(db.scan("",{},500)==lsm::Rows(model.begin(),model.end()));
                db.verify();
            }
        }
        db.flush();
        CHECK(db.scan("",{},500)==lsm::Rows(model.begin(),model.end()));
    }
    lsm::DB db(t.path,o);
    db.compact();
    CHECK(db.scan("",{},500)==lsm::Rows(model.begin(),model.end()));
    throws([&]{ db.scan("",{},500,1); });
}
void rewrite_budget() {
    TempDir t;
    auto o=options(1024);
    o.sync_writes=false;
    o.compaction_threshold=4;
    lsm::DB db(t.path,o);
    for (int i=0; i<3500; ++i) db.put(std::to_string(i),std::string(100,'x'));
    db.flush();
    db.compact();
    auto s=db.stats();
    CHECK(s.flushes>300 && s.compactions>1);
    CHECK(s.bytes_compacted < 8*s.bytes_flushed);
    CHECK(db.scan("",{},4000).size()==3500);
}
