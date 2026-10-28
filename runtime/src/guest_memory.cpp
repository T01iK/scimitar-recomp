#include "scimitar/guest_memory.h"

#include <sys/mman.h>
#include <unistd.h>

#include <TargetConditionals.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace scimitar {

static void fail(const char* what) {
    std::fprintf(stderr, "GuestMemory: %s failed: %s\n", what, std::strerror(errno));
    std::abort();
}

bool GuestMemory::compact() {
    static const bool on = [] {
        if (const char* e = std::getenv("SCIMITAR_COMPACT_GUEST")) return std::strcmp(e, "0") != 0;
        return TARGET_OS_IPHONE != 0;
    }();
    return on;
}

uint64_t GuestMemory::size() { return compact() ? 1ull << 31 : 1ull << 32; }

GuestMemory::GuestMemory() {
    void* p = mmap(nullptr, size(), PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (p == MAP_FAILED) fail(compact() ? "reserving 2 GB" : "reserving 4 GB");
    base_ = static_cast<uint8_t*>(p);
    if (compact()) std::fprintf(stderr, "guest: compact layout, 2 GB reserved\n");
}

GuestMemory::~GuestMemory() {
    if (base_) munmap(base_, size());
}

void GuestMemory::commit(uint32_t addr, uint32_t len) {
    const uint64_t page = static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
    const uint64_t start = addr & ~(page - 1);
    const uint64_t end = (static_cast<uint64_t>(addr) + len + page - 1) & ~(page - 1);
    if (end > size()) fail("commit range check");
    if (mprotect(base_ + start, end - start, PROT_READ | PROT_WRITE) != 0) fail("mprotect");
    committed_.emplace_back(static_cast<uint32_t>(start), end - start);
}

}  // namespace scimitar
