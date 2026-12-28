#include "manifest.hpp"
#include "fault.hpp"
#include <fcntl.h>
#include <set>
#include <sstream>

namespace lsm {
namespace fs = std::filesystem;
void commit_manifest(const fs::path& dir, const Tables& tables) {
    std::string bytes = "LSM3\n";
    for (const auto& table : tables)
        bytes += std::to_string(table->generation()) + " " + std::to_string(table->size()) + " " + std::to_string(table->tier) + "\n";
    io::append32(bytes, io::crc32(bytes));
    io::File out(dir/"MANIFEST.tmp", O_WRONLY|O_CREAT|O_TRUNC);
    out.write(bytes);
    out.sync();
    fault("manifest_synced");
    fs::rename(dir/"MANIFEST.tmp", dir/"MANIFEST");
    fault("manifest_renamed");
    io::sync_directory(dir);
}
Tables load_manifest(const fs::path& dir) {
    auto path = dir/"MANIFEST";
    auto n = fs::file_size(path);
    if (n < 9 || n > 64*1024*1024) throw std::runtime_error("invalid manifest size");
    std::ifstream in(path, std::ios::binary);
    std::string bytes(n, 0);
    if (!io::exact(in, bytes.data(), n) || bytes.substr(0,5) != "LSM3\n" ||
        io::crc32(bytes.substr(0,n-4)) != io::read32(bytes.data()+n-4))
        throw std::runtime_error("manifest integrity check failed");
    std::istringstream lines(bytes.substr(5,n-9));
    std::set<std::uint64_t> ids;
    Tables tables;
    std::string line;
    while (std::getline(lines,line)) {
        std::istringstream row(line);
        std::uint64_t id, size;
        unsigned tier;
        if (!(row >> id >> size >> tier) || tier>63 || row.peek()!=EOF || !id || !ids.insert(id).second)
            throw std::runtime_error("invalid manifest entry");
        auto file = SSTable::path_for(dir,id);
        if (!fs::is_regular_file(fs::symlink_status(file)) || fs::file_size(file) != size)
            throw std::runtime_error("missing or resized live table: " + file.string());
        auto table = std::make_shared<SSTable>(file,id);
        table->tier = tier;
        tables.push_back(table);
    }
    return tables;
}
}
