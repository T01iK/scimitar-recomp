// Reads the real DataMAC.forge with the engine's own BigFile readers, twice:
// once with the recompiled functions and once with the original x86 code in
// Unicorn. Both runs must produce identical guest objects and identical
// read/lseek traces, and the results must make sense as a forge archive.
//
//   forge_test GAME.app [--dump]
//
// Needs the game installed locally; nothing from it is stored in the repo.

#include <fcntl.h>
#include <sys/stat.h>
#include <unicorn/unicorn.h>
#include <unistd.h>

#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "scimitar/image_loader.h"
#include "scimitar/imports.h"
#include "scimitar/runtime.h"

using namespace scimitar;

namespace {

// Guest layout for the test's own objects.
constexpr uint32_t kScratch = 0x60000000, kScratchSize = 0x200000;
constexpr uint32_t kBigFile = kScratch;             // scimitar::BigFile (zeroed)
constexpr uint32_t kHeader = kBigFile + 0x8;        // BigFile::HeaderFile member
constexpr uint32_t kFile = kBigFile + 0x22c;        // scimitar::File member
constexpr uint32_t kFat = kScratch + 0x1000;        // scimitar::BigFileFat
constexpr uint32_t kDescs = kScratch + 0x2000;      // BigFileFatDescription[]
constexpr uint32_t kEntries = kScratch + 0x10000;   // FatFile[] (16 bytes each)
constexpr uint32_t kMaxDescs = 64, kMaxEntries = 4096;
constexpr uint32_t kStackLo = 0x50000000, kStackTop = 0x50100000;
constexpr uint32_t kSentinel = 0xdead0000;
constexpr int kGuestFd = 100;  // same descriptor number in both runs

const char* kSymbols[] = {
    "__ZN8scimitar7BigFile10HeaderFile4ReadEPS0_RNS_4FileE",
    "__ZN8scimitar10BigFileFat10ReadHeaderEPNS_7BigFileEm",
    "__ZN8scimitar4File4SeekExNS0_8SeekTypeE",
    "__ZN8scimitar21BigFileFatDescription4ReadEPNS_7BigFileERNS_4FileEmm",
    "__ZN8scimitar7FatFile4ReadEPNS_7BigFileERNS_4FileEm",
};
enum { kHeaderRead, kFatReadHeader, kFileSeek, kDescRead, kFatFileRead };

class Engine {
public:
    explicit Engine(const std::string& binary) {
        image_ = load_image(mem_, binary);
        mem_.commit(kScratch, kScratchSize);
        mem_.commit(kStackLo, kStackTop - kStackLo);
        for (int i = 0; i < 5; i++) {
            fn_[i] = image_.image->symbol(kSymbols[i]);
            if (!fn_[i]) fatal("symbol %s not found", kSymbols[i]);
        }
    }
    virtual ~Engine() = default;
    virtual const char* name() const = 0;

    // Calls game function `which` (cdecl) and returns eax.
    uint32_t call(int which, std::vector<uint32_t> args) {
        uint32_t esp = kStackTop - 0x1000;
        mem_.write<uint32_t>(esp, kSentinel);
        for (size_t i = 0; i < args.size(); i++) mem_.write<uint32_t>(esp + 4 + 4 * i, args[i]);
        return run(fn_[which], esp);
    }

    GuestMemory& mem() { return mem_; }
    const recomp::Image& image() const { return *image_.image; }

protected:
    virtual uint32_t run(uint32_t fn, uint32_t esp) = 0;

    static constexpr uint32_t kEbx = 0x11111111, kEsi = 0x22222222, kEdi = 0x33333333,
                              kEbp = 0x44444444;
    GuestMemory mem_;
    LoadedImage image_;
    uint32_t fn_[5] = {};
};

class Recompiled : public Engine {
public:
    using Engine::Engine;
    const char* name() const override { return "recompiled"; }

protected:
    uint32_t run(uint32_t fn, uint32_t esp) override {
        const FuncEntry* f = find_function(fn);
        if (!f) fatal("%08x was not recompiled", fn);
        Context c;
        c.mem = &mem_;
        c.esp = esp;
        c.ebx = kEbx, c.esi = kEsi, c.edi = kEdi, c.ebp = kEbp;
        f->fn(c);
        if (c.esp != esp + 4 || c.ebx != kEbx || c.esi != kEsi || c.edi != kEdi || c.ebp != kEbp)
            fatal("%s: stack or callee-saved registers not restored", f->name);
        return c.eax;
    }
};

class Emulated : public Engine {
public:
    explicit Emulated(const std::string& binary) : Engine(binary) {
        check(uc_open(UC_ARCH_X86, UC_MODE_32, &uc_), "open");
        // Share guest memory with Unicorn: map every committed range in place.
        std::vector<std::pair<uint64_t, uint64_t>> r;
        for (auto [a, n] : mem_.committed()) r.emplace_back(a, a + n);
        std::sort(r.begin(), r.end());
        std::vector<std::pair<uint64_t, uint64_t>> merged;
        for (auto x : r) {
            if (!merged.empty() && x.first <= merged.back().second)
                merged.back().second = std::max(merged.back().second, x.second);
            else merged.push_back(x);
        }
        for (auto [a, e] : merged)
            check(uc_mem_map_ptr(uc_, a, e - a, UC_PROT_ALL, mem_.ptr((uint32_t)a)), "map");
        // Import stubs run the same shims as the recompiled code.
        for (const auto& sec : image().sections())
            if (sec.type() == 8) {
                uc_hook h;
                check(uc_hook_add(uc_, &h, UC_HOOK_CODE, (void*)&on_stub, this, sec.addr,
                                  sec.addr + sec.size - 1),
                      "hook");
            }
    }
    ~Emulated() override { uc_close(uc_); }
    const char* name() const override { return "emulated"; }

protected:
    uint32_t run(uint32_t fn, uint32_t esp) override {
        set(UC_X86_REG_ESP, esp);
        set(UC_X86_REG_EBX, kEbx), set(UC_X86_REG_ESI, kEsi), set(UC_X86_REG_EDI, kEdi);
        set(UC_X86_REG_EBP, kEbp), set(UC_X86_REG_EFLAGS, 0x202);
        check(uc_emu_start(uc_, fn, kSentinel, 0, 0), "run");
        if (get(UC_X86_REG_EIP) != kSentinel) fatal("emulation stopped at %08x", get(UC_X86_REG_EIP));
        return get(UC_X86_REG_EAX);
    }

private:
    static void check(uc_err e, const char* what) {
        if (e != UC_ERR_OK) fatal("unicorn %s: %s", what, uc_strerror(e));
    }
    uint32_t get(int r) {
        uint32_t v = 0;
        uc_reg_read(uc_, r, &v);
        return v;
    }
    void set(int r, uint32_t v) { uc_reg_write(uc_, r, &v); }

    static void on_stub(uc_engine*, uint64_t addr, uint32_t, void* user) {
        auto* self = static_cast<Emulated*>(user);
        const auto& stubs = self->image().stubs();
        auto it = stubs.find((uint32_t)addr);
        if (it == stubs.end()) return;  // not a stub boundary
        if (it->second.internal) {      // weak symbol bound to the image itself
            self->set(UC_X86_REG_EIP, it->second.internal);
            return;
        }
        const ImportShim* shim = find_import_shim(it->second.name);
        if (!shim) fatal("no shim for import %s", it->second.name.c_str());
        Context c;
        c.mem = &self->mem_;
        c.eax = self->get(UC_X86_REG_EAX), c.ecx = self->get(UC_X86_REG_ECX);
        c.edx = self->get(UC_X86_REG_EDX), c.esp = self->get(UC_X86_REG_ESP);
        const uint32_t ret = self->mem_.read<uint32_t>(c.esp);
        shim->fn(c);
        self->set(UC_X86_REG_EAX, c.eax), self->set(UC_X86_REG_ECX, c.ecx);
        self->set(UC_X86_REG_EDX, c.edx), self->set(UC_X86_REG_ESP, c.esp);
        self->set(UC_X86_REG_EIP, ret);
    }

    uc_engine* uc_ = nullptr;
};

struct Outcome {
    std::vector<uint32_t> rets;
    std::vector<uint8_t> scratch;
    std::vector<std::string> trace;
    uint32_t descs = 0, entries = 0;
};

uint64_t rd64(GuestMemory& m, uint32_t a) { return m.read<uint64_t>(a); }

// The engine's own sequence (BigFile::ReadAllFats / BigFileFat::ReadAllFats),
// driven from the test with the real reader functions.
Outcome run_scenario(Engine& e, const std::string& forge, bool dump) {
    const int fd = open(forge.c_str(), O_RDONLY);
    if (fd < 0 || dup2(fd, kGuestFd) < 0) fatal("cannot open %s", forge.c_str());
    close(fd);
    import_trace().clear();
    set_import_trace(true);

    GuestMemory& m = e.mem();
    Outcome o;
    m.write<uint32_t>(kFile, kGuestFd);

    o.rets.push_back(e.call(kHeaderRead, {kHeader, kBigFile, kFile}));
    const uint32_t version = m.read<uint32_t>(kBigFile + 0x14);
    m.write<uint32_t>(kFat + 0x28, kFile);
    m.write<uint64_t>(kFat + 0x2c, rd64(m, kBigFile + 0x18));
    o.rets.push_back(e.call(kFatReadHeader, {kFat, kBigFile, version}));

    const uint32_t count = std::min(m.read<uint32_t>(kFat + 0x1c), kMaxDescs);
    const uint32_t per_desc = m.read<uint32_t>(kFat + 0x18);
    const uint64_t first = rd64(m, kFat + 0x20);
    o.rets.push_back(e.call(kFileSeek, {kFile, (uint32_t)first, (uint32_t)(first >> 32), 2}));
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t d = kDescs + i * 0x30;
        o.rets.push_back(e.call(kDescRead, {d, kBigFile, kFile, version, per_desc}));
        const uint64_t next = rd64(m, d + 0x20);
        if (next != ~0ull)
            o.rets.push_back(e.call(kFileSeek, {kFile, (uint32_t)next, (uint32_t)(next >> 32), 2}));
    }
    o.descs = count;

    // Entries of the first table: count at +0x0, table offset at +0x8.
    const uint32_t n = std::min(m.read<uint32_t>(kDescs), kMaxEntries);
    const uint64_t table = rd64(m, kDescs + 0x8);
    o.rets.push_back(e.call(kFileSeek, {kFile, (uint32_t)table, (uint32_t)(table >> 32), 2}));
    for (uint32_t i = 0; i < n; i++)
        o.rets.push_back(e.call(kFatFileRead, {kEntries + i * 0x10, kBigFile, kFile, version}));
    o.entries = n;

    set_import_trace(false);
    o.trace = import_trace();
    close(kGuestFd);
    o.scratch.assign(m.ptr(kScratch), m.ptr(kScratch) + kScratchSize);

    if (dump) {
        std::printf("[%s] header: magic '%.8s' version %u u64@+0x10 0x%" PRIx64 " +0x18 %u\n",
                    e.name(), (const char*)m.ptr(kHeader), version, rd64(m, kBigFile + 0x18),
                    m.read<uint32_t>(kBigFile + 0x20));
        std::printf("[%s] fat header:", e.name());
        for (int k = 0; k < 8; k++) std::printf(" %u", m.read<uint32_t>(kFat + 4 * k));
        std::printf(" next 0x%" PRIx64 "\n", rd64(m, kFat + 0x20));
        for (uint32_t i = 0; i < std::min(count, 3u); i++) {
            const uint32_t d = kDescs + i * 0x30;
            std::printf("[%s] desc %u: %u %u 0x%" PRIx64 " 0x%" PRIx64 " 0x%" PRIx64
                        " next 0x%" PRIx64 " %u %u\n",
                        e.name(), i, m.read<uint32_t>(d), m.read<uint32_t>(d + 4), rd64(m, d + 8),
                        rd64(m, d + 0x10), rd64(m, d + 0x18), rd64(m, d + 0x20),
                        m.read<uint32_t>(d + 0x28), m.read<uint32_t>(d + 0x2c));
        }
        for (uint32_t i = 0; i < std::min(n, 3u); i++) {
            const uint32_t f = kEntries + i * 0x10;
            std::printf("[%s] entry %u: offset 0x%" PRIx64 " +8 0x%08x +0xc %u\n", e.name(), i,
                        rd64(m, f), m.read<uint32_t>(f + 8), m.read<uint32_t>(f + 12));
        }
    }
    return o;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s GAME.app [--dump]\n", argv[0]);
        return 2;
    }
    const std::string app = argv[1];
    const bool dump = argc > 2 && std::string(argv[2]) == "--dump";
    const std::string binary = app + "/Contents/MacOS/scimitar_sf";
    const std::string forge = app + "/Contents/Resources/DataMAC.forge";

    Recompiled rec(binary);
    const Outcome a = run_scenario(rec, forge, dump);
    Emulated emu(binary);
    const Outcome b = run_scenario(emu, forge, dump);

    int failures = 0;
    auto expect = [&](bool ok, const char* what) {
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", what);
        failures += !ok;
    };
    expect(a.rets == b.rets, "return values identical (recompiled vs emulated)");
    expect(a.trace == b.trace, "read/lseek traces identical");
    expect(a.scratch == b.scratch, "all guest objects byte-identical");
    std::printf("     %zu calls, %zu read/lseek calls, %u descriptions, %u entries\n",
                a.rets.size(), a.trace.size(), a.descs, a.entries);

    // Independent checks against the raw archive: what the engine's readers
    // produced must describe real files inside it.
    auto at = [&](uint32_t guest, size_t) { return a.scratch.data() + (guest - kScratch); };
    uint32_t version;
    std::memcpy(&version, at(kBigFile + 0x14, 4), 4);
    expect(std::memcmp(at(kHeader, 9), "scimitar", 9) == 0 && version == 25,
           "header: magic 'scimitar', version 25");
    expect(a.descs >= 1 && a.entries >= 1, "at least one file table with entries");
    FILE* f = std::fopen(forge.c_str(), "rb");
    struct stat st;
    stat(forge.c_str(), &st);
    bool inside = true, filedata = true, unique = true;
    std::vector<uint32_t> ids;
    for (uint32_t i = 0; i < a.entries; i++) {
        uint64_t off;
        uint32_t id, size;
        std::memcpy(&off, at(kEntries + i * 0x10, 8), 8);
        std::memcpy(&id, at(kEntries + i * 0x10 + 8, 4), 4);
        std::memcpy(&size, at(kEntries + i * 0x10 + 12, 4), 4);
        inside &= off + size <= (uint64_t)st.st_size;
        char tag[8] = {};
        fseeko(f, (off_t)off, SEEK_SET);
        filedata &= std::fread(tag, 1, 8, f) == 8 && std::memcmp(tag, "FILEDATA", 8) == 0;
        for (uint32_t prev : ids) unique &= prev != id;
        ids.push_back(id);
    }
    std::fclose(f);
    expect(inside, "every entry lies inside the archive");
    expect(filedata, "every entry's data starts with a FILEDATA record");
    expect(unique, "entry ids are unique");
    for (size_t i = 0; i < std::min(a.trace.size(), b.trace.size()); i++)
        if (a.trace[i] != b.trace[i]) {
            std::printf("     first trace difference at %zu: '%s' vs '%s'\n", i,
                        a.trace[i].c_str(), b.trace[i].c_str());
            break;
        }
    return failures ? 1 : 0;
}
