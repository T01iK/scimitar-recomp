// Exact x87 extended-precision arithmetic (see scimitar/x87.h).
//
// Values are unpacked to sign, exponent and a 128-bit significand normalised
// with its leading one at bit 126 (one bit of headroom for additions), so the
// value is sig * 2^(exp - 126). That leaves 63 bits below a 64-bit mantissa,
// enough to round every operation correctly with a sticky bit.
#include "scimitar/x87.h"

#include <utility>

namespace scimitar::x87 {

namespace {

bool g_qemu = false;

using u128 = unsigned __int128;

enum Class { kZeroC, kFinite, kInf, kNaN };

struct U {
    bool sign = false;
    Class cls = kZeroC;
    int32_t exp = 0;
    u128 sig = 0;
    uint64_t nan_mant = 0;  // NaN significand, for propagation
};

constexpr int kTop = 126;

int clz128(u128 v) {
    const uint64_t hi = (uint64_t)(v >> 64), lo = (uint64_t)v;
    return hi ? __builtin_clzll(hi) : 64 + __builtin_clzll(lo);
}

u128 shift_right_sticky(u128 v, int n) {
    if (n <= 0) return v;
    if (n >= 128) return v != 0;
    const u128 lost = v & (((u128)1 << n) - 1);
    return (v >> n) | (lost != 0);
}

void normalize(U& u) {
    const int lz = clz128(u.sig);
    const int shift = lz - (127 - kTop);
    if (shift > 0) u.sig <<= shift;
    else if (shift < 0) u.sig = shift_right_sticky(u.sig, -shift);
    u.exp -= shift;
}

U unpack(F80 v) {
    U u;
    u.sign = v.se >> 15;
    const int e = v.se & 0x7fff;
    if (e == 0x7fff) {
        if ((v.mant << 1) == 0) u.cls = kInf;
        else {
            u.cls = kNaN;
            u.nan_mant = v.mant;
        }
        return u;
    }
    if (v.mant == 0) return u;  // zero (also a pseudo-denormal zero)
    if (e != 0 && !(v.mant >> 63)) {  // unnormal: invalid operand on a 387 and later
        u.cls = kNaN;
        u.nan_mant = kIndefinite.mant;
        u.sign = true;
        return u;
    }
    u.cls = kFinite;
    u.sig = (u128)v.mant << 63;  // bit 63 of mant -> bit 126
    u.exp = e == 0 ? -16382 : e - 16383;
    normalize(u);
    return u;
}

int rounding(const X87& s) { return s.cw >> 10 & 3; }  // 0 nearest, 1 down, 2 up, 3 zero

int precision(const X87& s) {
    switch (s.cw >> 8 & 3) {
    case 0: return 24;
    case 2: return 53;
    default: return 64;
    }
}

// Rounds the finite value `u` to `prec` significant bits with exponent range
// [emin, emax] (denormals below emin). On return, `kept` holds the rounded
// significand (`prec` bits, leading one at bit prec-1 unless denormal), and
// `exp` its exponent; `overflow` is set when the result exceeds emax.
struct Rounded {
    uint64_t kept = 0;
    int32_t exp = 0;
    bool overflow = false, denormal = false;
};

Rounded round(const U& u, int prec, int32_t emin, int32_t emax, int rc) {
    Rounded r;
    u128 sig = u.sig;
    int32_t exp = u.exp;
    if (exp < emin) {
        sig = shift_right_sticky(sig, emin - exp);
        exp = emin;
    }
    const int drop = kTop + 1 - prec;
    u128 kept = sig >> drop;
    const u128 rest = sig & (((u128)1 << drop) - 1);
    const u128 half = (u128)1 << (drop - 1);
    bool inc = false;
    switch (rc) {
    case 0: inc = rest > half || (rest == half && (kept & 1)); break;
    case 1: inc = u.sign && rest != 0; break;
    case 2: inc = !u.sign && rest != 0; break;
    default: break;
    }
    if (inc) {
        kept++;
        if (kept >> prec) {  // carried out: 1.111.. rounded up to 10.000..
            kept >>= 1;
            exp++;
        }
    }
    r.kept = (uint64_t)kept;
    r.exp = exp;
    r.denormal = !(r.kept >> (prec - 1));
    r.overflow = exp > emax;
    return r;
}

// Rounding an overflowing result: infinity, or the largest finite value when
// the rounding direction is toward zero for this sign.
bool overflow_to_inf(bool sign, int rc) {
    return rc == 0 || (rc == 1 && sign) || (rc == 2 && !sign);
}

F80 pack(const U& u, int prec, int rc) {
    const uint16_t sign = u.sign ? 0x8000 : 0;
    switch (u.cls) {
    case kZeroC: return {0, sign};
    case kInf: return {0x8000000000000000ull, (uint16_t)(sign | 0x7fff)};
    case kNaN: return {u.nan_mant | 0x4000000000000000ull, (uint16_t)(sign | 0x7fff)};
    default: break;
    }
    const Rounded r = round(u, prec, -16382, 16383, rc);
    if (r.overflow) {
        if (overflow_to_inf(u.sign, rc)) return {0x8000000000000000ull, (uint16_t)(sign | 0x7fff)};
        const uint64_t max = prec == 64 ? ~0ull : (~0ull << (64 - prec));
        return {max, (uint16_t)(sign | 0x7ffe)};
    }
    const uint64_t mant = r.kept << (64 - prec);
    if (mant == 0) return {0, sign};
    if (!(mant >> 63)) return {mant, sign};  // denormal
    return {mant, (uint16_t)(sign | (r.exp + 16383))};
}

// x87 NaN propagation: the operand that is a NaN (quieted); of two NaNs, the
// one with the larger significand.
F80 propagate(const U& a, const U& b) {
    const uint64_t q = 0x4000000000000000ull;
    if (a.cls == kNaN && b.cls == kNaN) {
        const U& w = (a.nan_mant | q) >= (b.nan_mant | q) ? a : b;
        return {w.nan_mant | q, (uint16_t)((w.sign ? 0x8000 : 0) | 0x7fff)};
    }
    const U& w = a.cls == kNaN ? a : b;
    return {w.nan_mant | q, (uint16_t)((w.sign ? 0x8000 : 0) | 0x7fff)};
}

uint64_t pack_ieee(const U& u, int prec, int ebits, int rc) {
    const int bias = (1 << (ebits - 1)) - 1;
    const uint64_t sign = (uint64_t)u.sign << (prec + ebits - 1);
    const uint64_t inf = ((uint64_t)((1 << ebits) - 1)) << (prec - 1);
    switch (u.cls) {
    case kZeroC: return sign;
    case kInf: return sign | inf;
    case kNaN: {  // quieted (QEMU keeps a signalling NaN signalling)
        const uint64_t frac = (u.nan_mant << 1) >> (64 - (prec - 1));
        return sign | inf | frac | (g_qemu ? 0 : 1ull << (prec - 2));
    }
    default: break;
    }
    const Rounded r = round(u, prec, 1 - bias, bias, rc);
    if (r.overflow) {
        if (overflow_to_inf(u.sign, rc)) return sign | inf;
        return sign | (inf - 1);  // largest finite
    }
    const uint64_t frac = r.kept & ((1ull << (prec - 1)) - 1);
    if (r.denormal) return sign | frac;
    return sign | ((uint64_t)(r.exp + bias) << (prec - 1)) | frac;
}

U from_ieee(uint64_t bits, int prec, int ebits) {
    U u;
    const int bias = (1 << (ebits - 1)) - 1;
    u.sign = bits >> (prec + ebits - 1) & 1;
    const int e = (int)(bits >> (prec - 1) & ((1u << ebits) - 1));
    const uint64_t frac = bits & ((1ull << (prec - 1)) - 1);
    if (e == (1 << ebits) - 1) {
        if (frac == 0) u.cls = kInf;
        else {
            u.cls = kNaN;  // loading quiets a signalling NaN (QEMU: keeps it)
            u.nan_mant = (g_qemu ? 0x8000000000000000ull : 0xc000000000000000ull) |
                         (frac << (64 - prec));
        }
        return u;
    }
    if (e == 0 && frac == 0) return u;
    u.cls = kFinite;
    const uint64_t m = e == 0 ? frac : frac | (1ull << (prec - 1));
    u.sig = (u128)m << (kTop - (prec - 1));
    u.exp = e == 0 ? 1 - bias : e - bias;
    normalize(u);
    return u;
}

F80 exact(const U& u) {
    if (u.cls == kNaN && g_qemu)  // keep the significand as loaded
        return {u.nan_mant, (uint16_t)((u.sign ? 0x8000 : 0) | 0x7fff)};
    return pack(u, 64, 0);
}

}  // namespace

void set_qemu_compat(bool on) { g_qemu = on; }

F80 from_f32(uint32_t bits) { return exact(from_ieee(bits, 24, 8)); }
F80 from_f64(uint64_t bits) { return exact(from_ieee(bits, 53, 11)); }

F80 from_int(int64_t v) {
    U u;
    if (v == 0) return exact(u);
    u.cls = kFinite;
    u.sign = v < 0;
    const uint64_t m = u.sign ? 0 - (uint64_t)v : (uint64_t)v;
    u.sig = (u128)m << (kTop - 63);
    u.exp = 63;
    normalize(u);
    return exact(u);
}

uint32_t to_f32(const X87& s, F80 v) { return (uint32_t)pack_ieee(unpack(v), 24, 8, rounding(s)); }
uint64_t to_f64(const X87& s, F80 v) { return pack_ieee(unpack(v), 53, 11, rounding(s)); }

int64_t to_int(const X87& s, F80 v, int bits, bool truncate) {
    const int64_t indefinite = (int64_t)(~0ull << (bits - 1));  // e.g. 0x8000 sign-extended
    const U u = unpack(v);
    // QEMU's 32- and 64-bit fisttp saturate positive overflow (and NaN) to the
    // maximum; its 16-bit form stores the indefinite like the hardware.
    const int64_t positive_overflow = g_qemu && truncate && bits >= 32 ? ~indefinite : indefinite;
    if (u.cls == kZeroC) return 0;
    if (u.cls == kNaN) return positive_overflow;
    if (u.cls == kInf) return u.sign ? indefinite : positive_overflow;
    if (u.exp >= 64) return u.sign ? indefinite : positive_overflow;
    // Integer part and the bits below it.
    u128 ip, rest, half;
    const int shift = kTop - u.exp;  // >= 63
    if (shift >= 128) {  // |value| < 0.5
        ip = 0;
        rest = u.sig;
        half = ~(u128)0;
    } else {
        ip = u.sig >> shift;
        rest = u.sig & (((u128)1 << shift) - 1);
        half = (u128)1 << (shift - 1);
    }
    const int rc = truncate ? 3 : rounding(s);
    bool inc = false;
    switch (rc) {
    case 0: inc = rest > half || (rest == half && (ip & 1)); break;
    case 1: inc = u.sign && rest != 0; break;
    case 2: inc = !u.sign && rest != 0; break;
    default: break;
    }
    if (inc) ip++;
    const u128 limit = (u128)1 << (bits - 1);  // |min|
    if (u.sign ? ip > limit : ip >= limit) return u.sign ? indefinite : positive_overflow;
    return (int64_t)(u.sign ? 0 - (uint64_t)ip : (uint64_t)ip);
}

F80 add(const X87& s, F80 fa, F80 fb) {
    U a = unpack(fa), b = unpack(fb);
    const int rc = rounding(s);
    if (a.cls == kNaN || b.cls == kNaN) return propagate(a, b);
    if (a.cls == kInf || b.cls == kInf) {
        if (a.cls == kInf && b.cls == kInf && a.sign != b.sign) return kIndefinite;
        return exact(a.cls == kInf ? a : b);
    }
    if (a.cls == kZeroC && b.cls == kZeroC) {
        U z;
        z.sign = a.sign == b.sign ? a.sign : rc == 1;
        return exact(z);
    }
    if (a.cls == kZeroC) return pack(b, precision(s), rc);
    if (b.cls == kZeroC) return pack(a, precision(s), rc);
    if (a.exp < b.exp || (a.exp == b.exp && a.sig < b.sig)) std::swap(a, b);
    b.sig = shift_right_sticky(b.sig, a.exp - b.exp);
    U r;
    r.cls = kFinite;
    r.sign = a.sign;
    r.exp = a.exp;
    if (a.sign == b.sign) {
        r.sig = a.sig + b.sig;
    } else {
        r.sig = a.sig - b.sig;
        if (r.sig == 0) {
            U z;
            z.sign = rc == 1;
            return exact(z);
        }
    }
    normalize(r);
    return pack(r, precision(s), rc);
}

F80 sub(const X87& s, F80 a, F80 b) {
    const U ua = unpack(a), ub = unpack(b);
    if (ua.cls == kNaN || ub.cls == kNaN) return propagate(ua, ub);  // signs unchanged
    return add(s, a, chs(b));
}

F80 mul(const X87& s, F80 fa, F80 fb) {
    const U a = unpack(fa), b = unpack(fb);
    if (a.cls == kNaN || b.cls == kNaN) return propagate(a, b);
    U r;
    r.sign = a.sign != b.sign;
    if (a.cls == kInf || b.cls == kInf) {
        if (a.cls == kZeroC || b.cls == kZeroC) return kIndefinite;
        r.cls = kInf;
        return exact(r);
    }
    if (a.cls == kZeroC || b.cls == kZeroC) return exact(r);
    // 64-bit significands (leading one at bit 63) multiply exactly into 128 bits.
    const uint64_t ma = (uint64_t)(a.sig >> 63), mb = (uint64_t)(b.sig >> 63);
    r.cls = kFinite;
    r.sig = (u128)ma * mb;  // value = sig * 2^(ea + eb - 126)
    r.exp = a.exp + b.exp;
    normalize(r);
    return pack(r, precision(s), rounding(s));
}

F80 div(const X87& s, F80 fa, F80 fb) {
    const U a = unpack(fa), b = unpack(fb);
    if (a.cls == kNaN || b.cls == kNaN) return propagate(a, b);
    U r;
    r.sign = a.sign != b.sign;
    if (a.cls == kInf) {
        if (b.cls == kInf) return kIndefinite;
        r.cls = kInf;
        return exact(r);
    }
    if (b.cls == kInf) return exact(r);  // zero
    if (b.cls == kZeroC) {
        if (a.cls == kZeroC) return kIndefinite;
        r.cls = kInf;  // division by zero (masked)
        return exact(r);
    }
    if (a.cls == kZeroC) return exact(r);
    const uint64_t ma = (uint64_t)(a.sig >> 63), mb = (uint64_t)(b.sig >> 63);
    // Q = floor(ma * 2^k / mb) in [2^126, 2^127), by two 128/64 divisions.
    const int k = ma >= mb ? 126 : 127;
    const u128 n1 = (u128)ma << (k - 64);
    const u128 q1 = n1 / mb, r1 = n1 % mb;
    const u128 n2 = r1 << 64;
    const u128 q2 = n2 / mb, r2 = n2 % mb;
    r.cls = kFinite;
    r.sig = (q1 << 64) | q2 | (r2 != 0);
    r.exp = a.exp - b.exp - (k - 126);
    normalize(r);
    return pack(r, precision(s), rounding(s));
}

}  // namespace scimitar::x87
