// Memory and string imports from libSystem.
#include <cstring>

#include "scimitar/imports.h"

namespace scimitar::imports {

// void* memcpy(void* dst, const void* src, size_t n)
void imp_memcpy(Context& c) {
    const uint32_t dst = arg32(c, 0), src = arg32(c, 1), n = arg32(c, 2);
    if ((uint64_t)dst + n > GuestMemory::kSize || (uint64_t)src + n > GuestMemory::kSize)
        fatal("memcpy: range outside guest memory (%08x <- %08x, %u)", dst, src, n);
    // memmove: identical for valid (non-overlapping) calls, defined otherwise.
    std::memmove(c.mem->ptr(dst), c.mem->ptr(src), n);
    shim_return(c, dst);
}

}  // namespace scimitar::imports

namespace scimitar::imports {

// void* memmove(void* dst, const void* src, size_t n)
void imp_memmove(Context& c) {
    const uint32_t dst = arg32(c, 0), src = arg32(c, 1), n = arg32(c, 2);
    if ((uint64_t)dst + n > GuestMemory::kSize || (uint64_t)src + n > GuestMemory::kSize)
        fatal("memmove: range outside guest memory (%08x <- %08x, %u)", dst, src, n);
    std::memmove(c.mem->ptr(dst), c.mem->ptr(src), n);
    shim_return(c, dst);
}

// void free(void* p). There is no guest malloc yet, so nothing the game frees
// can have come from it; freeing is recorded and otherwise ignored.
void imp_free(Context& c) {
    const uint32_t p = arg32(c, 0);
    if (import_trace_enabled()) import_trace().push_back("free(" + std::to_string(p) + ")");
    shim_return(c, 0);
}

}  // namespace scimitar::imports
