// scimitar-analyze: call closure of one or more functions in the game binary.
//
//   scimitar-analyze BINARY ROOT_SYMBOL... [--stop SYMBOL_OR_PREFIX]... [--list]
//
// Follows direct calls and tail calls (including stubs bound to the image's own
// weak definitions) and reports what the translator would face: function and
// instruction counts, imports used, indirect calls/jumps, unsupported instructions.

#include <cxxabi.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "flow.h"
#include "macho.h"

using namespace recomp;

static std::string demangle(const std::string& name) {
    const char* n = name.c_str();
    if (n[0] == '_') n++;  // Mach-O adds a leading underscore
    int status = 0;
    char* d = abi::__cxa_demangle(n, nullptr, nullptr, &status);
    std::string out = status == 0 && d ? d : n;
    std::free(d);
    return out;
}

int main(int argc, char** argv) {
    if (argc < 3) {
        std::fprintf(stderr, "usage: %s BINARY ROOT... [--stop NAME_OR_PREFIX]... [--list]\n",
                     argv[0]);
        return 2;
    }
    Image image(argv[1]);
    std::vector<std::string> roots, stops;
    bool list = false;
    for (int k = 2; k < argc; k++) {
        std::string a = argv[k];
        if (a == "--stop" && k + 1 < argc) stops.push_back(argv[++k]);
        else if (a == "--list") list = true;
        else roots.push_back(a);
    }
    auto stopped = [&](const Function& f) {
        const std::string d = demangle(f.name);
        for (const auto& s : stops)
            if (f.name == s || d.rfind(s, 0) == 0) return true;
        return false;
    };

    std::set<uint32_t> seen, stopped_hit;
    std::vector<uint32_t> work;
    for (const auto& r : roots) {
        const Function* f = image.function_named(r);
        if (!f) {
            std::fprintf(stderr, "no function named %s\n", r.c_str());
            return 1;
        }
        work.push_back(f->addr);
    }

    size_t total_insns = 0;
    std::map<std::string, int> imports, unsupported;
    std::map<uint32_t, int> indirect_calls, indirect_jumps;
    std::map<uint32_t, size_t> sizes;
    int errors = 0;
    while (!work.empty()) {
        const uint32_t a = work.back();
        work.pop_back();
        if (!seen.insert(a).second) continue;
        const Function* f = image.function_at(a);
        const uint8_t* code = image.at(f->addr, f->end - f->addr);
        DecodedFunction fn = decode_function(code, f->addr, f->end, &image);
        total_insns += fn.insns.size();
        sizes[a] = fn.insns.size();
        for (const auto& e : fn.errors) {
            if (e.rfind("unsupported instruction", 0) == 0) {
                const std::string mn = e.substr(e.find(": ") + 2);
                unsupported[mn.substr(0, mn.find(' '))]++;
            } else {
                if (errors++ < 10)
                    std::printf("  %s: %s\n", demangle(f->name).c_str(), e.c_str());
            }
        }
        for (const auto& [ia, i] : fn.insns) {
            auto follow = [&](uint32_t t) {
                const Function* g = image.function_at(t);
                if (!g) return;
                if (stopped(*g)) stopped_hit.insert(t);
                else work.push_back(t);
            };
            switch (i.xfer) {
            case Xfer::Call:
            case Xfer::TailCall:
                follow(i.target);
                break;
            case Xfer::CallImport:
            case Xfer::TailImport: {
                const Import& imp = image.stubs().at(i.target);
                if (imp.internal) follow(imp.internal);
                else imports[imp.name]++;
                break;
            }
            case Xfer::CallIndirect:
                indirect_calls[a]++;
                break;
            case Xfer::JumpIndirect:
                indirect_jumps[a]++;
                break;
            default:
                break;
            }
        }
    }

    std::printf("closure: %zu functions, %zu instructions, %zu stop points reached\n",
                seen.size(), total_insns, stopped_hit.size());
    std::printf("indirect calls: %zu sites in %zu functions; indirect jumps: %zu functions\n",
                [&] { size_t n = 0; for (auto& [k, v] : indirect_calls) n += v; return n; }(),
                indirect_calls.size(), indirect_jumps.size());
    std::printf("imports (%zu):", imports.size());
    for (const auto& [n, c] : imports) std::printf(" %s", n.c_str());
    std::printf("\nunsupported mnemonics:");
    std::vector<std::pair<int, std::string>> un;
    for (const auto& [n, c] : unsupported) un.push_back({c, n});
    std::sort(un.rbegin(), un.rend());
    for (const auto& [c, n] : un) std::printf(" %s(%d)", n.c_str(), c);
    std::printf("\n");
    if (!indirect_jumps.empty()) {
        std::printf("functions with indirect jumps:\n");
        for (const auto& [a, c] : indirect_jumps)
            std::printf("  %08x %s\n", a, demangle(image.function_at(a)->name).c_str());
    }
    if (!stopped_hit.empty()) {
        std::printf("stop points reached:\n");
        for (uint32_t a : stopped_hit)
            std::printf("  %08x %s\n", a, demangle(image.function_at(a)->name).c_str());
    }
    if (list) {
        std::printf("functions:\n");
        for (uint32_t a : seen)
            std::printf("  %08x %5zu %s%s\n", a, sizes[a],
                        demangle(image.function_at(a)->name).c_str(),
                        indirect_calls.count(a) ? "  [indirect calls]" : "");
    }
    return 0;
}
