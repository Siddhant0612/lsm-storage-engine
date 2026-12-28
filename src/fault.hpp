#pragma once
#ifdef LSM_TEST_FAULTS
#include <cstdlib>
#include <cerrno>
#include <system_error>
#include <cstring>
#include <unistd.h>
namespace lsm {
inline void fault(const char* point) {
    auto error = std::getenv("LSM_FAIL_AT");
    if (error && std::strcmp(point,error)==0)
        throw std::system_error(ENOSPC,std::generic_category(),point);
    auto target = std::getenv("LSM_CRASH_AT");
    if (target && std::strcmp(point, target)==0) ::_exit(86);
}
}
#else
namespace lsm { inline void fault(const char*) {} }
#endif
