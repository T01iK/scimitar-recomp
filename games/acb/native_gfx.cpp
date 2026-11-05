// Native replacements for hot ACB render-thread code that calls into the GL
// layer (so not part of native_math.cpp, which native_test_acb links without
// it). Found by profiling Rome at the highest settings.
#include <cstdint>
#include <cstring>

#include "scimitar/runtime.h"

namespace scimitar::imports {
void imp_glProgramEnvParameters4fvEXT(scimitar::Context& c);
}

namespace scimitar::overrides {

// void scimitar::update_shader_constants<Vector4<float>, &SetVSCEnv>(unsigned
// first, Vector4* shadow, const Vector4* src, unsigned count) at 0x00b6fef0:
// for each run of constants that differ from the shadow copy (compared as
// bits, IsConstantEqual), copies the run into the shadow and passes it to
// glProgramEnvParameters4fvEXT(GL_VERTEX_PROGRAM_ARB, first + i, n, run).
// Called for every draw over the whole constant range; the original made one
// guest call per constant. eax, ecx, edx and xmm0 are scratch in the
// original and are left as they are here (its callers do not read them).
void ov__ZN8scimitar23update_shader_constantsIN4Gear7Vector4IfEEXadL_ZNS_9SetVSCEnvEjPKS3_jEEEEvjPT_PKS6_j(
    scimitar::Context& c) {
    uint8_t* const M = c.mem->base();
    uint32_t index = arg32(c, 0);
    uint32_t dst = arg32(c, 1) + index * 16, src = arg32(c, 2);
    const uint32_t end = dst + arg32(c, 3) * 16;
    while (dst < end) {
        if (std::memcmp(M + dst, M + src, 16) == 0) {
            dst += 16, src += 16, index++;
            continue;
        }
        const uint32_t start = dst;
        do {
            std::memcpy(M + dst, M + src, 16);
            dst += 16, src += 16;
        } while (dst < end && std::memcmp(M + dst, M + src, 16) != 0);
        const uint32_t n = (dst - start) / 16;
        // glProgramEnvParameters4fvEXT(0x8620, index, n, start), cdecl.
        const uint32_t esp = c.esp;
        c.esp -= 20;
        c.mem->write<uint32_t>(c.esp + 4, 0x8620);
        c.mem->write<uint32_t>(c.esp + 8, index);
        c.mem->write<uint32_t>(c.esp + 12, n);
        c.mem->write<uint32_t>(c.esp + 16, start);
        c.mem->write<uint32_t>(c.esp, 0);  // return address (unused by the shim)
        scimitar::imports::imp_glProgramEnvParameters4fvEXT(c);
        c.esp = esp;
        index += n;
    }
    shim_return(c, 0);
}

// The same for pixel constants, at 0x00b6fc90: each differing run goes to
// scimitar::SetPSCEnv(first + i, run, n) (0x00b2d250).
void ov__ZN8scimitar23update_shader_constantsIN4Gear7Vector4IfEEXadL_ZNS_9SetPSCEnvEjPKS3_jEEEEvjPT_PKS6_j(
    scimitar::Context& c) {
    uint8_t* const M = c.mem->base();
    uint32_t index = arg32(c, 0);
    uint32_t dst = arg32(c, 1) + index * 16, src = arg32(c, 2);
    const uint32_t end = dst + arg32(c, 3) * 16;
    while (dst < end) {
        if (std::memcmp(M + dst, M + src, 16) == 0) {
            dst += 16, src += 16, index++;
            continue;
        }
        const uint32_t start = dst;
        do {
            std::memcpy(M + dst, M + src, 16);
            dst += 16, src += 16;
        } while (dst < end && std::memcmp(M + dst, M + src, 16) != 0);
        const uint32_t n = (dst - start) / 16;
        call_guest(c, 0x00b2d250, {index, start, n});
        index += n;
    }
    shim_return(c, 0);
}

}  // namespace scimitar::overrides
