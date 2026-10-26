#pragma once
// Native implementations of functions the game imports from macOS. Each shim
// follows i386 cdecl on the guest stack (see scimitar/runtime.h) and is named
// imp_<dyld name with non-identifier characters folded to '_'>.
#include <string>
#include <vector>

#include "scimitar/runtime.h"

namespace scimitar::imports {

void imp_read_UNIX2003(Context& c);  // _read$UNIX2003
void imp_lseek(Context& c);          // _lseek

}  // namespace scimitar::imports

namespace scimitar {

struct ImportShim {
    const char* dyld_name;
    GuestFn fn;
};

// Looks up a shim by its dyld name (e.g. "_lseek"); nullptr if none exists.
const ImportShim* find_import_shim(const std::string& dyld_name);

// When enabled, every shim call appends a line describing its arguments and
// result. Tests compare these traces between execution engines.
void set_import_trace(bool on);
std::vector<std::string>& import_trace();

}  // namespace scimitar
