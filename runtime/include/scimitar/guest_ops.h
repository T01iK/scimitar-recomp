#pragma once
// Helpers used by generated code. `M` is the host base of guest memory.
#include <cstdint>
#include <cstring>

#include "scimitar/context.h"
#include "scimitar/guest_memory.h"

namespace scimitar::ops {

inline uint8_t rd8(const uint8_t* M, uint32_t a) { return M[a]; }
inline uint16_t rd16(const uint8_t* M, uint32_t a) {
    uint16_t v;
    std::memcpy(&v, M + a, 2);
    return v;
}
inline uint32_t rd32(const uint8_t* M, uint32_t a) {
    uint32_t v;
    std::memcpy(&v, M + a, 4);
    return v;
}
inline void wr8(uint8_t* M, uint32_t a, uint8_t v) { M[a] = v; }
inline void wr16(uint8_t* M, uint32_t a, uint16_t v) { std::memcpy(M + a, &v, 2); }
inline void wr32(uint8_t* M, uint32_t a, uint32_t v) { std::memcpy(M + a, &v, 4); }

// x86 PF: set when the low byte of the result has an even number of 1 bits.
inline bool parity(uint32_t v) { return (__builtin_popcount(v & 0xff) & 1) == 0; }

}  // namespace scimitar::ops
