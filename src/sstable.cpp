#include "sstable.hpp"
#include <algorithm>
#include <fcntl.h>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace lsm {
namespace {
const std::string magic="LSMSST01";
constexpr std::size_t stride=32;
void check_header(std::ifstream& in) {
    if(!in) throw std::runtime_error("cannot open SSTable");
    std::string header(magic.size(),'\0');
    in.read(header.data(),static_cast<std::streamsize>(header.size()));
    if(header!=magic) throw std::runtime_error("invalid SSTable header");
}
io::ReadStatus read_table(std::ifstream& in,Entry& e) {
    auto s=io::read(in,e);
    if(s==io::ReadStatus::table_end){
        if(in.peek()!=std::char_traits<char>::eof() || in.bad())
            throw std::runtime_error("trailing bytes or read error after SSTable footer");
    } else if(s!=io::ReadStatus::record) throw std::runtime_error("incomplete SSTable");
    return s;
}
// Two independent hash accumulators; double hashing gives three Bloom probes.
std::pair<std::uint64_t,std::uint64_t> hash_key(const std::string& key) {
    std::uint64_t a=14695981039346656037ULL,b=0x9e3779b97f4a7c15ULL;
    for(unsigned char c:key){
        a=(a^c)*1099511628211ULL;
        b^=std::uint64_t(c)+0x9e3779b97f4a7c15ULL+(b<<6)+(b>>2);
    }
    return {a,b|1ULL};
}
}
std::filesystem::path SSTable::path_for(const std::filesystem::path& dir,std::uint64_t generation) {
    std::ostringstream name;
    name<<"sst-"<<std::setfill('0')<<std::setw(20)<<generation<<".sst";
    return dir/name.str();
}
SSTable::SSTable(std::filesystem::path path,std::uint64_t generation)
    : path_(std::move(path)),generation_(generation),file_bytes_(std::filesystem::file_size(path_)) {
    // Bloom filter is rebuilt on open. Size heuristic: 8 bits per ~32 file bytes,
    // capped at 1 MiB; saturation affects performance, not correctness.
    auto words=std::clamp<std::uintmax_t>(file_bytes_/256,16,131072);
    bloom_.assign(static_cast<std::size_t>(words),0);
    std::ifstream in(path_,std::ios::binary);
    check_header(in);
    std::size_t count=0;
    Entry e;
    while(true){
        auto offset=in.tellg();
        if(read_table(in,e)==io::ReadStatus::table_end) break;
        if(count && !(max_key_<e.key)) throw std::runtime_error("SSTable keys not strictly sorted");
        if(!count) min_key_=e.key;
        max_key_=e.key;
        if(count%stride==0) index_.push_back({e.key,static_cast<std::streamoff>(offset)});
        bloom_add(e.key);
        ++count;
    }
}
void SSTable::bloom_add(const std::string& key) {
    const auto [a,b]=hash_key(key);
    for(unsigned i=0;i<3;++i){
        auto bit=(a+i*b)%(bloom_.size()*64ULL);
        bloom_[bit/64]|=std::uint64_t(1)<<(bit%64);
    }
}
bool SSTable::bloom_maybe(const std::string& key) const {
    const auto [a,b]=hash_key(key);
    for(unsigned i=0;i<3;++i){
        auto bit=(a+i*b)%(bloom_.size()*64ULL);
        if(!(bloom_[bit/64]&(std::uint64_t(1)<<(bit%64)))) return false;
    }
    return true;
}
std::optional<Entry> SSTable::find(const std::string& key) const {
    if(index_.empty() || key<min_key_ || max_key_<key || !bloom_maybe(key)) return std::nullopt;
    auto it=std::upper_bound(index_.begin(),index_.end(),key,
        [](const std::string& k,const IndexEntry& e){return k<e.key;});
    --it;
    std::ifstream in(path_,std::ios::binary);
    if(!in) throw std::runtime_error("cannot open SSTable for lookup");
    in.seekg(it->offset);
    if(!in) throw std::runtime_error("SSTable seek failed");
    for(std::size_t i=0;i<stride;++i){
        Entry e;
        if(read_table(in,e)==io::ReadStatus::table_end || key<e.key) break;
        if(key==e.key) return e;
    }
    return std::nullopt;
}
SSTable SSTable::publish(const std::filesystem::path& dir,std::uint64_t generation,
                          const std::function<std::optional<Entry>()>& next) {
    auto final=path_for(dir,generation);
    auto temp=final; temp += ".tmp";
    {
        io::File file(temp,O_WRONLY|O_CREAT|O_TRUNC);
        std::string buffer = magic;
        std::optional<std::string> previous;
        while(auto e=next()){
            if(previous && !(*previous<e->key)) throw std::logic_error("unsorted SSTable output");
            buffer += io::encode(*e);
            if (buffer.size() >= 128*1024) {
                file.write(buffer);
                buffer.clear();
            }
            previous=std::move(e->key);
        }
        buffer.append(8,0);
        file.write(buffer); // explicit end marker
        file.sync();
    }
    // Rename is atomic within the database directory. Sync publication before
    // any old WAL/table files may be removed.
    std::filesystem::rename(temp,final);
    io::sync_directory(dir);
    return SSTable(final,generation);
}
SSTable::Cursor::Cursor(const SSTable& table, const std::string& start):stream_(table.path_,std::ios::binary) {
    check_header(stream_);
    auto it = std::upper_bound(table.index_.begin(), table.index_.end(), start,
        [](const std::string& key, const IndexEntry& item) { return key < item.key; });
    if (it != table.index_.begin()) stream_.seekg((--it)->offset);
    if (!stream_) throw std::runtime_error("cursor seek failed");
    do { advance(); } while (current_ && current_->key < start);
}
void SSTable::Cursor::advance() {
    Entry e;
    if(read_table(stream_,e)==io::ReadStatus::table_end) current_.reset();
    else current_=std::move(e);
}
}
