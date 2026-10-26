#pragma once
// Loads the game executable's segments into guest memory at their original
// addresses (the executable is not position-independent).
#include <cstdint>
#include <map>
#include <memory>
#include <string>

#include "macho.h"
#include "scimitar/guest_memory.h"

namespace scimitar {

// Imported data symbols (non-lazy pointer slots bound by dyld) get placeholder
// storage here until the platform layer provides real objects.
constexpr uint32_t kImportDataBase = 0x7f000000;
constexpr uint32_t kImportDataSlot = 64;

struct LoadedImage {
    std::unique_ptr<recomp::Image> image;
    std::map<std::string, uint32_t> import_data;  // import name -> placeholder address
};

LoadedImage load_image(GuestMemory& mem, const std::string& path);

}  // namespace scimitar
