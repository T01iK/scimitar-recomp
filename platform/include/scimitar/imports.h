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
void imp_memcpy(Context& c);         // _memcpy
void imp_memmove(Context& c);        // _memmove
void imp_free(Context& c);           // _free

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
bool import_trace_enabled();
std::vector<std::string>& import_trace();

}  // namespace scimitar
