#include "scimitar/runtime.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

namespace scimitar::overrides {
void ov_sub_02173090(Context& c);
}

namespace {

using namespace scimitar;

bool near(float a, float b, float eps = 1e-4f) {
    return std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) <= eps;
}

void write_motion_state(GuestMemory& m, uint32_t ms, float inv_dt, float angle) {
    std::memset(m.ptr(ms), 0, 0xa0);
    // 90 deg rotation around Z in m_transform (col0=(0,1,0), col1=(-1,0,0), col2=(0,0,1), t=(10,20,30)).
    const float xf[16] = {
        0, 1, 0, 0,
        -1, 0, 0, 0,
        0, 0, 1, 0,
        10, 20, 30, 0,
    };
    std::memcpy(m.ptr(ms), xf, sizeof xf);
    // pos0 = (1, 2, 3, t0=5.0), pos1 = (4, 5, 6, inv_dt)
    const float p0[4] = {1, 2, 3, 5.0f};
    const float p1[4] = {4, 5, 6, inv_dt};
    // q0 = identity (0,0,0,1), q1 = 90 deg around Z (0,0,sin45,cos45)
    const float q0[4] = {0, 0, 0, 1};
    const float q1[4] = {0, 0, 0.70710678f, 0.70710678f};
    const float com[4] = {0.5f, -0.25f, 0.1f, 0};
    std::memcpy(m.ptr(ms + 0x40), p0, sizeof p0);
    std::memcpy(m.ptr(ms + 0x50), p1, sizeof p1);
    std::memcpy(m.ptr(ms + 0x60), q0, sizeof q0);
    std::memcpy(m.ptr(ms + 0x70), q1, sizeof q1);
    std::memcpy(m.ptr(ms + 0x80), com, sizeof com);
    m.write<float>(ms + 0x9c, angle);
}

void invoke(GuestMemory& m, uint32_t stack, uint32_t ms, uint32_t out) {
    Context c;
    c.mem = &m;
    c.esp = stack - 16;
    m.write<uint32_t>(c.esp + 0, 0xdeadbeefu);  // return address
    m.write<uint32_t>(c.esp + 4, ms);
    m.write<uint32_t>(c.esp + 8, out);
    overrides::ov_sub_02173090(c);
}

}  // namespace

int main() {
    GuestMemory m;
    m.commit(0x04000000u, 0x20000u);
    const uint32_t stack = 0x04010000u;
    const uint32_t ms = 0x04011000u;
    const uint32_t out = 0x04012000u;

    const struct {
        float inv_dt, angle;
        uint32_t want_count;
    } cases[] = {
        {0.0f, 1.0f, 0},
        {std::numeric_limits<float>::quiet_NaN(), 1.0f, 0},
        {60.0f, 0.0f, 1},
        {60.0f, 0.2f, 1},
        {60.0f, 0.6f, 1},
        {60.0f, 0.81f, 2},
        {60.0f, 1.3f, 2},
        {60.0f, 1.6f, 3},
        {60.0f, 2.4f, 4},
        {60.0f, 3.1415925f, 4},
        // Previously overflowed m_transforms[4] into m_numTransforms (+0x110) / crashed:
        {60.0f, 3.1415928f, 4},
        {60.0f, 3.141593f, 4},
        {60.0f, 3.54f, 4},
        {60.0f, 4.0f, 4},
        {60.0f, 5.0f, 4},
        {60.0f, 100.0f, 4},
        {60.0f, std::numeric_limits<float>::infinity(), 1},
        {60.0f, std::numeric_limits<float>::quiet_NaN(), 1},
        {60.0f, -2.5f, 1},
    };

    for (auto [inv_dt, angle, want] : cases) {
        write_motion_state(m, ms, inv_dt, angle);
        std::memset(m.ptr(out), 0xaa, 0x200);
        m.write<uint32_t>(out + 0x114, 0x12345678u);  // canary in padding after m_numTransforms
        invoke(m, stack, ms, out);
        const uint32_t got = m.read<uint32_t>(out + 0x110);
        if (got != want) {
            std::fprintf(stderr, "angle=%g inv_dt=%g: m_numTransforms=%u, want %u\n", angle, inv_dt, got, want);
            return 1;
        }
        if (m.read<uint32_t>(out + 0x00) != ms || m.read<uint32_t>(out + 0x114) != 0x12345678u) {
            std::fprintf(stderr, "angle=%g: out header or canary corrupted\n", angle);
            return 1;
        }
        // Check m_endTransformInv (+0x160): inv(rotZ(+90), t=(10,20,30)) -> t_inv = (-20, 10, -30).
        const float tx = m.read<float>(out + 0x190);
        const float ty = m.read<float>(out + 0x194);
        const float tz = m.read<float>(out + 0x198);
        if (!near(tx, -20.0f) || !near(ty, 10.0f) || !near(tz, -30.0f)) {
            std::fprintf(stderr, "angle=%g: bad inv transform (%g, %g, %g)\n", angle, tx, ty, tz);
            return 1;
        }
        // Check m_startTransform (+0x120): q0=id, pos0=(1,2,3), com=(0.5,-0.25,0.1) -> t=(0.5,2.25,2.9).
        const float sx = m.read<float>(out + 0x150);
        const float sy = m.read<float>(out + 0x154);
        const float sz = m.read<float>(out + 0x158);
        if (!near(sx, 0.5f) || !near(sy, 2.25f) || !near(sz, 2.9f)) {
            std::fprintf(stderr, "angle=%g: bad start transform (%g, %g, %g)\n", angle, sx, sy, sz);
            return 1;
        }
        // Check every written transform has a finite positive expansion factor in t.w.
        for (uint32_t k = 0; k < got; k++) {
            const float exp = m.read<float>(out + 0x10 + k * 0x40 + 0x3c);
            if (!std::isfinite(exp) || exp < 1.0f || exp > 10.0f) {
                std::fprintf(stderr, "angle=%g sample %u: bad expansion %g\n", angle, k, exp);
                return 1;
            }
        }
    }
    return 0;
}
