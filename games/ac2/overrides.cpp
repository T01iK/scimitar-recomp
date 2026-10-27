// Hand-written replacements for AC2 functions, linked in place of their
// translations (scimitar-recomp --override SYMBOL). Each keeps the function's
// guest calling convention.
#include <cstdio>
#include <cstdlib>

#include "scimitar/gamepad.h"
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

// io_kit::Device (a joystick's): +0x18 its opened devices (12-byte entries,
// the IOHIDDeviceRef first), +0x1c their count, +0x20 vendor ID, +0x24 product
// ID, +0x28 product name (260 wchar_t). The Mac build never fills in the last
// three (the constructor leaves -1, -1 and whatever memory held), so every pad
// would get the generic type, whose bindings no shipped profile provides. For
// the virtual pad (scimitar/gamepad.h) these report the Xbox 360 controller,
// which PadIoKit's constructor turns into its built-in layout (pad type 6),
// and the pad's name, which the options menu lists.
namespace {
bool is_virtual_pad(scimitar::Context& c, uint32_t device) {
    const uint32_t pad = scimitar::hid_gamepad_device();
    const uint32_t devices = c.mem->read<uint32_t>(device + 0x18);
    return pad && devices && c.mem->read<uint16_t>(device + 0x1c) && c.mem->read<uint32_t>(devices) == pad;
}
}  // namespace

// unsigned long io_kit::Device::vendorId() const at 0x0023a720
void f_0023a720(scimitar::Context& c) {
    const uint32_t self = scimitar::arg32(c, 0);
    scimitar::shim_return(c, is_virtual_pad(c, self) ? scimitar::kGamepadVendor : c.mem->read<uint32_t>(self + 0x20));
}

// unsigned long io_kit::Device::productId() const at 0x0023a730
void f_0023a730(scimitar::Context& c) {
    const uint32_t self = scimitar::arg32(c, 0);
    scimitar::shim_return(c, is_virtual_pad(c, self) ? scimitar::kGamepadProduct : c.mem->read<uint32_t>(self + 0x24));
}

// const wchar_t* io_kit::Device::product() const at 0x0023a740 (UTF-32 on the Mac)
void f_0023a740(scimitar::Context& c) {
    const uint32_t self = scimitar::arg32(c, 0);
    if (is_virtual_pad(c, self)) {
        const std::string name = scimitar::hid_gamepad_name();
        uint32_t n = 0;
        for (size_t i = 0; i < name.size() && n < 259;) {  // UTF-8 -> UTF-32
            const unsigned char b = (unsigned char)name[i];
            const int len = b < 0x80 ? 1 : b < 0xe0 ? 2 : b < 0xf0 ? 3 : 4;
            uint32_t cp = len == 1 ? b : b & (0x3f >> (len - 1));
            for (int k = 1; k < len && i + k < name.size(); k++) cp = cp << 6 | ((unsigned char)name[i + k] & 0x3f);
            i += len;
            c.mem->write<uint32_t>(self + 0x28 + 4 * n++, cp);
        }
        c.mem->write<uint32_t>(self + 0x28 + 4 * n, 0);
    }
    scimitar::shim_return(c, self + 0x28);
}

// const char* GetPlatformName(Platform) at 0x00162920: an entry of the 8-byte
// name table at 0x01f42500 (0 "360", 1 "PC", 2 "PC_DX10", 3 "PS3", 4 "LRB",
// 5 "MAC"). FireItem::GetVariable answers the UI's PLATFORM variable with
// GetPlatformName(1), "PC". The UI movies are the consoles' too: on "360" and
// "PS3" they draw the controller's buttons, but the menus also drop what
// consoles lack (Exit to Desktop, ...). So while the pad is the selected input
// the in-game HUD (MultiComponentShowingFireItem, which asks once, when a game
// loads) and the memory start screens (MissionActivatorMenu) get "360", or
// "PS3" for a PlayStation controller; TitleMenu, PauseMenu and the material
// cache descriptor, the other caller, keep the real answer.
void f_00162920(scimitar::Context& c) {
    constexpr uint32_t kNames = 0x01f42500, kFireGetVariableReturn = 0x0168c6ac;
    constexpr uint32_t kHudVtable = 0x027e99c8, kMissionActivatorMenuVtable = 0x027eb768;  // __ZTV... + 8
    uint32_t platform = scimitar::arg32(c, 0);
    if (c.mem->read<uint32_t>(c.esp) == kFireGetVariableReturn) {
        // FireItem::GetVariable(this, ...) keeps a frame: its `this` is at [ebp + 8].
        const uint32_t vtable = c.mem->read<uint32_t>(c.mem->read<uint32_t>(c.ebp + 8));
        if ((vtable == kHudVtable || vtable == kMissionActivatorMenuVtable) && scimitar::gamepad_selected())
            platform = scimitar::gamepad_kind() == scimitar::GamepadKind::PlayStation ? 3 : 0;
        if (std::getenv("SCIMITAR_TRACE_INPUT"))
            std::fprintf(stderr, "ui: PLATFORM for the FireItem with vtable %08x: %s\n", vtable,
                         (const char*)c.mem->ptr(kNames + 8 * platform));
    }
    scimitar::shim_return(c, kNames + 8 * platform);
}

}  // namespace generated
