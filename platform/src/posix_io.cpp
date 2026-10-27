// File-descriptor I/O imports. Guest file descriptors are host descriptors.
#include <unistd.h>

#include <cerrno>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>

#include "scimitar/imports.h"

namespace scimitar {

namespace {

bool g_trace = false;

void trace(const char* fmt, ...) {
    if (!g_trace) return;
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    import_trace().emplace_back(buf);
}

const ImportShim kPosixIo[] = {
    {"_read$UNIX2003", imports::imp_read_UNIX2003},
    {"_lseek", imports::imp_lseek},
};
SCIMITAR_REGISTER_SHIMS(kPosixIo);

std::map<std::string, const ImportShim*>& registry() {
    static std::map<std::string, const ImportShim*> r;
    return r;
}

}  // namespace

ShimRegistrar::ShimRegistrar(const ImportShim* shims, size_t count) {
    for (size_t k = 0; k < count; k++) registry()[shims[k].dyld_name] = &shims[k];
}

void set_import_trace(bool on) { g_trace = on; }
bool import_trace_enabled() { return g_trace; }

std::vector<std::string>& import_trace() {
    static std::vector<std::string> t;
    return t;
}

const ImportShim* find_import_shim(const std::string& dyld_name) {
    auto it = registry().find(dyld_name);
    return it == registry().end() ? nullptr : it->second;
}

namespace imports {

// ssize_t read(int fd, void* buf, size_t n)
void imp_read_UNIX2003(Context& c) {
    const int fd = static_cast<int>(arg32(c, 0));
    const uint32_t buf = arg32(c, 1), n = arg32(c, 2);
    if (static_cast<uint64_t>(buf) + n > GuestMemory::kSize)
        fatal("read: buffer %08x+%u outside guest memory", buf, n);
    const ssize_t r = ::read(fd, c.mem->ptr(buf), n);
    trace("read(%d, %08x, %u) = %zd", fd, buf, n, r);
    shim_return(c, static_cast<uint32_t>(r));
}

// off_t lseek(int fd, off_t offset, int whence) -- off_t is 64-bit, returned in edx:eax
void imp_lseek(Context& c) {
    const int fd = static_cast<int>(arg32(c, 0));
    const int64_t off = static_cast<int64_t>(arg64(c, 1));
    const int whence = static_cast<int>(arg32(c, 3));
    if (whence != SEEK_SET && whence != SEEK_CUR && whence != SEEK_END)
        fatal("lseek: unexpected whence %d", whence);
    const off_t r = ::lseek(fd, off, whence);
    trace("lseek(%d, %lld, %d) = %lld", fd, (long long)off, whence, (long long)r);
    shim_return64(c, static_cast<uint64_t>(r));
}

}  // namespace imports

}  // namespace scimitar
