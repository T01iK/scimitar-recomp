// Objective-C messages from the game (objc_msgSend), answered natively.
//
// The game uses the Objective-C 1 runtime layout: its selector references
// (__OBJC,__message_refs) point at selector name strings and its class
// references (__OBJC,__cls_refs) at class name strings. A message is
// dispatched on (receiver, selector name): the receiver is either such a class
// name or an object this bridge created (a small guest block that identifies
// it). Every implemented method is listed below; anything else stops with the
// class and selector names, which is how the bridge grows.
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "scimitar/guest_heap.h"
#include "scimitar/imports.h"
#include "scimitar/runtime.h"

namespace scimitar::imports {

std::vector<std::string> g_arguments = {"scimitar_sf"};

namespace {

struct Object {
    std::string cls;
    std::string str;              // NSString: UTF-8 contents
    std::vector<uint32_t> items;  // NSArray: element objects
    uint32_t cstr = 0;            // NSString: guest copy handed out by UTF8String
};

std::mutex g_lock;
std::map<uint32_t, Object> g_objects;  // guest address -> bridge object
uint32_t g_process_info = 0;

std::string cstring(Context& c, uint32_t a, size_t max = 256) {
    std::string s;
    for (size_t k = 0; a && k < max; k++) {
        const char ch = (char)c.mem->read<uint8_t>(a + (uint32_t)k);
        if (!ch) break;
        s += ch;
    }
    return s;
}

uint32_t new_object(Context& c, const std::string& cls, Object o = {}) {
    const uint32_t a = heap::alloc(*c.mem, 16);
    std::memset(c.mem->ptr(a), 0, 16);
    o.cls = cls;
    std::lock_guard<std::mutex> l(g_lock);
    g_objects[a] = std::move(o);
    return a;
}

Object* object(uint32_t a) {
    std::lock_guard<std::mutex> l(g_lock);
    auto it = g_objects.find(a);
    return it == g_objects.end() ? nullptr : &it->second;
}

uint32_t new_string(Context& c, const std::string& s) {
    Object o;
    o.str = s;
    return new_object(c, "NSString", std::move(o));
}

// A NUL-terminated guest copy of an NSString, kept as long as the string.
uint32_t utf8(Context& c, Object& o) {
    if (!o.cstr) {
        o.cstr = heap::alloc(*c.mem, (uint32_t)o.str.size() + 1);
        std::memcpy(c.mem->ptr(o.cstr), o.str.c_str(), o.str.size() + 1);
    }
    return o.cstr;
}

void release(Context& c, uint32_t obj) {
    uint32_t cstr = 0;
    {
        std::lock_guard<std::mutex> l(g_lock);
        auto it = g_objects.find(obj);
        if (it == g_objects.end()) return;
        cstr = it->second.cstr;
        g_objects.erase(it);
    }
    heap::release(*c.mem, cstr);
    heap::release(*c.mem, obj);
}

// The class a receiver stands for: a bridge object's class, or the class
// whose name a class reference points to ("+" is prefixed for class methods).
std::string receiver_class(Context& c, uint32_t r, bool* is_class) {
    {
        std::lock_guard<std::mutex> l(g_lock);
        auto it = g_objects.find(r);
        if (it != g_objects.end()) {
            *is_class = false;
            return it->second.cls;
        }
    }
    *is_class = true;
    return cstring(c, r, 64);
}

}  // namespace

// id objc_msgSend(id receiver, SEL selector, ...)
void imp_objc_msgSend(Context& c) {
    const uint32_t self = arg32(c, 0), sel = arg32(c, 1);
    if (!self) return shim_return(c, 0);  // messages to nil return nil
    bool is_class = false;
    const std::string cls = receiver_class(c, self, &is_class);
    const std::string name = cstring(c, sel);
    const std::string key = (is_class ? "+[" : "-[") + cls + " " + name + "]";

    // NSAutoreleasePool: host code manages memory; the pool is only an object.
    if (key == "+[NSAutoreleasePool alloc]" || key == "+[NSAutoreleasePool new]")
        return shim_return(c, new_object(c, "NSAutoreleasePool"));
    if (key == "-[NSAutoreleasePool init]") return shim_return(c, self);
    if (key == "-[NSAutoreleasePool release]" || key == "-[NSAutoreleasePool drain]") {
        release(c, self);
        return shim_return(c, 0);
    }

    // Memory management of bridge objects: they live until released (strings
    // and arrays handed to the game are kept, as an autorelease pool would
    // until it drains; the game never relies on them disappearing).
    if (!is_class && (name == "retain" || name == "autorelease")) return shim_return(c, self);
    if (!is_class && name == "release" && cls != "NSProcessInfo") {
        release(c, self);
        return shim_return(c, 0);
    }

    // NSProcessInfo: the command line the port passes (set_process_arguments).
    if (key == "+[NSProcessInfo processInfo]") {
        if (!g_process_info) g_process_info = new_object(c, "NSProcessInfo");
        return shim_return(c, g_process_info);
    }
    if (key == "-[NSProcessInfo arguments]") {
        Object a;
        for (const std::string& arg : g_arguments) a.items.push_back(new_string(c, arg));
        return shim_return(c, new_object(c, "NSArray", std::move(a)));
    }

    // NSArray
    if (key == "-[NSArray count]") return shim_return(c, (uint32_t)object(self)->items.size());
    if (key == "-[NSArray objectAtIndex:]") {
        Object* o = object(self);
        const uint32_t k = arg32(c, 2);
        if (k >= o->items.size()) fatal("-[NSArray objectAtIndex:%u] out of range (count %zu)", k, o->items.size());
        return shim_return(c, o->items[k]);
    }

    // NSString
    if (key == "-[NSString UTF8String]") return shim_return(c, utf8(c, *object(self)));
    if (key == "-[NSString length]") return shim_return(c, (uint32_t)object(self)->str.size());
    // - (const char*)cStringUsingEncoding:(NSStringEncoding): UTF-8 and ASCII.
    if (key == "-[NSString cStringUsingEncoding:]") return shim_return(c, utf8(c, *object(self)));
    // - (BOOL)getCString:(char*)buffer maxLength:(NSUInteger)max encoding:(NSStringEncoding)
    if (key == "-[NSString getCString:maxLength:encoding:]") {
        const Object* o = object(self);
        const uint32_t buf = arg32(c, 2), max = arg32(c, 3);
        if (o->str.size() + 1 > max) return shim_return(c, 0);
        std::memcpy(c.mem->ptr(buf), o->str.c_str(), o->str.size() + 1);
        return shim_return(c, 1);
    }

    fatal("Objective-C message not implemented: %s (from %08x)", key.c_str(),
          c.mem->read<uint32_t>(c.esp));
}

}  // namespace scimitar::imports

namespace scimitar {

void set_process_arguments(const std::vector<std::string>& args) { imports::g_arguments = args; }

namespace {
const ImportShim kObjc[] = {
    {"_objc_msgSend", imports::imp_objc_msgSend},
};
SCIMITAR_REGISTER_SHIMS(kObjc);
}  // namespace
}  // namespace scimitar
