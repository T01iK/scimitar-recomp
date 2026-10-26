#pragma once
// Runtime support for generated code: the function registry used by indirect
// calls, the i386 cdecl helpers used by import shims, and fatal errors.
#include <cstdint>

#include "scimitar/context.h"
#include "scimitar/guest_ops.h"

namespace scimitar {

using GuestFn = void (*)(Context&);

struct FuncEntry {
    uint32_t addr;
    GuestFn fn;
    const char* name;  // mangled symbol, for diagnostics
};

// Generated translation units register their functions at startup.
void register_functions(const FuncEntry* entries, size_t count);
const FuncEntry* find_function(uint32_t addr);

struct FuncRegistrar {
    FuncRegistrar(const FuncEntry* entries, size_t count) { register_functions(entries, count); }
};

// `call` through a register or memory: the return address is already pushed.
void call_indirect(Context& c, uint32_t target);

[[noreturn]] void fatal(const char* fmt, ...);

// ---- cdecl helpers for import shims ----
// On entry to a shim the return address is at [esp]; argument i (32-bit slots)
// is at [esp + 4 + 4*i]. A shim finishes with `shim_return`, which pops the
// return address like `ret` would.
inline uint32_t arg32(const Context& c, int i) {
    return ops::rd32(c.mem->base(), c.esp + 4 + 4 * i);
}
inline uint64_t arg64(const Context& c, int i) {
    return arg32(c, i) | static_cast<uint64_t>(arg32(c, i + 1)) << 32;
}
inline void shim_return(Context& c, uint32_t eax) {
    c.eax = eax;
    c.esp += 4;
}
inline void shim_return64(Context& c, uint64_t v) {
    c.eax = static_cast<uint32_t>(v);
    c.edx = static_cast<uint32_t>(v >> 32);
    c.esp += 4;
}

}  // namespace scimitar
