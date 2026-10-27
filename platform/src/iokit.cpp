// IOKit imports. The game reads the keyboard through HID (io_kit::Device:
// a manager matching DeviceUsagePage/DeviceUsage, each device opened, its
// elements put in a queue, the queue drained every frame into
// onUpdateElement(usage page, usage, value)). Here there is one virtual HID
// keyboard, fed by the shell's key events (hid_keyboard_event) instead of the
// real devices, which would need the Input Monitoring permission, and one
// virtual HID mouse that never reports anything: the game takes mouse input
// from MacGetMouseState, but uses keyboard and mouse only when both devices
// exist. Game pads are not offered yet; service lookups find nothing.
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <mutex>

#include "bridge.h"
#include "scimitar/imports.h"
#include "scimitar/runtime.h"

namespace scimitar::imports {

namespace {

constexpr uint32_t kGenericDesktop = 1, kMouseUsage = 2, kKeyboardUsage = 6, kKeyboardPage = 7, kButtonPage = 9;
constexpr uint32_t kHIDDeviceTypeID = 60;  // cf.cpp type_id(Kind::HIDDevice)

// Handles: managers 0x01d00000+n, queues 0x01d30000+n, values
// 0x01d40000+slot, elements 0x01d80000+(usage page << 8)+usage. None is a
// bridge object except the devices (CFGetTypeID is asked about devices).
constexpr uint32_t kManagerBase = 0x01d00000, kQueueBase = 0x01d30000, kValueBase = 0x01d40000,
                   kElementBase = 0x01d80000;
uint32_t element(uint32_t page, uint32_t usage) { return kElementBase + (page << 8) + usage; }
constexpr uint32_t kValueSlots = 4096;

struct Value {
    uint32_t usage;
    int32_t value;
};

const bool g_trace = std::getenv("SCIMITAR_TRACE_INPUT") != nullptr;  // HID setup and key events
std::mutex g_lock;
std::map<uint32_t, uint32_t> g_manager_usage;  // manager -> matched DeviceUsage (page 1)
uint32_t g_next_manager = kManagerBase + 1, g_next_queue = kQueueBase + 1;
uint32_t g_keyboard = 0, g_mouse = 0;          // the virtual devices
std::map<uint32_t, bool> g_queue_started;      // keyboard queues
std::deque<Value> g_pending;                   // key events not yet read by every queue
Value g_values[kValueSlots];
uint32_t g_next_value = 0;

uint32_t number_value(Context& c, uint32_t dict, const char* key) {
    const bridge::Object* d = bridge::get(c, dict);
    if (!d || d->kind != bridge::Kind::Dictionary) return 0;
    for (const auto& [k, v] : d->pairs)
        if (bridge::text(c, k) == key)
            if (const bridge::Object* n = bridge::get(c, v)) return (uint32_t)n->number;
    return 0;
}

}  // namespace

// IOHIDManagerRef IOHIDManagerCreate(CFAllocatorRef, IOOptionBits)
void imp_IOHIDManagerCreate(Context& c) {
    std::lock_guard<std::mutex> l(g_lock);
    const uint32_t m = g_next_manager++;
    g_manager_usage[m] = 0;
    shim_return(c, m);
}
// void IOHIDManagerSetDeviceMatching(IOHIDManagerRef, CFDictionaryRef)
void imp_IOHIDManagerSetDeviceMatching(Context& c) {
    const uint32_t page = number_value(c, arg32(c, 1), "DeviceUsagePage");
    const uint32_t usage = number_value(c, arg32(c, 1), "DeviceUsage");
    std::lock_guard<std::mutex> l(g_lock);
    g_manager_usage[arg32(c, 0)] = page == kGenericDesktop ? usage : 0;
    if (g_trace) std::fprintf(stderr, "hid: manager %08x matches page %u usage %u\n", arg32(c, 0), page, usage);
    shim_return(c, 0);
}
// CFSetRef IOHIDManagerCopyDevices(IOHIDManagerRef): the keyboard or the mouse
// when matched, else an empty set (sets are arrays in the bridge).
void imp_IOHIDManagerCopyDevices(Context& c) {
    uint32_t usage;
    {
        std::lock_guard<std::mutex> l(g_lock);
        usage = g_manager_usage[arg32(c, 0)];
    }
    uint32_t* device = usage == kKeyboardUsage ? &g_keyboard : usage == kMouseUsage ? &g_mouse : nullptr;
    if (!device) return shim_return(c, bridge::make_array(c, {}));
    if (!*device) *device = bridge::make(c, bridge::Kind::HIDDevice, "IOHIDDevice");
    shim_return(c, bridge::make_array(c, {*device}));
}
void imp_IOHIDDeviceGetTypeID(Context& c) { shim_return(c, kHIDDeviceTypeID); }
// IOReturn IOHIDDeviceOpen(IOHIDDeviceRef, IOOptionBits), IOHIDDeviceClose
void imp_IOHIDDeviceOpen(Context& c) { shim_return(c, 0); }
void imp_IOHIDDeviceClose(Context& c) { shim_return(c, 0); }
// CFArrayRef IOHIDDeviceCopyMatchingElements(IOHIDDeviceRef, CFDictionaryRef, IOOptionBits):
// the keyboard's keys (usages 0x04-0xe7); the mouse's buttons, X, Y and wheel.
void imp_IOHIDDeviceCopyMatchingElements(Context& c) {
    std::vector<uint32_t> elements;
    if (arg32(c, 0) == g_keyboard)
        for (uint32_t u = 0x04; u <= 0xe7; u++) elements.push_back(element(kKeyboardPage, u));
    if (arg32(c, 0) == g_mouse) {
        for (uint32_t u = 1; u <= 5; u++) elements.push_back(element(kButtonPage, u));
        for (uint32_t u : {0x30u, 0x31u, 0x38u}) elements.push_back(element(kGenericDesktop, u));
    }
    shim_return(c, bridge::make_array(c, std::move(elements)));
}
void imp_IOHIDElementGetUsagePage(Context& c) { shim_return(c, (arg32(c, 0) - kElementBase) >> 8); }
void imp_IOHIDElementGetUsage(Context& c) { shim_return(c, (arg32(c, 0) - kElementBase) & 0xff); }
// IOHIDQueueRef IOHIDQueueCreate(CFAllocatorRef, IOHIDDeviceRef, CFIndex depth, IOOptionBits)
void imp_IOHIDQueueCreate(Context& c) {
    std::lock_guard<std::mutex> l(g_lock);
    const uint32_t q = g_next_queue++;
    if (arg32(c, 1) == g_keyboard) g_queue_started[q] = false;
    shim_return(c, q);
}
void imp_IOHIDQueueAddElement(Context& c) { shim_return(c, 0); }
void imp_IOHIDQueueStart(Context& c) {
    std::lock_guard<std::mutex> l(g_lock);
    if (g_queue_started.count(arg32(c, 0))) g_queue_started[arg32(c, 0)] = true;
    if (g_trace) std::fprintf(stderr, "hid: queue %08x started\n", arg32(c, 0));
    shim_return(c, 0);
}
void imp_IOHIDQueueStop(Context& c) {
    std::lock_guard<std::mutex> l(g_lock);
    if (g_queue_started.count(arg32(c, 0))) g_queue_started[arg32(c, 0)] = false;
    shim_return(c, 0);
}
// IOHIDValueRef IOHIDQueueCopyNextValueWithTimeout(IOHIDQueueRef, CFTimeInterval): the
// next key event, or null (never waits).
void imp_IOHIDQueueCopyNextValueWithTimeout(Context& c) {
    std::lock_guard<std::mutex> l(g_lock);
    static uint32_t polls = 0;
    if (g_trace && (++polls & (polls - 1)) == 0) std::fprintf(stderr, "hid: %u polls (queue %08x)\n", polls, arg32(c, 0));
    auto q = g_queue_started.find(arg32(c, 0));
    if (q == g_queue_started.end() || !q->second || g_pending.empty()) return shim_return(c, 0);
    const uint32_t slot = g_next_value++ % kValueSlots;
    g_values[slot] = g_pending.front();
    g_pending.pop_front();
    if (g_trace) std::fprintf(stderr, "hid: key %#x %s read\n", g_values[slot].usage, g_values[slot].value ? "down" : "up");
    shim_return(c, kValueBase + slot);
}
void imp_IOHIDValueGetElement(Context& c) {
    std::lock_guard<std::mutex> l(g_lock);
    shim_return(c, element(kKeyboardPage, g_values[(arg32(c, 0) - kValueBase) % kValueSlots].usage));
}
// CFIndex IOHIDValueGetIntegerValue(IOHIDValueRef)
void imp_IOHIDValueGetIntegerValue(Context& c) {
    std::lock_guard<std::mutex> l(g_lock);
    shim_return(c, (uint32_t)g_values[(arg32(c, 0) - kValueBase) % kValueSlots].value);
}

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

// A key of the virtual HID keyboard went down or up (HID usage, page 7).
// Events wait until the game's keyboard queue has been started.
void hid_keyboard_event(uint32_t usage, bool down) {
    using namespace imports;
    if (usage < 0x04 || usage > 0xe7) return;
    std::lock_guard<std::mutex> l(g_lock);
    if (g_pending.size() < 256) g_pending.push_back({usage, down ? 1 : 0});
}

namespace {
using namespace imports;
#define S(N) {"_" #N, imp_##N},
const ImportShim kIOKit[] = {
    S(IOHIDManagerCreate) S(IOHIDManagerSetDeviceMatching) S(IOHIDManagerCopyDevices) S(IOHIDDeviceGetTypeID)
    S(IOHIDDeviceOpen) S(IOHIDDeviceClose) S(IOHIDDeviceCopyMatchingElements) S(IOHIDElementGetUsagePage)
    S(IOHIDElementGetUsage) S(IOHIDQueueCreate) S(IOHIDQueueAddElement) S(IOHIDQueueStart) S(IOHIDQueueStop)
    S(IOHIDQueueCopyNextValueWithTimeout) S(IOHIDValueGetElement) S(IOHIDValueGetIntegerValue)
    S(IOServiceMatching) S(IOServiceGetMatchingServices) S(IOServiceGetMatchingService) S(IOIteratorNext)
    S(IOObjectRelease) S(IORegistryEntryCreateCFProperty) S(IORegistryEntryGetParentEntry)
};
#undef S
SCIMITAR_REGISTER_SHIMS(kIOKit);
}  // namespace
}  // namespace scimitar
