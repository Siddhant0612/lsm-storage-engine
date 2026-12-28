// Small binary-safe C boundary for Python ctypes. Each calling thread owns
// its response until its next call. No exceptions may cross the ABI.
#include "lsm/db.hpp"
#include "record_io.hpp"
#include <sstream>
#include <stdexcept>
#include <string_view>

namespace {
thread_local std::string result;
std::uint32_t number(std::string_view& input) {
    if (input.size()<4) throw std::invalid_argument("truncated integer");
    auto n=lsm::io::read32(input.data());
    input.remove_prefix(4);
    return n;
}
std::string field(std::string_view& input) {
    auto n=number(input);
    if (n>input.size()) throw std::invalid_argument("truncated field");
    std::string s(input.substr(0,n));
    input.remove_prefix(n);
    return s;
}
void finish(std::string_view input) {
    if (!input.empty()) throw std::invalid_argument("trailing bytes");
}
void emit(const std::string& s) {
    if (result.size()+s.size()+4>8*1024*1024) throw std::length_error("response too large");
    lsm::io::append32(result,s.size());
    result+=s;
}
std::string metrics(const lsm::Stats& s) {
    std::ostringstream out;
#define METRIC(x) out << "lsm_" #x " " << s.x << '\n'
    METRIC(reads); METRIC(batches); METRIC(mutations); METRIC(flushes);
    METRIC(compactions); METRIC(bytes_flushed); METRIC(bytes_compacted);
    METRIC(stalls); METRIC(stall_us); METRIC(flush_us); METRIC(merge_us);
    METRIC(memtable_entries); METRIC(memtable_bytes); METRIC(sstables);
    METRIC(sstable_bytes); METRIC(wal_bytes); METRIC(compacting);
    METRIC(recovered_batches); METRIC(discarded_tail_bytes);
#undef METRIC
    return out.str();
}
}
extern "C" {
void* engine_open(const char* directory) noexcept {
    try { return new lsm::DB(directory); }
    catch (const std::exception& e) { result=e.what(); return nullptr; }
}
const char* engine_error() noexcept { return result.c_str(); }
void engine_close(void* handle) noexcept { delete static_cast<lsm::DB*>(handle); }

int engine_call(void* handle, int op, const char* data, std::size_t len,
                const char** output, std::size_t* size) noexcept {
    try {
        auto& db=*static_cast<lsm::DB*>(handle);
        std::string_view input(data,len);
        result.clear();
        if (op==1) {
            auto key=field(input);
            finish(input);
            auto value=db.get(key);
            if (!value) return 1;
            emit(*value);
        } else if (op==2) {
            std::vector<lsm::Mutation> batch;
            while (!input.empty()) {
                auto type=number(input);
                if (type>1 || batch.size()>=1024) throw std::invalid_argument("bad operation");
                auto key=field(input);
                std::optional<std::string> value;
                if (type) value=field(input);
                batch.push_back({std::move(key),std::move(value)});
            }
            db.write(std::move(batch));
        } else if (op==3) {
            auto start=field(input);
            auto end=field(input);
            auto limit=number(input);
            finish(input);
            if (!limit || limit>256) throw std::invalid_argument("scan limit");
            for (const auto& row : db.scan(start,end,limit,8*1024*1024)) {
                emit(row.first);
                emit(row.second);
            }
        } else if (op==4) result=metrics(db.stats());
        else throw std::invalid_argument("unknown operation");
        *output=result.data();
        *size=result.size();
        return 0;
    } catch (const std::invalid_argument&) { return 2; }
      catch (const std::length_error&) { return 3; }
      catch (const std::exception& e) { result=e.what(); return 4; }
      catch (...) { return 4; }
}
}
