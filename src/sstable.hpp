#pragma once
#include "record_io.hpp"
#include <fstream>
#include <functional>
#include <vector>
namespace lsm {
class SSTable {
public:
    unsigned tier = 0;
    SSTable(std::filesystem::path path, std::uint64_t generation);
    static std::filesystem::path path_for(const std::filesystem::path& dir,std::uint64_t generation);
    static SSTable publish(const std::filesystem::path& dir,std::uint64_t generation,
                           const std::function<std::optional<Entry>()>& next);
    // Outer optional: whether key exists; Entry::value: value or tombstone.
    std::optional<Entry> find(const std::string& key) const;
    const std::filesystem::path& path() const noexcept { return path_; }
    std::uint64_t generation() const noexcept { return generation_; }
    std::uintmax_t size() const noexcept { return file_bytes_; }
    class Cursor {
    public:
        explicit Cursor(const SSTable& table, const std::string& start = {});
        const std::optional<Entry>& current() const noexcept { return current_; }
        void advance();
    private:
        std::ifstream stream_;
        std::optional<Entry> current_;
    };
private:
    struct IndexEntry { std::string key; std::streamoff offset; };
    std::filesystem::path path_;
    std::uint64_t generation_;
    std::uintmax_t file_bytes_;
    std::vector<IndexEntry> index_;
    std::vector<std::uint64_t> bloom_;
    std::string min_key_,max_key_;
    void bloom_add(const std::string& key);
    bool bloom_maybe(const std::string& key) const;
};
}
