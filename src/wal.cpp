#include "wal.hpp"
#include "fault.hpp"
#include <fcntl.h>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace lsm {
namespace {
constexpr std::size_t max_batch = 32 * 1024 * 1024;
constexpr std::size_t max_ops = 65536;
}
WAL::WAL(const std::filesystem::path& dir, bool create)
    : path_(dir/"active.wal"),
      file_(path_, O_WRONLY|O_APPEND|(create ? O_CREAT|O_EXCL : 0)),
      size_(std::filesystem::file_size(path_)) {
    if (create) {
        file_.sync();
        io::sync_directory(dir);
    }
}

std::string WAL::encode(const std::vector<Mutation>& batch) {
    if (batch.empty() || batch.size() > max_ops)
        throw std::invalid_argument("invalid batch count");
    std::string body;
    for (const auto& op : batch) {
        body += io::encode({op.key, op.value});
        if (body.size() > max_batch) throw std::invalid_argument("batch exceeds 32 MiB");
    }
    std::string header = "WAL2";
    io::append32(header, body.size());
    io::append32(header, batch.size());
    io::append32(header, io::crc32(body));
    io::append32(header, io::crc32(header));
    return header + body;
}

void WAL::replay(SkipList& memtable, bool repair) {
    std::ifstream in(path_, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read WAL");
    std::uint64_t good = 0;
    while (good < size_) {
        if (size_ - good < 20) break;
        std::string header(20, 0);
        if (!io::exact(in, header.data(), 20) || header.substr(0,4) != "WAL2" ||
            io::crc32(header.substr(0,16)) != io::read32(header.data()+16))
            throw std::runtime_error("WAL header corruption");
        auto len = io::read32(header.data()+4);
        auto count = io::read32(header.data()+8);
        if (!count || count > max_ops || len > max_batch || len < count*13)
            throw std::runtime_error("invalid WAL batch size");
        if (size_ - good - 20 < len) break;
        std::string body(len, 0);
        if (!io::exact(in, body.data(), len) || io::crc32(body) != io::read32(header.data()+12))
            throw std::runtime_error("WAL batch corruption");
        std::istringstream rows(body);
        for (unsigned i=0; i<count; ++i) {
            Entry entry;
            if (io::read(rows, entry) != io::ReadStatus::record)
                throw std::runtime_error("invalid WAL mutation");
            memtable.upsert(std::move(entry));
        }
        if (rows.peek() != EOF) throw std::runtime_error("unexpected WAL data");
        ++recovered;
        good += 20 + len;
    }
    if (good != size_) {
        if (!repair) throw std::runtime_error("incomplete WAL tail");
        discarded = size_ - good;
        file_.truncate(good);
        file_.sync();
        size_ = good;
    }
}

void WAL::append(const std::string& frame, bool sync) {
    file_.write(frame);
    size_ += frame.size();
    if (sync) file_.sync();
    fault("wal_synced");
}
void WAL::reset() {
    file_.truncate(0);
    file_.sync();
    size_ = 0;
}
}
