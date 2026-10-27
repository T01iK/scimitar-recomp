#pragma once
// The x87 FPU for generated code. Registers hold real 80-bit extended values;
// loads from float/double/int are exact, and stores and arithmetic round as
// the control word says (rounding control and precision control), so results
// match the original hardware (and Unicorn) bit for bit. The game uses x87
// mainly to return float/double values in ST0 (the i386 ABI) and for 64-bit
// integer conversions, so speed does not matter here.
#include <cstdint>

namespace scimitar {

// An 80-bit extended value: sign and 15-bit exponent in `se`, explicit 64-bit
// significand in `mant`.
struct F80 {
    uint64_t mant = 0;
    uint16_t se = 0;
};

struct X87 {
    F80 r[8];             // physical registers
    uint32_t top = 0;     // ST(i) is r[(top + i) & 7]
    uint8_t valid = 0;    // bit per physical register: holds a value (tag != empty)
    uint16_t cw = 0x037f; // control word: all exceptions masked, extended, nearest
};

namespace x87 {

// Conversions in (exact).
F80 from_f32(uint32_t bits);
F80 from_f64(uint64_t bits);
F80 from_int(int64_t v);
constexpr F80 kZero{0, 0};
constexpr F80 kOne{0x8000000000000000ull, 0x3fff};

// Conversions out, rounded by the control word's rounding control.
uint32_t to_f32(const X87& s, F80 v);
uint64_t to_f64(const X87& s, F80 v);
// To a `bits`-wide integer (16, 32, 64), rounding by the control word or, for
// fisttp, truncating. Out of range and NaN give the "integer indefinite"
// (only the sign bit set).
int64_t to_int(const X87& s, F80 v, int bits, bool truncate);

// Arithmetic, rounded to the control word's precision and rounding control.
F80 add(const X87& s, F80 a, F80 b);
F80 sub(const X87& s, F80 a, F80 b);
F80 mul(const X87& s, F80 a, F80 b);
F80 div(const X87& s, F80 a, F80 b);
inline F80 chs(F80 a) { return {a.mant, (uint16_t)(a.se ^ 0x8000)}; }
inline F80 abs(F80 a) { return {a.mant, (uint16_t)(a.se & 0x7fff)}; }

// Test harnesses compare against Unicorn, whose QEMU base differs from x86
// hardware in two places: 32/64-bit fisttp of an out-of-range value saturates
// instead of storing the integer indefinite, and converting a signalling NaN
// (loads from float/double, stores to them) does not quiet it. When enabled, this runtime does the same (tests only; the
// default is the hardware behaviour).
void set_qemu_compat(bool on);

// The value an empty register reads as (stack underflow, masked): the
// default quiet NaN.
constexpr F80 kIndefinite{0xc000000000000000ull, 0xffff};

inline F80& st(X87& s, int i) { return s.r[(s.top + i) & 7]; }
inline F80 get(const X87& s, int i) {
    const uint32_t p = (s.top + i) & 7;
    return s.valid >> p & 1 ? s.r[p] : kIndefinite;
}
inline void set(X87& s, int i, F80 v) {
    const uint32_t p = (s.top + i) & 7;
    s.r[p] = v;
    s.valid |= 1u << p;
}
inline void push(X87& s, F80 v) {
    s.top = (s.top - 1) & 7;
    s.r[s.top] = v;
    s.valid |= 1u << s.top;
}
inline void pop(X87& s) {
    s.valid &= ~(1u << s.top);
    s.top = (s.top + 1) & 7;
}

// MMX registers alias the x87 registers: mmN is the significand of physical
// register N. Writing one sets its exponent field to all ones, and every MMX
// instruction sets TOP to 0 and marks all registers in use; emms empties them.
inline uint64_t mm(X87& s, int n) {
    s.top = 0;
    s.valid = 0xff;
    return s.r[n].mant;
}
inline void set_mm(X87& s, int n, uint64_t v) {
    s.top = 0;
    s.valid = 0xff;
    s.r[n] = {v, 0xffff};
}
inline void emms(X87& s) { s.valid = 0; }

}  // namespace x87
}  // namespace scimitar
