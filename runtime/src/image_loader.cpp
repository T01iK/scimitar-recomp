#include "scimitar/image_loader.h"

#include <algorithm>
#include <cstring>

#include "scimitar/runtime.h"

namespace scimitar {

LoadedImage load_image(GuestMemory& mem, const std::string& path) {
    LoadedImage out;
    out.image = std::make_unique<recomp::Image>(path);
    const recomp::Image& img = *out.image;

    for (const recomp::Segment& s : img.segments()) {
        if (s.name == "__PAGEZERO" || s.name == "__LINKEDIT" || s.vmsize == 0) continue;
        mem.commit(s.vmaddr, s.vmsize);
        const uint32_t n = std::min(s.filesize, s.vmsize);
        if (s.fileoff + n > img.data().size()) fatal("segment %s beyond end of file", s.name.c_str());
        std::memcpy(mem.ptr(s.vmaddr), img.data().data() + s.fileoff, n);
    }

    // Bind pointer slots: weak symbols the image defines point at the
    // definition; anything else gets zeroed placeholder storage.
    uint32_t next = kImportDataBase;
    for (const auto& [slot, imp] : img.pointer_slots()) {
        uint32_t target = imp.internal;
        if (!target) {
            auto it = out.import_data.find(imp.name);
            if (it == out.import_data.end()) {
                if (next == kImportDataBase) mem.commit(kImportDataBase, 0x100000);
                it = out.import_data.emplace(imp.name, next).first;
                next += kImportDataSlot;
                if (next >= kImportDataBase + 0x100000) fatal("too many imported data symbols");
            }
            target = it->second;
        }
        mem.write<uint32_t>(slot, target);
    }
    return out;
}

}  // namespace scimitar
