#include "scimitar/runtime.h"

#include <algorithm>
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

void call_indirect(Context& c, uint32_t target) {
    const FuncEntry* f = find_function(target);
    if (!f) fatal("indirect call to %08x: not a recompiled function", target);
    f->fn(c);
}

void fatal(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::fputs("scimitar runtime: ", stderr);
    std::vfprintf(stderr, fmt, ap);
    std::fputc('\n', stderr);
    va_end(ap);
    std::abort();
}

}  // namespace scimitar
