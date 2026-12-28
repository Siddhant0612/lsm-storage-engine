#pragma once
#include "sstable.hpp"
#include <memory>
namespace lsm {
using Tables = std::vector<std::shared_ptr<const SSTable>>;
Tables load_manifest(const std::filesystem::path& dir);
void commit_manifest(const std::filesystem::path& dir, const Tables& tables);
}
