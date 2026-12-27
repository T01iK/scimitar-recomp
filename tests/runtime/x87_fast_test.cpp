// Exhaustive differential test verifying that every x87 fast path matches the
// software reference (g_fast = false) bit for bit across all precision modes,
// rounding modes, edge cases, random inputs, and non-default host MXCSR states.
#include "scimitar/runtime.h"
#include "scimitar/sse.h"
#include "scimitar/x87.h"

#include <cstdint>
#include <cstdio>
#include <vector>

namespace scimitar::x87 {
void set_fast_path(bool on);
}

namespace {

using namespace scimitar;

bool eq(F80 a, F80 b) { return a.mant == b.mant && a.se == b.se; }

uint64_t splitmix64(uint64_t& state) {
    uint64_t z = (state += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}

std::vector<F80> make_corpus() {
    std::vector<F80> v = {
        {0, 0x0000},                                 // +0
        {0, 0x8000},                                 // -0
        {0x8000000000000000ull, 0x3fff},             // +1
        {0x8000000000000000ull, 0xbfff},             // -1
        {0x8000000000000000ull, 0x3ffe},             // +0.5
        {0x8000000000000000ull, 0xbffe},             // -0.5
        {0x8000000000000001ull, 0x3ffe},             // +0.5 + eps
        {0x8000000000000001ull, 0xbffe},             // -0.5 - eps
        {0xffffffffffffffffull, 0x3ffd},             // < 0.5
        {0xffffffffffffffffull, 0xbffd},             // > -0.5
        {0xc000000000000000ull, 0x3fff},             // +1.5
        {0xc000000000000000ull, 0xbfff},             // -1.5
        {0x8000000000000000ull, 0x4000},             // +2.0
        {0xa000000000000000ull, 0x4000},             // +2.5
        {0x8000000000000000ull, 0x7fff},             // +Inf
        {0x8000000000000000ull, 0xffff},             // -Inf
        {0xc000000000000000ull, 0x7fff},             // +qNaN
        {0xc000000000000000ull, 0xffff},             // -qNaN (indefinite)
        {0xa000000000000001ull, 0x7fff},             // +sNaN
        {0xa000000000000002ull, 0xffff},             // -sNaN
        {0x0000000000000001ull, 0x0000},             // smallest denormal
        {0x7fffffffffffffffull, 0x0000},             // largest denormal
        {0x4000000000000000ull, 0x3fff},             // unnormal (invalid)
        {0x8000000000000000ull, 0x0001},             // min normal
        {0xffffffffffffffffull, 0x7ffe},             // max normal
        {0x8000000000000000ull, 16383 - 60},         // safe f32 lower edge
        {0xffffff0000000000ull, 16383 + 60},         // safe f32 upper edge
        {0x8000000000000000ull, 16383 - 61},         // just outside safe f32
        {0xffffff0000000000ull, 16383 + 61},         // just outside safe f32
        {0x8000000000000000ull, 16383 - 450},        // safe f64 lower edge
        {0xfffffffffffff800ull, 16383 + 450},        // safe f64 upper edge
        {0x8000000000000000ull, 16383 - 451},        // just outside safe f64
        {0xfffffffffffff800ull, 16383 + 451},        // just outside safe f64
        {0x8000000000000000ull, 16383 + 31},         // 2^31
        {0x8000000000000000ull, 0x8000 | (16383 + 31)},  // -2^31
        {0x8000000000000000ull, 16383 + 63},         // 2^63
        {0x8000000000000000ull, 0x8000 | (16383 + 63)},  // -2^63
        {0xffffffffffffffffull, 16383 + 62},         // 2^63 - 1
        {0xffffffffffffffffull, 0x8000 | (16383 + 62)},  // -(2^63 - 1)
        x87::kPi,
        x87::kLn2,
    };
    uint64_t rng = 0x123456789abcdef0ull;
    // Exact float values
    for (int i = 0; i < 40; i++) {
        uint32_t sign = (uint32_t)(splitmix64(rng) & 1) << 31;
        uint32_t exp = (uint32_t)(70 + (splitmix64(rng) % 115)) << 23;
        uint32_t frac = (uint32_t)(splitmix64(rng) & 0x7fffffu);
        v.push_back(x87::from_f32(sign | exp | frac));
    }
    // Exact double values
    for (int i = 0; i < 40; i++) {
        uint64_t sign = (splitmix64(rng) & 1) << 63;
        uint64_t exp = (600 + (splitmix64(rng) % 850)) << 52;
        uint64_t frac = splitmix64(rng) & 0xfffffffffffffull;
        v.push_back(x87::from_f64(sign | exp | frac));
    }
    // Full 64-bit mantissa values (must not lose precision or double-round)
    for (int i = 0; i < 30; i++) {
        uint16_t sign = (splitmix64(rng) & 1) ? 0x8000u : 0u;
        uint16_t exp = (uint16_t)(16383 - 20 + (splitmix64(rng) % 41));
        uint64_t mant = 0x8000000000000000ull | splitmix64(rng);
        v.push_back({mant, (uint16_t)(sign | exp)});
    }
    return v;
}

int run_suite(uint32_t mxcsr) {
    Context ctx{};
    sse::ldmxcsr(ctx, mxcsr);
    const auto corpus = make_corpus();
    const uint16_t pcs[3] = {0, 2, 3};  // 24-bit, 53-bit, 64-bit
    uint64_t checked = 0;

    // 1. from_int across edges + random 64-bit ints
    std::vector<int64_t> ints = {0, 1, -1, 2, -2, 3, -3, 127, -128, 32767, -32768,
                                 0x7fffffffll, -0x80000000ll, 0x7fffffffffffffffll,
                                 (int64_t)0x8000000000000000ull};
    uint64_t rng = 0xfedcba9876543210ull ^ mxcsr;
    for (int i = 0; i < 5000; i++) ints.push_back((int64_t)splitmix64(rng));
    for (int64_t v : ints) {
        x87::set_fast_path(true);
        F80 fast = x87::from_int(v);
        x87::set_fast_path(false);
        F80 ref = x87::from_int(v);
        if (!eq(fast, ref)) {
            std::fprintf(stderr, "from_int(%lld) mismatch: fast=(%016llx,%04x) ref=(%016llx,%04x)\n",
                         (long long)v, (unsigned long long)fast.mant, fast.se,
                         (unsigned long long)ref.mant, ref.se);
            return 1;
        }
        checked++;
    }

    // 2. from_f32 / from_f64 across edges + random bits
    for (int i = 0; i < 10000; i++) {
        uint32_t b32 = (uint32_t)splitmix64(rng);
        if (i == 0) b32 = 0;
        else if (i == 1) b32 = 0x80000000u;
        else if (i == 2) b32 = 0x7f800000u;
        else if (i == 3) b32 = 0x7f800001u;
        else if (i == 4) b32 = 0x00000001u;
        x87::set_fast_path(true);
        F80 f1 = x87::from_f32(b32);
        x87::set_fast_path(false);
        F80 r1 = x87::from_f32(b32);
        if (!eq(f1, r1)) {
            std::fprintf(stderr, "from_f32(%08x) mismatch\n", b32);
            return 1;
        }
        uint64_t b64 = splitmix64(rng);
        if (i == 0) b64 = 0;
        else if (i == 1) b64 = 0x8000000000000000ull;
        else if (i == 2) b64 = 0x7ff0000000000000ull;
        else if (i == 3) b64 = 0x7ff0000000000001ull;
        else if (i == 4) b64 = 1ull;
        x87::set_fast_path(true);
        F80 f2 = x87::from_f64(b64);
        x87::set_fast_path(false);
        F80 r2 = x87::from_f64(b64);
        if (!eq(f2, r2)) {
            std::fprintf(stderr, "from_f64(%016llx) mismatch\n", (unsigned long long)b64);
            return 1;
        }
        checked += 2;
    }

    // 3. to_f32, to_f64, to_int across all rounding modes and bit widths
    for (int rc = 0; rc < 4; rc++) {
        X87 s;
        s.cw = (uint16_t)(0x027f | (rc << 10));
        for (F80 v : corpus) {
            x87::set_fast_path(true);
            uint32_t f32_fast = x87::to_f32(s, v);
            uint64_t f64_fast = x87::to_f64(s, v);
            x87::set_fast_path(false);
            uint32_t f32_ref = x87::to_f32(s, v);
            uint64_t f64_ref = x87::to_f64(s, v);
            if (f32_fast != f32_ref || f64_fast != f64_ref) {
                std::fprintf(stderr, "to_f32/f64 mismatch rc=%d v=(%016llx,%04x)\n",
                             rc, (unsigned long long)v.mant, v.se);
                return 1;
            }
            for (int bits : {16, 32, 64}) {
                for (bool trunc : {false, true}) {
                    x87::set_fast_path(true);
                    int64_t i_fast = x87::to_int(s, v, bits, trunc);
                    x87::set_fast_path(false);
                    int64_t i_ref = x87::to_int(s, v, bits, trunc);
                    if (i_fast != i_ref) {
                        std::fprintf(stderr, "to_int mismatch rc=%d bits=%d trunc=%d v=(%016llx,%04x): fast=%lld ref=%lld\n",
                                     rc, bits, (int)trunc, (unsigned long long)v.mant, v.se,
                                     (long long)i_fast, (long long)i_ref);
                        return 1;
                    }
                    checked++;
                }
            }
        }
    }

    // 4. Pairwise add, sub, mul, div, compare across all PC and RC combinations
    for (uint16_t pc : pcs) {
        for (uint16_t rc = 0; rc < 4; rc++) {
            X87 s;
            s.cw = (uint16_t)(0x007f | (pc << 8) | (rc << 10));
            for (size_t i = 0; i < corpus.size(); i++) {
                // Sample stride to keep runtime <1s while covering all special/random pairs.
                const size_t step = (i < 42) ? 1 : 3;
                for (size_t j = 0; j < corpus.size(); j += step) {
                    const F80 a = corpus[i], b = corpus[j];
                    x87::set_fast_path(true);
                    const F80 fa = x87::add(s, a, b);
                    const F80 fs = x87::sub(s, a, b);
                    const F80 fm = x87::mul(s, a, b);
                    const F80 fd = x87::div(s, a, b);
                    const int fc = x87::compare(a, b);
                    x87::set_fast_path(false);
                    const F80 ra = x87::add(s, a, b);
                    const F80 rs = x87::sub(s, a, b);
                    const F80 rm = x87::mul(s, a, b);
                    const F80 rd = x87::div(s, a, b);
                    const int rc_cmp = x87::compare(a, b);
                    if (!eq(fa, ra) || !eq(fs, rs) || !eq(fm, rm) || !eq(fd, rd) || fc != rc_cmp) {
                        std::fprintf(stderr,
                                     "op mismatch mxcsr=%x pc=%u rc=%u a=(%016llx,%04x) b=(%016llx,%04x)\n"
                                     "  add: (%016llx,%04x) vs (%016llx,%04x)\n"
                                     "  sub: (%016llx,%04x) vs (%016llx,%04x)\n"
                                     "  mul: (%016llx,%04x) vs (%016llx,%04x)\n"
                                     "  div: (%016llx,%04x) vs (%016llx,%04x)\n"
                                     "  cmp: %d vs %d\n",
                                     mxcsr, pc, rc, (unsigned long long)a.mant, a.se,
                                     (unsigned long long)b.mant, b.se,
                                     (unsigned long long)fa.mant, fa.se, (unsigned long long)ra.mant, ra.se,
                                     (unsigned long long)fs.mant, fs.se, (unsigned long long)rs.mant, rs.se,
                                     (unsigned long long)fm.mant, fm.se, (unsigned long long)rm.mant, rm.se,
                                     (unsigned long long)fd.mant, fd.se, (unsigned long long)rd.mant, rd.se,
                                     fc, rc_cmp);
                        return 1;
                    }
                    checked += 5;
                }
            }
        }
    }
    x87::set_fast_path(true);
    std::printf("x87_fast_test(mxcsr=0x%04x): %llu checks passed\n", mxcsr, (unsigned long long)checked);
    return 0;
}

}  // namespace

int main() {
    // Test default MXCSR (nearest, no FTZ), non-nearest rounding, and FTZ/DAZ.
    for (uint32_t mxcsr : {0x1f80u, 0x3f80u, 0x5f80u, 0x7f80u, 0x9fc0u}) {
        if (run_suite(mxcsr) != 0) return 1;
    }
    Context reset{};
    sse::ldmxcsr(reset, 0x1f80u);
    return 0;
}
