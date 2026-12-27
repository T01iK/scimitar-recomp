#include "emit.h"

#include <cstdio>
#include <vector>

namespace {

using namespace recomp;

constexpr uint8_t kCF = 1, kZF = 4, kALL = 31;

FlagSkeleton make_func(uint32_t start, std::vector<FlagSkeleton::Node> nodes) {
    FlagSkeleton sk;
    sk.start = start;
    sk.start_idx = nodes.empty() ? -1 : 0;
    sk.nodes = std::move(nodes);
    return sk;
}

int check(const char* name, uint8_t got, uint8_t want) {
    if (got != want) {
        std::fprintf(stderr, "FAIL %s: got 0x%x, expected 0x%x\n", name, got, want);
        return 1;
    }
    return 0;
}

}  // namespace

int main() {
    std::vector<FlagSkeleton> funcs;

    // 1. MSVC CRT _CIsqrt pattern: f_wrap calls f_helper (sets ZF) then calls f_inner (reads ZF).
    funcs.push_back(make_func(0x1000, {
        {0x1000, 0x1002, 0, 1, -1, 0, kALL, Xfer::None, false},
        {0x1002, 0, 0, -1, -1, 0, 0, Xfer::Ret, false},
    }));
    funcs.push_back(make_func(0x2000, {
        {0x2000, 0x2002, 0, 1, -1, kZF, 0, Xfer::None, false},
        {0x2002, 0, 0, -1, -1, 0, 0, Xfer::Ret, false},
    }));
    funcs.push_back(make_func(0x3000, {
        {0x3000, 0x3005, 0x1000, 1, -1, 0, kALL, Xfer::Call, false},
        {0x3005, 0x300a, 0x2000, 2, -1, 0, kALL, Xfer::Call, false},
        {0x300a, 0, 0, -1, -1, 0, 0, Xfer::Ret, false},
    }));

    // 2. MSVC CRT pow pattern: caller branches directly on ZF after calling helper.
    funcs.push_back(make_func(0x4000, {
        {0x4000, 0x4002, 0, 1, -1, 0, kALL, Xfer::None, false},
        {0x4002, 0, 0, -1, -1, 0, 0, Xfer::Ret, false},
    }));
    funcs.push_back(make_func(0x5000, {
        {0x5000, 0x5005, 0x4000, 1, -1, 0, kALL, Xfer::Call, false},
        {0x5005, 0x5007, 0, 2, -1, kZF, 0, Xfer::None, false},
        {0x5007, 0, 0, -1, -1, 0, 0, Xfer::Ret, false},
    }));

    // 3. MSVC CRT sin(double) pattern: call helper falls into inner function that reads ZF.
    funcs.push_back(make_func(0x6000, {
        {0x6000, 0x6002, 0, 1, -1, 0, kALL, Xfer::None, false},
        {0x6002, 0, 0, -1, -1, 0, 0, Xfer::Ret, false},
    }));
    funcs.push_back(make_func(0x6010, {
        {0x6010, 0x6012, 0, 1, -1, kZF, 0, Xfer::None, false},
        {0x6012, 0, 0, -1, -1, 0, 0, Xfer::Ret, false},
    }));
    funcs.push_back(make_func(0x6005, {
        {0x6005, 0x6010, 0x6000, -1, -1, 0, kALL, Xfer::Call, true},
    }));

    // 4. Plain tail-call thunk must not create spurious entry_use or ret_live.
    funcs.push_back(make_func(0x7000, {
        {0x7000, 0, 0, -1, -1, 0, 0, Xfer::Ret, false},
    }));
    funcs.push_back(make_func(0x7100, {
        {0x7100, 0, 0x7000, -1, -1, 0, 0, Xfer::TailCall, false},
    }));
    funcs.push_back(make_func(0x7200, {
        {0x7200, 0x7205, 0x7100, 1, -1, 0, kALL, Xfer::Call, false},
        {0x7205, 0, 0, -1, -1, 0, 0, Xfer::Ret, false},
    }));

    // 5. Flag-preserving callee: caller needs CF after call, callee does not define CF,
    //    so CF flows into both ret_live and entry_use of callee.
    funcs.push_back(make_func(0x8000, {
        {0x8000, 0x8002, 0, 1, -1, 0, 0, Xfer::None, false},
        {0x8002, 0, 0, -1, -1, 0, 0, Xfer::Ret, false},
    }));
    funcs.push_back(make_func(0x8100, {
        {0x8100, 0x8101, 0, 1, -1, 0, kCF, Xfer::None, false},
        {0x8101, 0x8106, 0x8000, 2, -1, 0, kALL, Xfer::Call, false},
        {0x8106, 0x8108, 0, 3, -1, kCF, 0, Xfer::None, false},
        {0x8108, 0, 0, -1, -1, 0, 0, Xfer::Ret, false},
    }));

    const FlagMap fm = solve_interprocedural_flags(funcs);
    int fails = 0;
    fails += check("case1 helper ret", fm.ret_of(0x1000), kZF);
    fails += check("case1 helper entry", fm.entry_of(0x1000), 0);
    fails += check("case1 inner entry", fm.entry_of(0x2000), kZF);
    fails += check("case1 wrap entry", fm.entry_of(0x3000), 0);

    fails += check("case2 helper ret", fm.ret_of(0x4000), kZF);
    fails += check("case2 pow entry", fm.entry_of(0x5000), 0);

    fails += check("case3 helper ret", fm.ret_of(0x6000), kZF);
    fails += check("case3 inner entry", fm.entry_of(0x6010), kZF);
    fails += check("case3 sin entry", fm.entry_of(0x6005), 0);

    fails += check("case4 normal entry", fm.entry_of(0x7000), 0);
    fails += check("case4 thunk entry", fm.entry_of(0x7100), 0);
    fails += check("case4 thunk ret", fm.ret_of(0x7100), 0);

    fails += check("case5 preserve ret", fm.ret_of(0x8000), kCF);
    fails += check("case5 preserve entry", fm.entry_of(0x8000), kCF);
    fails += check("case5 caller entry", fm.entry_of(0x8100), 0);

    return fails ? 1 : 0;
}
