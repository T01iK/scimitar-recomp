#include "scimitar/runtime.h"

#include <mach/mach_time.h>

#include <algorithm>
#include <cstring>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace scimitar {

namespace {

std::vector<FuncEntry>& registry() {
    static std::vector<FuncEntry> r;
    return r;
}
bool sorted = false;

}  // namespace

void register_functions(const FuncEntry* entries, size_t count) {
    registry().insert(registry().end(), entries, entries + count);
    sorted = false;
}

const FuncEntry* find_function(uint32_t addr) {
    auto& r = registry();
    if (!sorted) {
        std::sort(r.begin(), r.end(),
                  [](const FuncEntry& a, const FuncEntry& b) { return a.addr < b.addr; });
        sorted = true;
    }
    auto it = std::lower_bound(r.begin(), r.end(), addr,
                               [](const FuncEntry& e, uint32_t a) { return e.addr < a; });
    return it != r.end() && it->addr == addr ? &*it : nullptr;
}

namespace {
uint32_t g_host_count = 0;
}

uint32_t register_host_function(GuestFn fn, const char* name) {
    const uint32_t addr = kHostFnBase + g_host_count * kHostFnStride;
    if (g_host_count * kHostFnStride >= kHostFnSpan) fatal("too many host functions");
    g_host_count++;
    const FuncEntry e{addr, fn, name};
    register_functions(&e, 1);
    return addr;
}

uint32_t host_function_count() { return g_host_count; }

void call_indirect(Context& c, uint32_t target) {
    const FuncEntry* f = find_function(target);
    if (!f) fatal("indirect call to %08x: not a recompiled function", target);
    f->fn(c);
}

namespace {
FatalHook g_fatal_hook = nullptr;
}

uint64_t rdtsc() {
    static mach_timebase_info_data_t tb = [] {
        mach_timebase_info_data_t t;
        mach_timebase_info(&t);
        return t;
    }();
    return mach_absolute_time() * tb.numer / tb.denom;
}

void cpuid(Context& c) {
    // A Core 2 class CPU: the game needs no more than SSE3 (it uses fisttp
    // and haddpd but no SSSE3/SSE4).
    switch (c.eax) {
    case 0: {
        c.eax = 1;
        const char v[] = "GenuineIntel";
        std::memcpy(&c.ebx, v, 4), std::memcpy(&c.edx, v + 4, 4), std::memcpy(&c.ecx, v + 8, 4);
        return;
    }
    case 1:
        c.eax = 0x000006fb;  // family 6, model 15, stepping 11
        c.ebx = 0x00020800;  // 2 logical processors, CLFLUSH line 64 bytes
        c.ecx = 0x00000001;  // SSE3
        c.edx = 0x0789fbff;  // FPU..CMOV, MMX, FXSR, SSE, SSE2, TSC, CX8
        return;
    default:
        c.eax = c.ebx = c.ecx = c.edx = 0;
        return;
    }
}

void set_fatal_hook(FatalHook hook) { g_fatal_hook = hook; }

void fatal(const char* fmt, ...) {
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    if (g_fatal_hook) g_fatal_hook(msg);
    std::fprintf(stderr, "scimitar runtime: %s\n", msg);
    std::abort();
}

}  // namespace scimitar
