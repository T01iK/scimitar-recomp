// Regression test for UPLAY_ACH_Write (platform/win32/uplay.cpp):
// ACR calls UPLAY_ACH_Write(unsigned achievement) with 1 cdecl argument and
// treats 0 as success. Previously the shim treated arg 1 ([esp + 8], which in
// sub_00430ac0 is the caller's saved EBP) as a UPLAY_Overlapped* and wrote
// {1, 0, 0} into the caller's stack frame, crashing EventManager::DispatchEvent
// on return with EBP == 1.
#include "scimitar/runtime.h"

#include <cstdio>

namespace scimitar::imports {
void imp_upc_r1_loader_UPLAY_ACH_Write(scimitar::Context& c);
}

int main() {
    using namespace scimitar;
    GuestMemory mem;
    const uint32_t stack = 0x04000000u;
    mem.commit(stack, 0x10000u);

    // Simulate caller's frame (at caller_ebp) and sub_00430ac0's 1-arg call.
    const uint32_t caller_ebp = stack + 0x2000;
    mem.write<uint32_t>(caller_ebp + 0, 0xdeadbeefu);
    mem.write<uint32_t>(caller_ebp + 4, 0xcafebabeu);
    mem.write<uint32_t>(caller_ebp + 8, 0x12345678u);

    const uint32_t esp0 = stack + 0x1000;
    mem.write<uint32_t>(esp0 + 0, 0x00430accu);  // return address
    mem.write<uint32_t>(esp0 + 4, 42u);          // arg 0: achievement id
    mem.write<uint32_t>(esp0 + 8, caller_ebp);   // caller's saved EBP on stack

    Context c{};
    c.mem = &mem;
    c.esp = esp0;
    c.ebp = esp0 + 8;

    imports::imp_upc_r1_loader_UPLAY_ACH_Write(c);

    if (c.eax != 0) {
        std::fprintf(stderr, "UPLAY_ACH_Write returned %u, expected 0 (success)\n", c.eax);
        return 1;
    }
    if (c.esp != esp0 + 4) {
        std::fprintf(stderr, "UPLAY_ACH_Write esp=%08x, expected %08x (cdecl)\n", c.esp, esp0 + 4);
        return 1;
    }
    if (mem.read<uint32_t>(caller_ebp + 0) != 0xdeadbeefu ||
        mem.read<uint32_t>(caller_ebp + 4) != 0xcafebabeu ||
        mem.read<uint32_t>(caller_ebp + 8) != 0x12345678u) {
        std::fprintf(stderr, "UPLAY_ACH_Write corrupted caller frame at %08x\n", caller_ebp);
        return 1;
    }
    return 0;
}
