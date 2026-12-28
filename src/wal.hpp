#pragma once
#include "record_io.hpp"
#include "lsm/db.hpp"
namespace lsm {
class WAL {
public:
    WAL(const std::filesystem::path& dir, bool create);
    static std::string encode(const std::vector<Mutation>& batch);
    std::uint64_t recovered = 0, discarded = 0;
    void replay(SkipList& memtable, bool repair = true);
    void append(const std::string& frame, bool sync);
    void reset();
    std::uintmax_t size() const noexcept { return size_; }
private:
    std::filesystem::path path_;
    io::File file_;
    std::uintmax_t size_ = 0;
};
}
