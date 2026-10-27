// IOKit imports. HID (game pads, raw mouse) reports no devices for now, so
// input comes from the shell's events; service lookups find nothing.
#include <cstring>

#include "bridge.h"
#include "scimitar/imports.h"
#include "scimitar/runtime.h"

namespace scimitar::imports {

namespace {
constexpr uint32_t kHIDManager = 0x01d00001;
}

// IOHIDManagerRef IOHIDManagerCreate(CFAllocatorRef, IOOptionBits)
void imp_IOHIDManagerCreate(Context& c) { shim_return(c, kHIDManager); }
void imp_IOHIDManagerSetDeviceMatching(Context& c) { shim_return(c, 0); }
// CFSetRef IOHIDManagerCopyDevices(IOHIDManagerRef): an empty set (sets are arrays in the bridge)
void imp_IOHIDManagerCopyDevices(Context& c) { shim_return(c, bridge::make_array(c, {})); }
// CFMutableDictionaryRef IOServiceMatching(const char* name)
void imp_IOServiceMatching(Context& c) {
    bridge::Object d;
    d.mutable_ = true;
    shim_return(c, bridge::make(c, bridge::Kind::Dictionary, "NSMutableDictionary", std::move(d)));
}
// kern_return_t IOServiceGetMatchingServices(mach_port_t, CFDictionaryRef, io_iterator_t* out)
void imp_IOServiceGetMatchingServices(Context& c) {
    c.mem->write<uint32_t>(arg32(c, 2), 0);
    shim_return(c, 0);
}
void imp_IOServiceGetMatchingService(Context& c) { shim_return(c, 0); }
void imp_IOIteratorNext(Context& c) { shim_return(c, 0); }
void imp_IOObjectRelease(Context& c) { shim_return(c, 0); }
void imp_IORegistryEntryCreateCFProperty(Context& c) { shim_return(c, 0); }
// kern_return_t IORegistryEntryGetParentEntry(io_registry_entry_t, const io_name_t plane, io_registry_entry_t* parent)
void imp_IORegistryEntryGetParentEntry(Context& c) {
    c.mem->write<uint32_t>(arg32(c, 2), 0);
    shim_return(c, 0xe00002c0);  // kIOReturnNoDevice
}

}  // namespace scimitar::imports

namespace scimitar {
namespace {
using namespace imports;
#define S(N) {"_" #N, imp_##N},
const ImportShim kIOKit[] = {
    S(IOHIDManagerCreate) S(IOHIDManagerSetDeviceMatching) S(IOHIDManagerCopyDevices) S(IOServiceMatching)
    S(IOServiceGetMatchingServices) S(IOServiceGetMatchingService) S(IOIteratorNext) S(IOObjectRelease)
    S(IORegistryEntryCreateCFProperty) S(IORegistryEntryGetParentEntry)
};
#undef S
SCIMITAR_REGISTER_SHIMS(kIOKit);
}  // namespace
}  // namespace scimitar
