#include "lsm/db.hpp"
#include "merge.hpp"
#include <algorithm>
#include <fcntl.h>
#include <iostream>
#include <sys/file.h>

namespace fs = std::filesystem;
using namespace lsm;

// v1 had no manifest. Recover the same sorted generations and overlay the WAL.
// This utility never opens the source for writing.
int main(int argc, char** argv) {
    if (argc != 3) {
        std::cerr << "Usage: lsm_migrate <closed-v1-directory> <new-v3-directory>\n";
        return 2;
    }
    try {
        auto source = fs::canonical(argv[1]);
        auto dest = fs::weakly_canonical(argv[2]);
        auto stage = dest;
        stage += ".migrating";
        auto relative = dest.lexically_relative(source);
        if (relative.empty() || *relative.begin() != ".." || fs::exists(dest))
            throw std::runtime_error("choose a new destination outside the source");
        io::File lock(source/"LOCK",O_RDONLY);
        if (::flock(lock.fd(),LOCK_EX|LOCK_NB)) io::fail_errno("source is busy");
        if (fs::exists(source/"MANIFEST") || !fs::is_regular_file(source/"active.wal"))
            throw std::runtime_error("expected a v1 database");
        std::vector<fs::path> files;
        for (const auto& f : fs::directory_iterator(source)) {
            if (f.path().extension()==".sst") files.push_back(f.path());
        }
        std::sort(files.begin(),files.end());
        Tables tables;
        for (const auto& path : files) {
            auto id = std::stoull(path.filename().string().substr(4,20));
            if (path != SSTable::path_for(source,id)) throw std::runtime_error("unknown table name");
            tables.push_back(std::make_shared<SSTable>(path,id));
        }
        SkipList mem;
        std::ifstream wal(source/"active.wal",std::ios::binary);
        if (!wal) throw std::runtime_error("cannot read source WAL");
        for (;;) {
            Entry e;
            auto status = io::read(wal,e);
            if (status == io::ReadStatus::eof) break;
            if (status != io::ReadStatus::record) throw std::runtime_error("incomplete v1 WAL");
            mem.upsert(std::move(e));
        }
        if (!fs::create_directory(stage)) throw std::runtime_error("staging path exists");
        std::size_t count = 0;
        {
            DB target(stage);
            Merge rows(tables,&mem);
            while (auto e=rows.next()) {
                target.put(std::move(e->key),std::move(*e->value));
                ++count;
            }
            target.flush();
            target.verify();
        }
        {
            DB check(stage);
            Merge rows(tables,&mem);
            while (auto e=rows.next())
                if (check.get(e->key)!=e->value) throw std::runtime_error("migration mismatch");
        }
        fs::rename(stage,dest);
        io::sync_directory(dest.parent_path());
        std::cout << "Verified " << count << " live keys\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << "\n";
        return 1;
    }
}
