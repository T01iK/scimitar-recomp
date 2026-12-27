#include "scimitar/sse.h"

#include <atomic>
#include <cfenv>

namespace scimitar::sse {

std::atomic<bool> g_non_nearest_seen{false};
thread_local bool t_host_fp_nearest = true;

bool host_fp_default() { return !g_non_nearest_seen.load(std::memory_order_relaxed) || t_host_fp_nearest; }

void ldmxcsr(Context& c, uint32_t v) {
    c.mxcsr = v;
    // MXCSR.RC (bits 13-14): nearest, down, up, toward zero.
    static const int kModes[4] = {FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO};
    const uint32_t rc = v >> 13 & 3;
    std::fesetround(kModes[rc]);
    const bool fz = (v >> 15 & 1) || (v >> 6 & 1);
    // Hardware float/double fast paths in x87 stay strictly inside normal
    // exponent bounds where subnormals are impossible, so FPCR.FZ has no effect;
    // only the rounding mode (must be nearest-even) matters.
    if (rc != 0) g_non_nearest_seen.store(true, std::memory_order_relaxed);
    t_host_fp_nearest = (rc == 0);
#if defined(__aarch64__)
    // FTZ (bit 15) / DAZ (bit 6): ARM's FPCR.FZ flushes both inputs and outputs.
    uint64_t fpcr;
    __asm__ volatile("mrs %0, fpcr" : "=r"(fpcr));
    fpcr = fz ? fpcr | (1ull << 24) : fpcr & ~(1ull << 24);
    __asm__ volatile("msr fpcr, %0" : : "r"(fpcr));
#elif defined(__arm__)
    // ARMv7 VFP: FPSCR.FZ (bit 24) likewise.
    uint32_t fpscr;
    __asm__ volatile("vmrs %0, fpscr" : "=r"(fpscr));
    fpscr = fz ? fpscr | (1u << 24) : fpscr & ~(1u << 24);
    __asm__ volatile("vmsr fpscr, %0" : : "r"(fpscr));
#endif
}

}  // namespace scimitar::sse
