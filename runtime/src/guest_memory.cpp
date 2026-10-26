#include "scimitar/guest_memory.h"

#include <sys/mman.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace scimitar {

static void fail(const char* what) {
    std::fprintf(stderr, "GuestMemory: %s failed: %s\n", what, std::strerror(errno));
    std::abort();
}

GuestMemory::GuestMemory() {
    void* p = mmap(nullptr, kSize, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (p == MAP_FAILED) fail("reserving 4 GB");
    base_ = static_cast<uint8_t*>(p);
}

GuestMemory::~GuestMemory() {
    if (base_) munmap(base_, kSize);
}

void GuestMemory::commit(uint32_t addr, uint32_t len) {
    const uint64_t page = static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
    const uint64_t start = addr & ~(page - 1);
    const uint64_t end = (static_cast<uint64_t>(addr) + len + page - 1) & ~(page - 1);
    if (end > kSize) fail("commit range check");
    if (mprotect(base_ + start, end - start, PROT_READ | PROT_WRITE) != 0) fail("mprotect");
    committed_.emplace_back(static_cast<uint32_t>(start), end - start);
}

}  // namespace scimitar
