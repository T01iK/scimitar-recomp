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
    bool joystick = false;  // the game pad, as Windows lists an Xbox 360 controller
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

// The game pad as DirectInput lists it: "Controller (XBOX 360 For Windows)",
// vendor 0x045e, product 0x028e (the game then reads it through XInput).
constexpr uint32_t kPadVidPid = 0x028e045e;

bool is_pad_guid(uint32_t g) {
    // Its instance GUID, or its product GUID {028E045E-0000-0000-0000-504944564944} ("PIDVID").
    return (rd(g) == 0x5ca1ab1e && rd(g + 4) == 0) ||
           (rd(g) == kPadVidPid && rd(g + 4) == 0 && rd(g + 8) == 0x49500000u && rd(g + 12) == 0x44495644u);
}

// The DirectInput the game made: IDirectInput8A or IDirectInput8W, whose
// DIDEVICEINSTANCE holds its names as char or WCHAR (580 or 1100 bytes).
bool g_wide = false;
uint32_t instance_size() { return g_wide ? 1100 : 580; }

void put_pad_instance(uint32_t di) {
    const uint32_t size = instance_size(), chars = g_wide ? 520 : 260;
    std::memset(gptr(di), 0, size);
    wr(di, size);
    wr(di + 4, 0x5ca1ab1e);                                       // guidInstance
    wr(di + 20, kPadVidPid), wr(di + 28, 0x49500000u), wr(di + 32, 0x44495644u);  // guidProduct
    wr(di + 36, 0x10215);  // DI8DEVTYPE_GAMEPAD, standard, HID
    for (uint32_t name : {di + 40, di + 40 + chars}) {  // tszInstanceName, tszProductName
        if (g_wide) put_wstr(name, 260, u"Controller (XBOX 360 For Windows)");
        else put_str(name, 260, "Controller (XBOX 360 For Windows)");
    }
    wr16(di + 40 + 2 * chars + 16, 1), wr16(di + 40 + 2 * chars + 18, 5);  // HID usage page 1, usage 5 (game pad)
}

void in_CreateDevice(Context& c) {
    const uint32_t guid = arg(c, 1), out = arg(c, 2);
    auto* d = new Device;
    if (guid_is(guid, 0x6f1d2b61u)) d->keyboard = true;
    else if (is_pad_guid(guid)) d->joystick = true;
    else if (!guid_is(guid, 0x6f1d2b60u)) {
        delete d;
        trace("DirectInput CreateDevice: not the keyboard, mouse or pad");
        return ret(c, DIERR_DEVICENOTREG, 4);
    }
    trace("DirectInput CreateDevice(%s)", d->keyboard ? "keyboard" : d->joystick ? "pad" : "mouse");
    wr(out, create(g_vt_device, d));
    ret(c, DI_OK, 4);
}

void in_EnumDevices(Context& c) {
    // (type, callback, ref, flags): game controllers (4) or all (0) list the pad.
    const uint32_t type = arg(c, 1), cb = arg(c, 2), ref = arg(c, 3);
    trace("DirectInput EnumDevices(type %u, flags %x)", type, arg(c, 4));
    PadState p;
    if ((type == 0 || type == 4) && cb && pad_state(&p)) {
        const uint32_t di = galloc(instance_size());
        put_pad_instance(di);
        call_guest(c, cb, {di, ref});
        gfree(di);
    }
    ret(c, DI_OK, 5);
}

void in_GetDeviceStatus(Context& c) { ret(c, DI_OK, 2); }

void dv_GetCapabilities(Context& c) {
    Device* d = as<Device>(arg(c, 0));
    const uint32_t caps = arg(c, 1);
    const uint32_t size = rd(caps);
    std::memset(gptr(caps + 4), 0, size - 4);
    wr(caps + 4, 5);  // DIDC_ATTACHED | DIDC_POLLEDDEVICE?  attached, emulated
    wr(caps + 8, d->joystick ? 0x10215 : d->keyboard ? 0x13 : 0x12);  // gamepad / keyboard / mouse
    wr(caps + 12, d->joystick ? 5 : d->keyboard ? 0 : 3);              // axes
    wr(caps + 16, d->joystick ? 10 : d->keyboard ? 128 : 4);           // buttons
    if (d->joystick) wr(caps + 20, 1);                                  // POVs
    ret(c, DI_OK, 2);
}

// No force feedback: the game asks for rumble effects whether or not the
// capabilities offer them, and goes on without them.
void dv_CreateEffect(Context& c) {
    if (arg(c, 3)) wr(arg(c, 3), 0);
    ret(c, 0x80004001u, 5);  // DIERR_UNSUPPORTED
}
void dv_EnumEffects(Context& c) { ret(c, DI_OK, 4); }

void dv_SetProperty(Context& c) {
    Device* d = as<Device>(arg(c, 0));
    const uint32_t prop = arg(c, 1), header = arg(c, 2);
    if (prop == 1) d->buffer_size = rd(header + 16);  // DIPROP_BUFFERSIZE: DIPROPDWORD.dwData
    ret(c, DI_OK, 3);
}

void dv_GetProperty(Context& c) {
    Device* d = as<Device>(arg(c, 0));
    const uint32_t prop = arg(c, 1), header = arg(c, 2);
    trace("DirectInput GetProperty(%s, %u)", d->joystick ? "pad" : d->keyboard ? "keyboard" : "mouse", prop);
    if (prop == 1) wr(header + 16, d->buffer_size);              // DIPROP_BUFFERSIZE
    if (prop == 24) wr(header + 16, d->joystick ? kPadVidPid : 0);  // DIPROP_VIDPID
    if (prop == 4) wr(header + 16, 0), wr(header + 20, 65535);   // DIPROP_RANGE
    if (prop == 25 && d->joystick) {                             // DIPROP_PRODUCTNAME (wide)
        put_wstr(header + 16, 260, u"Controller (XBOX 360 For Windows)");
    }
    ret(c, DI_OK, 3);
}

void dv_Acquire(Context& c) { ret(c, DI_OK, 1); }
void dv_Unacquire(Context& c) { ret(c, DI_OK, 1); }

void dv_GetDeviceState(Context& c) {
    Device* d = as<Device>(arg(c, 0));
    const uint32_t size = arg(c, 1), data = arg(c, 2);
    if (d->joystick) {
        // DIJOYSTATE(2): X/Y left stick, Z triggers, Rx/Ry right stick
        // (0..65535, down positive), the d-pad as POV 0, buttons A B X Y LB
        // RB Back Start LS RS.
        PadState p;
        pad_state(&p);
        std::memset(gptr(data), 0, size);
        auto ax = [](int16_t v, bool flip) { return (uint32_t)((flip ? -(int32_t)v : (int32_t)v) + 32768); };
        wr(data, ax(p.lx, false)), wr(data + 4, ax(p.ly, true));
        wr(data + 8, (uint32_t)(32768 + 128 * ((int32_t)p.lt - (int32_t)p.rt)));
        wr(data + 12, ax(p.rx, false)), wr(data + 16, ax(p.ry, true));
        wr(data + 20, 32768);
        const uint16_t b = p.buttons;
        const bool up = b & 1, down = b & 2, left = b & 4, right = b & 8;
        int pov = -1;
        if (up) pov = right ? 4500 : left ? 31500 : 0;
        else if (down) pov = right ? 13500 : left ? 22500 : 18000;
        else if (right) pov = 9000;
        else if (left) pov = 27000;
        wr(data + 32, pov < 0 ? 0xffffffffu : (uint32_t)pov);
        wr(data + 36, 0xffffffffu), wr(data + 40, 0xffffffffu), wr(data + 44, 0xffffffffu);
        const uint16_t bits[10] = {0x1000, 0x2000, 0x4000, 0x8000, 0x100, 0x200, 0x20, 0x10, 0x40, 0x80};
        for (int k = 0; k < 10 && 48 + k < (int)size; k++) gptr(data + 48 + k)[0] = (b & bits[k]) ? 0x80 : 0;
    } else if (d->keyboard) {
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
void dv_EnumObjects(Context& c) {
    trace("DirectInput EnumObjects(flags %x)", arg(c, 3));
    ret(c, DI_OK, 4);
}

void dv_GetDeviceInfo(Context& c) {
    Device* d = as<Device>(arg(c, 0));
    const uint32_t info = arg(c, 1);
    const uint32_t size = rd(info);
    trace("DirectInput GetDeviceInfo(%s, size %u)", d->joystick ? "pad" : d->keyboard ? "keyboard" : "mouse", size);
    std::memset(gptr(info + 4), 0, size - 4);
    if (d->joystick) {
        const uint32_t n = std::min<uint32_t>(size, instance_size());
        const uint32_t tmp = galloc(instance_size());
        put_pad_instance(tmp);
        std::memcpy(gptr(info + 4), gptr(tmp + 4), n - 4);
        gfree(tmp);
        return ret(c, DI_OK, 2);
    }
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
        {"Initialize", nullptr}, {"CreateEffect", dv_CreateEffect}, {"EnumEffects", dv_EnumEffects},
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
    dinput::g_wide = rd(arg(c, 2)) == 0xbf798031u;  // IID_IDirectInput8W (A: ...30)
    trace("DirectInput8Create(version %x, %s)", arg(c, 1), dinput::g_wide ? "wide" : "ANSI");
    wr(arg(c, 3), com::create(dinput::g_vt_input, new dinput::Input));
    ret(c, 0, 5);
}

}  // namespace scimitar::imports
