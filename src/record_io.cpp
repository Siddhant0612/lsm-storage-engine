#include "record_io.hpp"
#include <array>
#include <cerrno>
#include <fcntl.h>
#include <stdexcept>
#include <system_error>
#include <unistd.h>
#include <utility>

namespace lsm::io {

void append32(std::string& out, std::uint32_t n) {
    for (unsigned i=0; i<4; ++i) out.push_back(static_cast<char>((n >> (8*i)) & 255U));
}
std::uint32_t read32(const char* p) {
    std::uint32_t n=0;
    for (unsigned i=0; i<4; ++i) n |= std::uint32_t(static_cast<unsigned char>(p[i])) << (8*i);
    return n;
}
std::uint32_t crc32(const std::string& bytes) {
    static const auto table = [] {
        std::array<std::uint32_t,256> t{};
        for (std::uint32_t i=0; i<256; ++i) {
            auto c=i;
            for (int j=0;j<8;++j) c=(c>>1)^((c&1U)?0xedb88320U:0U);
            t[i]=c;
        }
        return t;
    }();
    std::uint32_t c=0xffffffffU;
    for (unsigned char b:bytes) c=(c>>8)^table[(c^b)&255U];
    return c^0xffffffffU;
}
bool exact(std::istream& in, char* p, std::streamsize n) {
    in.read(p,n);
    if (in.bad()) throw std::runtime_error("disk read failed");
    return in.gcount()==n;
}
std::string encode(const Entry& entry) {
    const auto vs=entry.value ? entry.value->size() : 0;
    if (entry.key.size() > max_payload-5 || vs > max_payload-5-entry.key.size())
        throw std::invalid_argument("key + value exceeds record size limit (16 MiB)");
    std::string payload;
    payload.reserve(5+entry.key.size()+vs);
    payload.push_back(entry.value ? '\x01' : '\x00');
    append32(payload,static_cast<std::uint32_t>(entry.key.size()));
    payload+=entry.key;
    if(entry.value) payload+=*entry.value;
    std::string out;
    out.reserve(8+payload.size());
    append32(out,static_cast<std::uint32_t>(payload.size()));
    append32(out,crc32(payload));
    out+=payload;
    return out;
}
ReadStatus read(std::istream& in, Entry& entry) {
    char header[8];
    if (!exact(in,header,8)) return in.gcount()==0 ? ReadStatus::eof : ReadStatus::torn;
    const auto len=read32(header), checksum=read32(header+4);
    if (len==0 && checksum==0) return ReadStatus::table_end;
    if (len<5 || len>max_payload) throw std::runtime_error("invalid record length");
    std::string payload(len,'\0');
    if (!exact(in,payload.data(),len)) return ReadStatus::torn;
    if (crc32(payload)!=checksum) throw std::runtime_error("record checksum mismatch");
    auto flag=payload[0];
    auto ks=read32(payload.data()+1);
    if ((flag!=0 && flag!=1) || ks>len-5 || (flag==0 && ks!=len-5))
        throw std::runtime_error("invalid record payload");
    entry.key=payload.substr(5,ks);
    entry.value=flag==1 ? std::optional<std::string>(payload.substr(5+ks)) : std::nullopt;
    return ReadStatus::record;
}
void fail_errno(const std::string& operation) {
    throw std::system_error(errno,std::generic_category(),operation);
}
File::File(const std::filesystem::path& path,int flags,unsigned mode) {
    fd_=::open(path.c_str(),flags|O_CLOEXEC|O_NOFOLLOW,mode);
    if(fd_<0) fail_errno("open "+path.string());
}
File::~File() { if(fd_>=0) ::close(fd_); }
File::File(File&& other) noexcept : fd_(std::exchange(other.fd_,-1)) {}
File& File::operator=(File&& other) noexcept {
    if(this!=&other){ if(fd_>=0) ::close(fd_); fd_=std::exchange(other.fd_,-1); }
    return *this;
}
void File::write(const std::string& bytes) {
    std::size_t pos=0;
    while(pos<bytes.size()){
        auto n=::write(fd_,bytes.data()+pos,bytes.size()-pos);
        if(n<0 && errno==EINTR) continue;
        if(n<0) fail_errno("write");
        if(n==0) throw std::runtime_error("zero-byte write");
        pos+=static_cast<std::size_t>(n);
    }
}
void File::sync() {
    while(::fsync(fd_)!=0){ if(errno!=EINTR) fail_errno("fsync"); }
}
void File::truncate(std::uint64_t size) {
    if(::ftruncate(fd_,static_cast<off_t>(size))!=0) fail_errno("ftruncate");
}
void sync_directory(const std::filesystem::path& path) {
    File f(path,O_RDONLY|O_DIRECTORY);
    f.sync();
}
}
