#include "scimitar/x87.h"

#include <cstdio>
#include <cstring>

int main() {
    using namespace scimitar;
    X87 s;
    // The Windows math library tests the low seven bits before using SSE2.
    // 0x0e3f requests double precision, truncation and masked exceptions.
    const struct { uint16_t input, expected; } cases[] = {
        {0x0e3f, 0x0e7f}, {0x027f, 0x027f}, {0, 0x0040}, {0xffff, 0x1f7f},
    };
    for (auto [input, expected] : cases) {
        x87::load_cw(s, input);
        uint8_t env[28];
        x87::store_env(s, env);
        uint16_t stored;
        std::memcpy(&stored, env, sizeof stored);
        std::memcpy(env, &input, sizeof input);
        x87::init(s);
        x87::load_env(s, env);
        if (stored != expected || s.cw != expected) {
            std::fprintf(stderr, "cw %04x: stored %04x, restored %04x, expected %04x\n",
                         input, stored, s.cw, expected);
            return 1;
        }
    }
    return 0;
}
