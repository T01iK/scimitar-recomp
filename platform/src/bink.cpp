// Bink video imports (libBinkMachOx86.dylib). Not decoded yet: BinkOpen fails,
// as for a missing file, and the game goes on without its videos. The FFmpeg
// implementation (PLAN.md decisions: all 86 .bik files decode with FFmpeg)
// replaces this.
#include <cstdio>
#include <cstdlib>

#include "scimitar/imports.h"
#include "scimitar/runtime.h"

namespace scimitar::imports {

void imp_BinkSetMemory(Context& c) { shim_return(c, 0); }
// HBINK BinkOpen(const char* name, U32 flags)
void imp_BinkOpen(Context& c) {
    if (std::getenv("SCIMITAR_VERBOSE"))
        std::fprintf(stderr, "BinkOpen(%s): videos are not supported yet\n", (const char*)c.mem->ptr(arg32(c, 0)));
    shim_return(c, 0);
}
void imp_BinkClose(Context& c) { shim_return(c, 0); }
void imp_BinkSetVolume(Context& c) { shim_return(c, 0); }
void imp_BinkSetSoundTrack(Context& c) { shim_return(c, 0); }

}  // namespace scimitar::imports

namespace scimitar {
namespace {
using namespace imports;
#define S(N) {"_" #N, imp_##N},
const ImportShim kBink[] = {S(BinkSetMemory) S(BinkOpen) S(BinkClose) S(BinkSetVolume) S(BinkSetSoundTrack)};
#undef S
SCIMITAR_REGISTER_SHIMS(kBink);
}  // namespace
}  // namespace scimitar
