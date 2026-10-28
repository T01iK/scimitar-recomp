// DirectSound 8 (dsound!DirectSoundCreate8) for the game's DARE sound engine:
// secondary buffers in guest memory whose play cursors advance with the wall
// clock at their format's rate, so streaming and mixing logic sees a sound
// card playing. EAX is absent (EAXDirectSoundCreate8 fails, IKsPropertySet is
// not offered), so the engine uses plain DirectSound 3D.
//
// Status: buffers, cursors, 3D buffer and listener objects; nothing is heard
// yet (the host mix of playing buffers is the next piece).
#include <chrono>
#include <mutex>

#include "com.h"
#include "win32.h"

namespace scimitar::win32::dsound {

using namespace scimitar::win32::com;

constexpr uint32_t DS_OK = 0, DSERR_INVALIDPARAM = 0x80070057u, DSERR_NODRIVER = 0x88780078u;

using clock = std::chrono::steady_clock;

struct Buffer : Native {
    bool primary = false, playing = false, looping = false;
    uint32_t flags = 0, size = 0, data = 0;
    uint32_t rate = 44100, channels = 2, bits = 16, block = 4;
    uint32_t start_pos = 0;          // play cursor when it last started
    clock::time_point started;
    int32_t volume = 0, pan = 0;
    uint32_t frequency = 0;
    uint32_t position() {
        if (!playing || !size) return start_pos;
        const double secs = std::chrono::duration<double>(clock::now() - started).count();
        const uint64_t bytes = (uint64_t)(secs * (frequency ? frequency : rate)) * block;
        const uint64_t p = start_pos + bytes;
        if (!looping && p >= size) {
            playing = false;
            start_pos = 0;
            return 0;
        }
        return (uint32_t)(p % size);
    }
};

struct Sound : Native {};
struct Object3D : Native {
    uint32_t buffer = 0;
};

uint32_t g_vt_ds = 0, g_vt_buffer = 0, g_vt_3d = 0, g_vt_listener = 0;

Buffer* buf(Context& c) {
    Buffer* b = as<Buffer>(arg(c, 0));
    if (!b) fatal("DirectSound buffer method on %08x", arg(c, 0));
    return b;
}

void read_format(Buffer* b, uint32_t wfx) {
    if (!wfx) return;
    b->channels = rd16(wfx + 2);
    b->rate = rd(wfx + 4);
    b->block = std::max<uint32_t>(1, rd16(wfx + 12));
    b->bits = rd16(wfx + 14);
}

void ds_CreateSoundBuffer(Context& c) {
    const uint32_t desc = arg(c, 1), out = arg(c, 2);
    auto* b = new Buffer;
    b->flags = rd(desc + 4);
    b->primary = b->flags & 1;  // DSBCAPS_PRIMARYBUFFER
    b->size = b->primary ? 65536 : rd(desc + 8);
    read_format(b, rd(desc + 16));
    b->data = galloc(b->size + 16);
    std::memset(gptr(b->data), b->bits == 8 ? 0x80 : 0, b->size);
    trace("CreateSoundBuffer(flags %08x, %u bytes, %u Hz, %u ch, %u bits)", b->flags, b->size, b->rate,
          b->channels, b->bits);
    wr(out, create(g_vt_buffer, b));
    ret(c, DS_OK, 4);
}

void ds_GetCaps(Context& c) {
    const uint32_t caps = arg(c, 1);
    const uint32_t size = rd(caps);
    std::memset(gptr(caps + 4), 0, size > 4 ? size - 4 : 0);
    wr(caps + 4, 0x00000f5f);  // primary/secondary mono, stereo, 8/16-bit, continuous rate
    wr(caps + 8, 100), wr(caps + 12, 200000);  // min/max secondary sample rate
    wr(caps + 16, 1);                          // primary buffers
    ret(c, DS_OK, 2);
}

void ds_DuplicateSoundBuffer(Context& c) {
    Buffer* src = as<Buffer>(arg(c, 1));
    if (!src) return ret(c, DSERR_INVALIDPARAM, 3);
    auto* b = new Buffer(*src);
    b->refs = 1, b->playing = false, b->start_pos = 0;
    wr(arg(c, 2), create(g_vt_buffer, b));
    ret(c, DS_OK, 3);
}

void ds_SetCooperativeLevel(Context& c) { ret(c, DS_OK, 3); }
void ds_Compact(Context& c) { ret(c, DS_OK, 1); }
void ds_GetSpeakerConfig(Context& c) {
    wr(arg(c, 1), 4);  // DSSPEAKER_STEREO
    ret(c, DS_OK, 2);
}
void ds_SetSpeakerConfig(Context& c) { ret(c, DS_OK, 2); }
void ds_Initialize(Context& c) { ret(c, DS_OK, 2); }

void bf_QueryInterface(Context& c) {
    const uint32_t self = arg(c, 0), iid = arg(c, 1), out = arg(c, 2);
    const uint32_t first = rd(iid);
    if (first == 0x279afa86u || first == 0x279afa84u) {  // IID_IDirectSound3DBuffer / 3DListener
        auto* o = new Object3D;
        o->buffer = self;
        wr(out, create(first == 0x279afa86u ? g_vt_3d : g_vt_listener, o));
        return ret(c, DS_OK, 3);
    }
    if (first == 0x6825a449u || first == 0x279afa85u) return QueryInterface(c);  // IDirectSoundBuffer(8)
    trace("DirectSound buffer QueryInterface(%08x): no", first);
    wr(out, 0);
    ret(c, E_NOINTERFACE, 3);
}

void bf_GetCaps(Context& c) {
    Buffer* b = buf(c);
    const uint32_t caps = arg(c, 1);
    wr(caps + 4, b->flags), wr(caps + 8, b->size), wr(caps + 12, 0), wr(caps + 16, 0);
    ret(c, DS_OK, 2);
}

void bf_GetCurrentPosition(Context& c) {
    Buffer* b = buf(c);
    const uint32_t p = b->position();
    if (arg(c, 1)) wr(arg(c, 1), p);
    if (arg(c, 2)) wr(arg(c, 2), b->size ? (p + b->block * (b->rate / 100)) % b->size : 0);
    ret(c, DS_OK, 3);
}

void bf_GetFormat(Context& c) {
    Buffer* b = buf(c);
    const uint32_t wfx = arg(c, 1), size = arg(c, 2), written = arg(c, 3);
    if (wfx && size >= 16) {
        wr16(wfx, 1), wr16(wfx + 2, (uint16_t)b->channels), wr(wfx + 4, b->rate);
        wr(wfx + 8, b->rate * b->block), wr16(wfx + 12, (uint16_t)b->block), wr16(wfx + 14, (uint16_t)b->bits);
        if (size >= 18) wr16(wfx + 16, 0);
    }
    if (written) wr(written, 18);
    ret(c, DS_OK, 4);
}

void bf_GetVolume(Context& c) { wr(arg(c, 1), (uint32_t)buf(c)->volume); ret(c, DS_OK, 2); }
void bf_GetPan(Context& c) { wr(arg(c, 1), (uint32_t)buf(c)->pan); ret(c, DS_OK, 2); }
void bf_GetFrequency(Context& c) {
    Buffer* b = buf(c);
    wr(arg(c, 1), b->frequency ? b->frequency : b->rate);
    ret(c, DS_OK, 2);
}

void bf_GetStatus(Context& c) {
    Buffer* b = buf(c);
    b->position();
    wr(arg(c, 1), (b->playing ? 1u : 0u) | (b->playing && b->looping ? 4u : 0u));
    ret(c, DS_OK, 2);
}

void bf_Lock(Context& c) {
    // (offset, bytes, p1*, n1*, p2*, n2*, flags)
    Buffer* b = buf(c);
    uint32_t off = arg(c, 1), n = arg(c, 2);
    const uint32_t flags = arg(c, 7);
    if (flags & 1) off = b->position();  // DSBLOCK_FROMWRITECURSOR
    if (flags & 2) n = b->size;          // DSBLOCK_ENTIREBUFFER
    if (!b->size) return ret(c, DSERR_INVALIDPARAM, 8);
    off %= b->size;
    n = std::min(n, b->size);
    const uint32_t first = std::min(n, b->size - off);
    wr(arg(c, 3), b->data + off), wr(arg(c, 4), first);
    if (arg(c, 5)) wr(arg(c, 5), first < n ? b->data : 0);
    if (arg(c, 6)) wr(arg(c, 6), n - first);
    ret(c, DS_OK, 8);
}

void bf_Play(Context& c) {
    Buffer* b = buf(c);
    b->start_pos = b->position();
    b->started = clock::now();
    b->playing = true;
    b->looping = arg(c, 3) & 1;  // DSBPLAY_LOOPING
    ret(c, DS_OK, 4);
}

void bf_SetCurrentPosition(Context& c) {
    Buffer* b = buf(c);
    b->start_pos = b->size ? arg(c, 1) % b->size : 0;
    b->started = clock::now();
    ret(c, DS_OK, 2);
}

void bf_SetFormat(Context& c) {
    read_format(buf(c), arg(c, 1));
    ret(c, DS_OK, 2);
}

void bf_SetVolume(Context& c) { buf(c)->volume = (int32_t)arg(c, 1); ret(c, DS_OK, 2); }
void bf_SetPan(Context& c) { buf(c)->pan = (int32_t)arg(c, 1); ret(c, DS_OK, 2); }

void bf_SetFrequency(Context& c) {
    Buffer* b = buf(c);
    b->start_pos = b->position();
    b->started = clock::now();
    b->frequency = arg(c, 1);
    ret(c, DS_OK, 2);
}

void bf_Stop(Context& c) {
    Buffer* b = buf(c);
    b->start_pos = b->position();
    b->playing = false;
    ret(c, DS_OK, 1);
}

void bf_Unlock(Context& c) { ret(c, DS_OK, 5); }
void bf_Restore(Context& c) { ret(c, DS_OK, 1); }
void bf_SetFX(Context& c) { ret(c, DSERR_INVALIDPARAM, 4); }

// 3D buffers and the listener: settings accepted (and not applied yet).
template <int N> void ok(Context& c) { ret(c, DS_OK, N); }

void make_vtables() {
    if (g_vt_ds) return;
    g_vt_ds = make_vtable("IDirectSound8", {
        {"QueryInterface", QueryInterface}, {"AddRef", AddRef}, {"Release", Release},
        {"CreateSoundBuffer", ds_CreateSoundBuffer}, {"GetCaps", ds_GetCaps},
        {"DuplicateSoundBuffer", ds_DuplicateSoundBuffer}, {"SetCooperativeLevel", ds_SetCooperativeLevel},
        {"Compact", ds_Compact}, {"GetSpeakerConfig", ds_GetSpeakerConfig},
        {"SetSpeakerConfig", ds_SetSpeakerConfig}, {"Initialize", ds_Initialize}, {"VerifyCertification", nullptr}});
    g_vt_buffer = make_vtable("IDirectSoundBuffer8", {
        {"QueryInterface", bf_QueryInterface}, {"AddRef", AddRef}, {"Release", Release},
        {"GetCaps", bf_GetCaps}, {"GetCurrentPosition", bf_GetCurrentPosition}, {"GetFormat", bf_GetFormat},
        {"GetVolume", bf_GetVolume}, {"GetPan", bf_GetPan}, {"GetFrequency", bf_GetFrequency},
        {"GetStatus", bf_GetStatus}, {"Initialize", ok<3>}, {"Lock", bf_Lock}, {"Play", bf_Play},
        {"SetCurrentPosition", bf_SetCurrentPosition}, {"SetFormat", bf_SetFormat}, {"SetVolume", bf_SetVolume},
        {"SetPan", bf_SetPan}, {"SetFrequency", bf_SetFrequency}, {"Stop", bf_Stop}, {"Unlock", bf_Unlock},
        {"Restore", bf_Restore}, {"SetFX", bf_SetFX}, {"AcquireResources", nullptr}, {"GetObjectInPath", nullptr}});
    g_vt_3d = make_vtable("IDirectSound3DBuffer", {
        {"QueryInterface", QueryInterface}, {"AddRef", AddRef}, {"Release", Release},
        {"GetAllParameters", nullptr}, {"GetConeAngles", nullptr}, {"GetConeOrientation", nullptr},
        {"GetConeOutsideVolume", nullptr}, {"GetMaxDistance", nullptr}, {"GetMinDistance", nullptr},
        {"GetMode", nullptr}, {"GetPosition", nullptr}, {"GetVelocity", nullptr},
        {"SetAllParameters", ok<3>}, {"SetConeAngles", ok<4>}, {"SetConeOrientation", ok<5>},
        {"SetConeOutsideVolume", ok<3>}, {"SetMaxDistance", ok<3>}, {"SetMinDistance", ok<3>},
        {"SetMode", ok<3>}, {"SetPosition", ok<5>}, {"SetVelocity", ok<5>}});
    g_vt_listener = make_vtable("IDirectSound3DListener", {
        {"QueryInterface", QueryInterface}, {"AddRef", AddRef}, {"Release", Release},
        {"GetAllParameters", nullptr}, {"GetDistanceFactor", nullptr}, {"GetDopplerFactor", nullptr},
        {"GetOrientation", nullptr}, {"GetPosition", nullptr}, {"GetRolloffFactor", nullptr},
        {"GetVelocity", nullptr}, {"SetAllParameters", ok<3>}, {"SetDistanceFactor", ok<3>},
        {"SetDopplerFactor", ok<3>}, {"SetOrientation", ok<8>}, {"SetPosition", ok<5>},
        {"SetRolloffFactor", ok<3>}, {"SetVelocity", ok<5>}, {"CommitDeferredSettings", ok<1>}});
}

}  // namespace scimitar::win32::dsound

namespace scimitar::imports {
using namespace scimitar::win32;

W32(dsound, DirectSoundCreate8) {
    // (guid, out, outer)
    dsound::make_vtables();
    trace("DirectSoundCreate8");
    wr(arg(c, 1), com::create(dsound::g_vt_ds, new dsound::Sound));
    ret(c, 0, 3);
}

W32(dsound, DirectSoundEnumerateA) {
    // (callback(guid, description, module, context), context): the primary device.
    const uint32_t cb = arg(c, 0), ctx = arg(c, 1);
    static const uint32_t desc = guest_strdup("Primary Sound Driver"), module = guest_strdup("");
    if (cb) call_guest(c, cb, {0, desc, module, ctx});
    ret(c, 0, 2);
}

W32(eax, EAXDirectSoundCreate8) {
    trace("EAXDirectSoundCreate8: no EAX");
    if (arg(c, 1)) wr(arg(c, 1), 0);
    ret(c, dsound::DSERR_NODRIVER, 3);
}

}  // namespace scimitar::imports
