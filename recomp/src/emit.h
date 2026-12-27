#pragma once
// C++ code generation for decoded i386 functions.
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "flow.h"

namespace recomp {

class Image;

// Thrown when a function cannot be translated (unsupported instruction etc.).
struct EmitError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct EmitResult {
    std::string code;                  // the function definition
    std::set<uint32_t> callees;        // functions it calls or tail-calls directly
    std::set<std::string> imports;     // external imports it calls (dyld names)
    int flag_writes = 0, flag_writes_kept = 0;
};

// Interprocedural CPU flag liveness across function boundaries (PE images:
// split functions, tail calls, and CRT math helpers pass flags across jumps,
// calls, and returns).
struct FlagMap {
    std::unordered_map<uint32_t, uint8_t> entry_use;  // flags read at entry before def
    std::unordered_map<uint32_t, uint8_t> ret_live;   // flags callers expect from ret
    uint8_t entry_of(uint32_t a) const {
        auto it = entry_use.find(a);
        return it == entry_use.end() ? 0 : it->second;
    }
    uint8_t ret_of(uint32_t a) const {
        auto it = ret_live.find(a);
        return it == ret_live.end() ? 0 : it->second;
    }
};

// Compact control-flow and flag-effect skeleton of one decoded function, used
// to solve FlagMap globally without retaining full DecodedFunction trees.
struct FlagSkeleton {
    struct Node {
        uint32_t addr = 0;
        uint32_t next = 0;
        uint32_t target = 0;
        int32_t next_idx = -1;
        int32_t target_idx = -1;
        uint8_t use = 0, def = 0;
        Xfer xfer = Xfer::None;
        bool falls_into_next = false;
    };
    struct CaseEdge {
        int32_t node_idx = -1;
        uint32_t target = 0;
        int32_t target_idx = -1;
    };
    uint32_t start = 0;
    int32_t start_idx = -1;
    std::vector<Node> nodes;
    std::vector<CaseEdge> cases;
};

FlagSkeleton build_flag_skeleton(const DecodedFunction& fn, const Image* image);
FlagMap solve_interprocedural_flags(const std::vector<FlagSkeleton>& funcs);

std::string func_symbol(uint32_t addr);                  // "f_00182660"
std::string import_symbol(const std::string& dyld_name); // "_read$UNIX2003" -> "imp_read_UNIX2003"
// The hand-written replacement of an overridden function, by its symbol:
// "_MacCreateWindow" -> "ov_MacCreateWindow" (folded as import_symbol does).
std::string override_symbol(const std::string& symbol);
std::string demangle(const std::string& mangled);

// Translates `fn` into `void cname(scimitar::Context& c)`. `image` resolves calls
// and import stubs; it may be null for self-contained code. `flags` (optional,
// PE images) supplies interprocedural flag liveness across calls, tail calls,
// fall-throughs, and returns. Throws EmitError for code it cannot translate.
EmitResult emit_function(DecodedFunction& fn, const std::string& cname, const Image* image,
                         const std::string& comment, const FlagMap* flags = nullptr);

}  // namespace recomp
