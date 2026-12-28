#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include <utility>

namespace lsm {
struct Mutation {
    std::string key;
    std::optional<std::string> value; // nullopt deletes
};
using Rows = std::vector<std::pair<std::string, std::string>>;
struct Options {
    std::size_t memtable_bytes = 4 * 1024 * 1024; // approximate logical bytes
    std::size_t compaction_threshold = 8;    // 0 disables automatic compaction
    bool sync_writes = true;                // fsync WAL before acknowledging mutations
};
struct Stats {
    std::uint64_t reads = 0, batches = 0, mutations = 0, flushes = 0, compactions = 0;
    std::uint64_t recovered_batches = 0, discarded_tail_bytes = 0;
    std::uint64_t bytes_flushed = 0, bytes_compacted = 0;
    std::uint64_t stalls = 0, stall_us = 0, merge_us = 0, flush_us = 0;
    bool compacting = false;
    std::size_t memtable_entries = 0;
    std::size_t memtable_bytes = 0;
    std::uintmax_t wal_bytes = 0;
    std::size_t sstables = 0;
    std::uintmax_t sstable_bytes = 0;
};
class DB {
public:
    explicit DB(const std::filesystem::path& directory, Options options = {});
    ~DB();
    DB(const DB&) = delete;
    DB& operator=(const DB&) = delete;
    void put(std::string key, std::string value);
    std::optional<std::string> get(const std::string& key) const;
    void erase(std::string key); // writes a tombstone, including for missing keys
    void write(std::vector<Mutation> batch);
    Rows scan(const std::string& start, std::optional<std::string> end,
              std::size_t limit = 1000, std::size_t byte_limit = std::size_t(-1)) const; // [start, end)
    void checkpoint(const std::filesystem::path& new_directory);
    void verify() const;
    void flush();
    void compact(); // compacts on-disk tables only
    Stats stats() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
