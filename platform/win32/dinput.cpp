// DirectInput 8 (dinput8!DirectInput8Create): the system keyboard and mouse,
// read from the window's Cocoa events (input.cpp). No joysticks are
// enumerated: game pads go through XInput.
#include <deque>
#include <mutex>

#include "com.h"
#include "win32.h"
#include "win32_window.h"

namespace scimitar::win32::dinput {

using namespace scimitar::win32::com;

constexpr uint32_t DI_OK = 0, DIERR_INVALIDPARAM = 0x80070057u, DIERR_DEVICENOTREG = 0x80040154u,
                   DIERR_UNSUPPORTED = 0x80004001u, DI_BUFFEROVERFLOW = 1;

struct Device : Native {
    bool keyboard = false;
    uint32_t data_size = 0;     // the data format's size (DIMOUSESTATE 16, DIMOUSESTATE2 20)
    uint32_t buffer_size = 0;   // DIPROP_BUFFERSIZE
    uint8_t last_keys[256] = {};
    struct Event {
        uint32_t ofs, data, time, seq;
    };
    std::deque<Event> events;
    uint32_t seq = 0;
};

struct Input : Native {};

uint32_t g_vt_input = 0, g_vt_device = 0;

bool guid_is(uint32_t g, uint32_t first) {
    // GUID_SysKeyboard 6F1D2B61-D5A0-11CF-BFC7-444553540000, GUID_SysMouse ...2B60...
    return rd(g) == first && rd(g + 4) == 0x11cfd5a0u && rd(g + 8) == 0x4544c7bfu && rd(g + 12) == 0x00005453u;
}

// Keyboard changes since the last read become buffered events.
void update_events(Device* d) {
    if (!d->keyboard || !d->buffer_size) return;
    uint8_t keys[256];
    keyboard_state(keys);
    for (uint32_t k = 0; k < 256; k++)
        if (keys[k] != d->last_keys[k]) {
            d->events.push_back({k, keys[k], 0, d->seq++});
            if (d->events.size() > d->buffer_size) d->events.pop_front();
        }
    std::memcpy(d->last_keys, keys, 256);
}

void in_CreateDevice(Context& c) {
    const uint32_t guid = arg(c, 1), out = arg(c, 2);
    auto* d = new Device;
    if (guid_is(guid, 0x6f1d2b61u)) d->keyboard = true;
    else if (!guid_is(guid, 0x6f1d2b60u)) {
        delete d;
        trace("DirectInput CreateDevice: not the keyboard or mouse");
        return ret(c, DIERR_DEVICENOTREG, 4);
    }
    trace("DirectInput CreateDevice(%s)", d->keyboard ? "keyboard" : "mouse");
    wr(out, create(g_vt_device, d));
    ret(c, DI_OK, 4);
}

void in_EnumDevices(Context& c) { ret(c, DI_OK, 5); }  // nothing besides the system keyboard and mouse
void in_GetDeviceStatus(Context& c) { ret(c, DI_OK, 2); }

void dv_GetCapabilities(Context& c) {
    Device* d = as<Device>(arg(c, 0));
    const uint32_t caps = arg(c, 1);
    const uint32_t size = rd(caps);
    std::memset(gptr(caps + 4), 0, size - 4);
    wr(caps + 4, 5);  // DIDC_ATTACHED | DIDC_POLLEDDEVICE?  attached, emulated
    wr(caps + 8, d->keyboard ? 0x13 : 0x12);  // DI8DEVTYPE_KEYBOARD / MOUSE
    wr(caps + 12, d->keyboard ? 0 : 3);       // axes
    wr(caps + 16, d->keyboard ? 128 : 4);     // buttons
    ret(c, DI_OK, 2);
}

void dv_SetProperty(Context& c) {
    Device* d = as<Device>(arg(c, 0));
    const uint32_t prop = arg(c, 1), header = arg(c, 2);
    if (prop == 1) d->buffer_size = rd(header + 16);  // DIPROP_BUFFERSIZE: DIPROPDWORD.dwData
    ret(c, DI_OK, 3);
}

void dv_GetProperty(Context& c) {
    Device* d = as<Device>(arg(c, 0));
    if (arg(c, 1) == 1) wr(arg(c, 2) + 16, d->buffer_size);
    ret(c, DI_OK, 3);
}

void dv_Acquire(Context& c) { ret(c, DI_OK, 1); }
void dv_Unacquire(Context& c) { ret(c, DI_OK, 1); }

void dv_GetDeviceState(Context& c) {
    Device* d = as<Device>(arg(c, 0));
    const uint32_t size = arg(c, 1), data = arg(c, 2);
    if (d->keyboard) {
        uint8_t keys[256];
        keyboard_state(keys);
        std::memcpy(gptr(data), keys, std::min<uint32_t>(size, 256));
    } else {
        const MouseState m = take_mouse_state();
        std::memset(gptr(data), 0, size);
        wr(data, (uint32_t)m.dx), wr(data + 4, (uint32_t)m.dy), wr(data + 8, (uint32_t)m.dz);
        for (uint32_t k = 0; k < 4 && 12 + k < size; k++) gptr(data)[12 + k] = m.buttons[k];
    }
    ret(c, DI_OK, 3);
}

void dv_GetDeviceData(Context& c) {
    // (cbObjectData, rgdod, pdwInOut, flags): DIDEVICEOBJECTDATA {ofs, data, timestamp, sequence, appdata}
    Device* d = as<Device>(arg(c, 0));
    const uint32_t each = arg(c, 1), out = arg(c, 2), inout = arg(c, 3), flags = arg(c, 4);
    update_events(d);
    const uint32_t want = rd(inout);
    uint32_t n = 0;
    for (; n < want && n < d->events.size(); n++)
        if (out) {
            const auto& e = d->events[n];
            const uint32_t p = out + n * each;
            wr(p, e.ofs), wr(p + 4, e.data), wr(p + 8, e.time), wr(p + 12, e.seq);
            if (each >= 20) wr(p + 16, 0);
        }
    if (!(flags & 1)) d->events.erase(d->events.begin(), d->events.begin() + n);  // DIGDD_PEEK
    wr(inout, n);
    ret(c, DI_OK, 5);
}

void dv_SetDataFormat(Context& c) {
    Device* d = as<Device>(arg(c, 0));
    d->data_size = rd(arg(c, 1) + 12);  // DIDATAFORMAT.dwDataSize
    ret(c, DI_OK, 2);
}

void dv_SetEventNotification(Context& c) { ret(c, DI_OK, 2); }
void dv_SetCooperativeLevel(Context& c) { ret(c, DI_OK, 3); }
void dv_Poll(Context& c) { ret(c, DI_OK, 1); }
void dv_EnumObjects(Context& c) { ret(c, DI_OK, 4); }

void dv_GetDeviceInfo(Context& c) {
    Device* d = as<Device>(arg(c, 0));
    const uint32_t info = arg(c, 1);
    const uint32_t size = rd(info);
    std::memset(gptr(info + 4), 0, size - 4);
    wr(info + 36, d->keyboard ? 0x13 : 0x12);
    put_str(info + 40, 260, d->keyboard ? "Keyboard" : "Mouse");
    put_str(info + 300, 260, d->keyboard ? "Keyboard" : "Mouse");
    ret(c, DI_OK, 2);
}

void make_vtables() {
    if (g_vt_input) return;
    g_vt_input = make_vtable("IDirectInput8A", {
        {"QueryInterface", QueryInterface}, {"AddRef", AddRef}, {"Release", Release},
        {"CreateDevice", in_CreateDevice}, {"EnumDevices", in_EnumDevices},
        {"GetDeviceStatus", in_GetDeviceStatus}, {"RunControlPanel", nullptr}, {"Initialize", nullptr},
        {"FindDevice", nullptr}, {"EnumDevicesBySemantics", nullptr}, {"ConfigureDevices", nullptr}});
    g_vt_device = make_vtable("IDirectInputDevice8A", {
        {"QueryInterface", QueryInterface}, {"AddRef", AddRef}, {"Release", Release},
        {"GetCapabilities", dv_GetCapabilities}, {"EnumObjects", dv_EnumObjects},
        {"GetProperty", dv_GetProperty}, {"SetProperty", dv_SetProperty}, {"Acquire", dv_Acquire},
        {"Unacquire", dv_Unacquire}, {"GetDeviceState", dv_GetDeviceState},
        {"GetDeviceData", dv_GetDeviceData}, {"SetDataFormat", dv_SetDataFormat},
        {"SetEventNotification", dv_SetEventNotification}, {"SetCooperativeLevel", dv_SetCooperativeLevel},
        {"GetObjectInfo", nullptr}, {"GetDeviceInfo", dv_GetDeviceInfo}, {"RunControlPanel", nullptr},
        {"Initialize", nullptr}, {"CreateEffect", nullptr}, {"EnumEffects", nullptr},
        {"GetEffectInfo", nullptr}, {"GetForceFeedbackState", nullptr}, {"SendForceFeedbackCommand", nullptr},
        {"EnumCreatedEffectObjects", nullptr}, {"Escape", nullptr}, {"Poll", dv_Poll},
        {"SendDeviceData", nullptr}, {"EnumEffectsInFile", nullptr}, {"WriteEffectToFile", nullptr},
        {"BuildActionMap", nullptr}, {"SetActionMap", nullptr}, {"GetImageInfo", nullptr}});
}

}  // namespace scimitar::win32::dinput

namespace scimitar::imports {
using namespace scimitar::win32;

W32(dinput8, DirectInput8Create) {
    // (hinst, version, riid, out, outer)
    dinput::make_vtables();
    trace("DirectInput8Create(version %x)", arg(c, 1));
    wr(arg(c, 3), com::create(dinput::g_vt_input, new dinput::Input));
    ret(c, 0, 5);
}

}  // namespace scimitar::imports
