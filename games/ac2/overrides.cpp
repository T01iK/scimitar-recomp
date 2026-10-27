// Hand-written replacements for AC2 functions, linked in place of their
// translations (scimitar-recomp --override SYMBOL). Each keeps the function's
// guest calling convention.
#include "scimitar/orbit.h"
#include "scimitar/runtime.h"

namespace generated {

// mg::orbitclient::LibraryLoader::PrivLoadLibrary() at 0x00abccc0, run once
// by LibraryLoader::GetInstance on a zeroed 0x60-byte loader: +0 library
// handle, +4 error code (0 = loaded), +8..+0x5c the 22 MgOrbitdll* functions in
// dlsym order. Orbit is not ported (see docs/PLAN.md): instead of finding the
// launcher and dlopen'ing ubiorbitapi_r2.dylib, install the local replacement.
void f_00abccc0(scimitar::Context& c) {
    const uint32_t self = scimitar::arg32(c, 0);
    c.mem->write<uint32_t>(self + 0, 0x0b17a000);  // any non-null handle
    c.mem->write<uint32_t>(self + 4, 0);
    const uint32_t* fns = scimitar::orbit::functions();
    for (int k = 0; k < scimitar::orbit::kFunctionCount; k++)
        c.mem->write<uint32_t>(self + 8 + 4 * (uint32_t)k, fns[k]);
    scimitar::shim_return(c, 0);
}

}  // namespace generated
