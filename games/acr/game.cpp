// Assassin's Creed Revelations (Windows): what the port's entry point
// (main.cpp) and the app's launcher need to know about it
// (games/common/game.h; the launcher's settings as AC1's, games/ac1/game.cpp),
// plus the bounds-guarded override for Havok's hkAabbUtil::initOffsetAabbInput.
#include "game.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "scimitar/runtime.h"

const game::Info game::kInfo = {
    .id = "acr",
    .title = "Assassin's Creed Revelations",
    .app_env = "ACR_EXE",
    .app_name = "Assassin's Creed Revelations",
    .default_app = "../windows-releases/Steam/Assassin's Creed Revelations",
    .saves = "acr/saves",
    .pad_proxy_selected = 0,
    .game_file = "ACRSP.exe",
    .launcher_settings = "full-screen stats aniso",
};

namespace scimitar::overrides {
namespace {

struct Vec4 {
    float x, y, z, w;
};

struct Xform {
    Vec4 c0, c1, c2, t;
};

Vec4 rd_vec4(GuestMemory& m, uint32_t addr) {
    Vec4 v;
    std::memcpy(&v, m.ptr(addr), sizeof v);
    return v;
}

void wr_xform(GuestMemory& m, uint32_t addr, const Xform& x) {
    std::memcpy(m.ptr(addr), &x, sizeof x);
}

Xform invert_transform(GuestMemory& m, uint32_t addr) {
    const Vec4 c0 = rd_vec4(m, addr + 0x00);
    const Vec4 c1 = rd_vec4(m, addr + 0x10);
    const Vec4 c2 = rd_vec4(m, addr + 0x20);
    const Vec4 t = rd_vec4(m, addr + 0x30);
    Xform inv{};
    inv.c0 = {c0.x, c1.x, c2.x, 0.0f};
    inv.c1 = {c0.y, c1.y, c2.y, 0.0f};
    inv.c2 = {c0.z, c1.z, c2.z, 0.0f};
    inv.t = {
        -(inv.c0.x * t.x + inv.c1.x * t.y + inv.c2.x * t.z),
        -(inv.c0.y * t.x + inv.c1.y * t.y + inv.c2.y * t.z),
        -(inv.c0.z * t.x + inv.c1.z * t.y + inv.c2.z * t.z),
        0.0f,
    };
    return inv;
}

Xform eval_swept_transform(const Vec4& pos0, const Vec4& pos1, const Vec4& q0, const Vec4& q1,
                           const Vec4& com_local, float frac) {
    const float w0 = 1.0f - frac;
    float qx = w0 * q0.x + frac * q1.x;
    float qy = w0 * q0.y + frac * q1.y;
    float qz = w0 * q0.z + frac * q1.z;
    float qw = w0 * q0.w + frac * q1.w;
    const float len2 = qx * qx + qy * qy + qz * qz + qw * qw;
    const float inv_len = len2 > 0.0f ? 1.0f / std::sqrt(len2) : 0.0f;
    qx *= inv_len;
    qy *= inv_len;
    qz *= inv_len;
    qw *= inv_len;

    const float xx = 2.0f * qx * qx, yy = 2.0f * qy * qy, zz = 2.0f * qz * qz;
    const float xy = 2.0f * qx * qy, xz = 2.0f * qx * qz, yz = 2.0f * qy * qz;
    const float wx = 2.0f * qw * qx, wy = 2.0f * qw * qy, wz = 2.0f * qw * qz;

    Xform out{};
    out.c0 = {1.0f - yy - zz, xy + wz, xz - wy, 0.0f};
    out.c1 = {xy - wz, 1.0f - xx - zz, yz + wx, 0.0f};
    out.c2 = {xz + wy, yz - wx, 1.0f - xx - yy, 0.0f};

    const float px = w0 * pos0.x + frac * pos1.x;
    const float py = w0 * pos0.y + frac * pos1.y;
    const float pz = w0 * pos0.z + frac * pos1.z;
    const float pw = w0 * pos0.w + frac * pos1.w;
    const float rx = out.c0.x * com_local.x + out.c1.x * com_local.y + out.c2.x * com_local.z;
    const float ry = out.c0.y * com_local.x + out.c1.y * com_local.y + out.c2.y * com_local.z;
    const float rz = out.c0.z * com_local.x + out.c1.z * com_local.y + out.c2.z * com_local.z;
    out.t = {px - rx, py - ry, pz - rz, pw};
    return out;
}

}  // namespace

// hkAabbUtil::initOffsetAabbInput(const hkMotionState* ms, OffsetAabbInput& out) at 0x02173090.
// Havok's original loop computes n = (angle + pi/8) / (pi/8) and writes samples into the
// 4-element array out->m_transforms[4] (0x10..0x10f) without checking numTransforms < 4.
// When angle exceeds 8 * float(pi/8) (~3.14159274f) even by 1 ULP, the 5th iteration
// overwrites out->m_numTransforms at +0x110 with col0.x (~0x3f800000 = 1,065,353,216),
// causing hkBvTreeAgent3::calcAabbAndQueryTree (0x020a2150) to walk past guest memory.
void ov_sub_02173090(Context& c) {
    GuestMemory& m = *c.mem;
    const uint32_t ms = arg32(c, 0);
    const uint32_t out = arg32(c, 1);

    m.write<uint32_t>(out + 0x00, ms);
    wr_xform(m, out + 0x160, invert_transform(m, ms));

    const Vec4 pos0 = rd_vec4(m, ms + 0x40);
    const Vec4 pos1 = rd_vec4(m, ms + 0x50);
    const Vec4 q0 = rd_vec4(m, ms + 0x60);
    const Vec4 q1 = rd_vec4(m, ms + 0x70);
    const Vec4 com_local = rd_vec4(m, ms + 0x80);

    const Xform start_xf = eval_swept_transform(pos0, pos1, q0, q1, com_local, 0.0f);
    wr_xform(m, out + 0x120, start_xf);

    const float inv_dt = pos1.w;
    if (inv_dt == 0.0f || !std::isfinite(inv_dt)) {  // matches original fcomp 0.0f + test $0x44; jnp (0 or NaN)
        m.write<uint32_t>(out + 0x110, 0);
        shim_return(c, 0);
        return;
    }

    constexpr double kPiOver8 = 0.39269909262657166;  // float(pi/8) promoted to double, as in 0x02420878
    constexpr double kPiOver4 = 0.7853981852531433;   // float(pi/4) promoted to double, as in 0x02332658
    constexpr float kSecPiOver8 = 1.0824f;            // 0x0255a1c0

    float angle = m.read<float>(ms + 0x9c);
    if (!std::isfinite(angle) || angle < 0.0f) angle = 0.0f;

    if ((double)angle <= kPiOver8) {
        Xform xf = start_xf;
        xf.t.w = 1.0f / (float)(1.0 - 0.5 * (double)angle * (double)angle);
        wr_xform(m, out + 0x10, xf);
        m.write<uint32_t>(out + 0x110, 1);
    } else if ((double)angle <= kPiOver4) {
        Xform xf = eval_swept_transform(pos0, pos1, q0, q1, com_local, 0.5f);
        xf.t.w = 1.0f / (float)(1.0 - 0.125 * (double)angle * (double)angle);
        wr_xform(m, out + 0x10, xf);
        m.write<uint32_t>(out + 0x110, 1);
    } else {
        float n = (float)(((double)angle + kPiOver8) / kPiOver8);
        float expand = kSecPiOver8;
        if (n > 9.0f) {
            // Cap to 4 evenly-spaced samples across [0, 1] so m_transforms[4] never overflows.
            n = 8.0f;
            const float half_step = std::min(angle * 0.125f, 1.4f);
            expand = std::max(kSecPiOver8, 1.0f / std::cos(half_step));
        }
        uint32_t count = 0;
        for (float i = 1.0f; (double)i < (double)n && count < 4; i += 2.0f) {
            const float frac = i / n;
            Xform xf = eval_swept_transform(pos0, pos1, q0, q1, com_local, frac);
            xf.t.w = expand;
            wr_xform(m, out + 0x10 + count * 0x40, xf);
            count++;
        }
        m.write<uint32_t>(out + 0x110, count);
    }
    shim_return(c, 0);
}

}  // namespace scimitar::overrides
