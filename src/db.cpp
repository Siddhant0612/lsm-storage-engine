#include "lsm/db.hpp"
#include "merge.hpp"
#include "wal.hpp"
#include "fault.hpp"
#include <algorithm>
#include <chrono>
#include <atomic>
#include <condition_variable>
#include <fcntl.h>
#include <limits>
#include <mutex>
#include <shared_mutex>
#include <stdexcept>
#include <sys/file.h>
#include <thread>

namespace lsm {
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
static std::uint64_t elapsed(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-start).count();
}
using Guard = std::unique_lock<std::shared_mutex>;

struct DB::Impl {
    fs::path dir;
    Options options;
    io::File lock;
    std::unique_ptr<WAL> wal;
    SkipList mem;
    Tables tables;
    std::uint64_t generation = 0;
    mutable std::shared_mutex mutex;
    std::condition_variable_any changed;
    std::thread worker;
    std::exception_ptr failure;
    bool stopping = false;
    Stats counters;
    std::atomic<std::uint64_t> reads{0};

    Impl(const fs::path& path, Options opt) : dir(fs::absolute(path)), options(opt) {
        if (!opt.memtable_bytes || opt.compaction_threshold == 1)
            throw std::invalid_argument("invalid capacity or compaction threshold");
        fs::create_directories(dir);
        lock = io::File(dir/"LOCK", O_CREAT|O_RDWR);
        if (::flock(lock.fd(), LOCK_EX|LOCK_NB) != 0) io::fail_errno("database lock unavailable");
        bool create = !fs::exists(dir/"MANIFEST");
        if (create) {
            for (const auto& f : fs::directory_iterator(dir))
                if (f.path().filename() != "LOCK")
                    throw std::runtime_error("missing v3 MANIFEST in nonempty directory");
        } else {
            tables = load_manifest(dir);
            for (const auto& t : tables) generation = std::max(generation,t->generation());
        }
        wal = std::make_unique<WAL>(dir,create);
        if (create) {
            commit_manifest(dir,tables);
            io::sync_directory(dir.parent_path());
        }
        // Stabilize any prior manifest rename before unlinking unreferenced runs.
        io::sync_directory(dir);
        wal->replay(mem);
        counters.recovered_batches = wal->recovered;
        counters.discarded_tail_bytes = wal->discarded;
        // Reclaim only engine-owned output names after validating live state.
        for (const auto& f : fs::directory_iterator(dir)) {
            auto name = f.path().filename().string();
            if (name.size()==32 && name.substr(28)==".tmp") name.resize(28);
            if (name.size()!=28 || name.substr(0,4)!="sst-" || name.substr(24)!=".sst" ||
                name.substr(4,20).find_first_not_of("0123456789")!=std::string::npos) continue;
            if (std::none_of(tables.begin(),tables.end(),[&](const auto& t) {
                    return t->path().filename() == f.path().filename();
                }) && f.is_regular_file()) fs::remove(f.path());
        }
        if (options.compaction_threshold) worker = std::thread([this]{ background(); });
    }

    ~Impl() {
        { Guard guard(mutex); stopping = true; changed.notify_all(); }
        if (worker.joinable()) worker.join();
    }
    void healthy() const {
        if (failure) std::rethrow_exception(failure);
    }
    void fail() {
        failure = std::current_exception();
        changed.notify_all();
    }
    std::uint64_t reserve_id() {
        if (generation == std::numeric_limits<std::uint64_t>::max())
            throw std::overflow_error("SSTable generation exhausted");
        return ++generation;
    }
    // Adjacent runs have a total age order. Carry the oldest complete
    // group into the next tier without touching unrelated generations.
    std::size_t candidate() const {
        const auto k = options.compaction_threshold;
        if (!k) return tables.size();
        std::size_t count=0;
        for (std::size_t i=0; i<tables.size(); ++i) {
            if (i && tables[i]->tier!=tables[i-1]->tier) count=0;
            if (++count==k) return i+1-k;
        }
        return tables.size();
    }
    void background() {
        Guard guard(mutex);
        for (;;) {
            changed.wait(guard,[&] {
                return stopping || failure || (!counters.compacting &&
                    candidate() != tables.size());
            });
            if (stopping || failure) return;
            try { merge_runs(guard,candidate(),options.compaction_threshold); }
            catch (...) { fail(); return; }
        }
    }
    void merge_runs(Guard& guard, std::size_t first, std::size_t count) {
        if (tables.empty()) return;
        auto start = Clock::now();
        Tables inputs(tables.begin()+first,tables.begin()+first+count);
        auto id = reserve_id();
        counters.compacting = true;
        try {
            guard.unlock();
            // No other merge can start. Foreground flushes only append runs.
            Merge stream(inputs);
            auto output = std::make_shared<SSTable>(
                SSTable::publish(dir,id,[&]{ return stream.next({},first!=0); }));
            output->tier = std::min(63u,inputs.front()->tier+1);
            fault("merge_published");
            guard.lock();
            healthy();
            Tables replacement(tables.begin(),tables.begin()+first);
            replacement.push_back(output);
            replacement.insert(replacement.end(),tables.begin()+first+inputs.size(),tables.end());
            commit_manifest(dir,replacement);
            tables.swap(replacement);
            fault("merge_committed");
            for (const auto& old : inputs) fs::remove(old->path());
            io::sync_directory(dir);
            ++counters.compactions;
            counters.merge_us += elapsed(start);
            counters.bytes_compacted += output->size();
            counters.compacting = false;
            changed.notify_all();
        } catch (...) {
            if (!guard.owns_lock()) guard.lock();
            counters.compacting = false;
            changed.notify_all();
            throw;
        }
    }
    void flush_locked() {
        if (!mem.size()) return;
        auto start = Clock::now();
        auto cursor = mem.lower_bound("");
        auto table = std::make_shared<SSTable>(SSTable::publish(dir,reserve_id(),
            [&]() -> std::optional<Entry> {
                if (!cursor.current()) return {};
                Entry row = *cursor.current();
                cursor.advance();
                return row;
            }));
        fault("flush_published");
        tables.push_back(table);
        commit_manifest(dir,tables);
        fault("flush_committed");
        wal->reset();
        mem.clear();
        ++counters.flushes;
        counters.flush_us += elapsed(start);
        counters.bytes_flushed += table->size();
        changed.notify_all();
    }
};

DB::DB(const fs::path& path, Options options) : impl_(std::make_unique<Impl>(path,options)) {}
DB::~DB() = default;

void DB::put(std::string key, std::string value) {
    write({{std::move(key),std::move(value)}});
}
void DB::erase(std::string key) { write({{std::move(key),std::nullopt}}); }

void DB::write(std::vector<Mutation> batch) {
    auto frame = WAL::encode(batch);
    auto& db = *impl_;
    Guard guard(db.mutex);
    auto threshold = db.options.compaction_threshold;
    // Give large promotions room to finish. Pace writes before reaching
    // the hard cap, releasing the lock so the worker can publish.
    auto backlog = [&](std::size_t factor) {
        return threshold && db.tables.size()/factor >= threshold &&
               db.candidate()!=db.tables.size();
    };
    if (backlog(4)) {
        auto start = Clock::now();
        db.changed.wait_for(guard, std::chrono::microseconds(50),
                            [&]{ return db.failure || !backlog(4); });
        db.changed.wait(guard,[&]{ return db.failure || !backlog(8); });
        ++db.counters.stalls;
        db.counters.stall_us += elapsed(start);
    }
    db.healthy();
    try {
        db.wal->append(frame,db.options.sync_writes);
        for (auto& op : batch) db.mem.upsert({std::move(op.key),std::move(op.value)});
        ++db.counters.batches;
        db.counters.mutations += batch.size();
        if (db.mem.bytes() >= db.options.memtable_bytes ||
            db.wal->size()/4 >= db.options.memtable_bytes) db.flush_locked();
    } catch (...) { db.fail(); throw; }
}

std::optional<std::string> DB::get(const std::string& key) const {
    auto& db = *impl_;
    std::shared_lock guard(db.mutex);
    db.healthy();
    ++db.reads;
    if (auto* e = db.mem.find(key)) return e->value;
    for (auto it=db.tables.rbegin(); it!=db.tables.rend(); ++it)
        if (auto e=(*it)->find(key)) return e->value;
    return {};
}

Rows DB::scan(const std::string& start, std::optional<std::string> end, std::size_t limit, std::size_t byte_limit) const {
    auto& db = *impl_;
    std::shared_lock guard(db.mutex);
    db.healthy();
    Rows result;
    Merge stream(db.tables,&db.mem,start);
    while (result.size() < limit) {
        auto row = stream.next(end);
        if (!row) break;
        auto cost = row->key.size()+row->value->size()+8;
        if (cost > byte_limit) throw std::length_error("scan byte limit");
        byte_limit -= cost;
        result.emplace_back(std::move(row->key),std::move(*row->value));
    }
    return result;
}

void DB::flush() {
    auto& db = *impl_;
    Guard guard(db.mutex);
    db.healthy();
    try { db.flush_locked(); }
    catch (...) { db.fail(); throw; }
}
void DB::compact() {
    auto& db = *impl_;
    Guard guard(db.mutex);
    db.changed.wait(guard,[&]{ return db.failure || !db.counters.compacting; });
    db.healthy();
    try { db.merge_runs(guard,0,db.tables.size()); }
    catch (...) { db.fail(); throw; }
}

void DB::verify() const {
    auto& db = *impl_;
    std::shared_lock guard(db.mutex);
    db.healthy();
    auto live = load_manifest(db.dir);
    if (live.size()!=db.tables.size()) throw std::runtime_error("table count mismatch");
    for (std::size_t i=0; i<live.size(); ++i)
        if (live[i]->generation()!=db.tables[i]->generation())
            throw std::runtime_error("table identity mismatch");
    WAL wal(db.dir,false);
    SkipList replay;
    wal.replay(replay,false);
    auto a = db.mem.lower_bound(""), b = replay.lower_bound("");
    while (a.current() && b.current()) {
        if (a.current()->key!=b.current()->key || a.current()->value!=b.current()->value)
            throw std::runtime_error("WAL and MemTable differ");
        a.advance();
        b.advance();
    }
    if (a.current() || b.current()) throw std::runtime_error("WAL count mismatch");
}

void DB::checkpoint(const fs::path& target) {
    auto& db = *impl_;
    Guard guard(db.mutex);
    db.healthy();
    auto dest = fs::absolute(target);
    if (fs::exists(dest)) throw std::invalid_argument("checkpoint destination exists");
    auto stage = dest;
    stage += ".partial";
    if (!fs::create_directory(stage)) throw std::runtime_error("checkpoint staging path exists");
    try {
        try { db.flush_locked(); }
        catch (...) { db.fail(); throw; }
        for (const auto& t : db.tables) {
            auto copy = stage/t->path().filename();
            fs::copy_file(t->path(),copy);
            io::File(copy,O_RDWR).sync();
        }
        WAL empty(stage,true);
        commit_manifest(stage,db.tables);
        load_manifest(stage);
        fs::rename(stage,dest);
        io::sync_directory(dest.parent_path());
    } catch (...) {
        std::error_code ec;
        fs::remove_all(stage,ec);
        throw;
    }
}
Stats DB::stats() const {
    auto& db = *impl_;
    std::shared_lock guard(db.mutex);
    db.healthy();
    auto s = db.counters;
    s.reads = db.reads.load();
    s.memtable_entries = db.mem.size();
    s.memtable_bytes = db.mem.bytes();
    s.wal_bytes = db.wal->size();
    s.sstables = db.tables.size();
    for (const auto& t : db.tables) s.sstable_bytes += t->size();
    return s;
}
}
