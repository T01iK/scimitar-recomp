#pragma once
// COM objects for the guest (Direct3D, DirectInput, DirectSound): an object is
// guest memory holding a vtable pointer (and refcount), its vtable a guest
// array of host function addresses, its native state a C++ object found by the
// guest address. Methods are stdcall with `this` as argument 0.
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "win32.h"

namespace scimitar::win32::com {

struct Method {
    const char* name;  // "IDirect3DDevice9::Clear"
    GuestFn fn;        // nullptr: not implemented (stops the run with the name)
};

// Builds a guest vtable; methods without an implementation get a stub that
// stops the run naming the method.
uint32_t make_vtable(const char* iface, const std::vector<Method>& methods);

// The native side of guest objects of type T, by guest address.
struct Native {
    virtual ~Native() = default;
    uint32_t refs = 1;
    uint32_t guest = 0, slot = 0;  // the guest object; its index in the lookup table
};
uint32_t create(uint32_t vtable, Native* native, uint32_t size = 8);
Native* native(uint32_t object);
template <typename T> T* as(uint32_t object) { return dynamic_cast<T*>(native(object)); }
void destroy(uint32_t object);

// IUnknown for objects made with create(): AddRef/Release on Native::refs
// (an object whose count reaches zero is destroyed), QueryInterface returns
// the object itself for any interface.
void QueryInterface(Context& c);
void AddRef(Context& c);
void Release(Context& c);

constexpr uint32_t S_OK = 0, E_FAIL = 0x80004005u, E_NOINTERFACE = 0x80004002u,
                   E_OUTOFMEMORY = 0x8007000eu, E_INVALIDARG = 0x80070057u;

}  // namespace scimitar::win32::com
