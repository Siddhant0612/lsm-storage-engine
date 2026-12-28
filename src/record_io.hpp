#pragma once
#include "lsm/skip_list.hpp"
#include <cstdint>
#include <filesystem>
#include <istream>
#include <string>

namespace lsm::io {
constexpr std::uint32_t max_payload = 16 * 1024 * 1024;
void append32(std::string&, std::uint32_t);
std::uint32_t read32(const char*);
std::uint32_t crc32(const std::string&);
bool exact(std::istream&, char*, std::streamsize);
enum class ReadStatus { record, eof, torn, table_end };
std::string encode(const Entry& entry);
ReadStatus read(std::istream& in, Entry& entry);
class File {
public:
    File() = default;
    File(const std::filesystem::path& path, int flags, unsigned mode = 0600);
    ~File();
    File(File&& other) noexcept;
    File& operator=(File&& other) noexcept;
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    int fd() const noexcept { return fd_; }
    void write(const std::string& bytes);
    void sync();
    void truncate(std::uint64_t size);
private:
    int fd_ = -1;
};
void sync_directory(const std::filesystem::path& path);
void fail_errno(const std::string& operation);
}
