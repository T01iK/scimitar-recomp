// The AC2 port's entry point: what dyld and crt1's start would do for the
// original executable, natively. Loads the game's segments into guest memory,
// runs its static initializers in order, then calls its main(argc, argv, envp,
// apple) on a guest stack, and exits with its result.
//
//   ac2 [GAME.app] [game options...]
//
// GAME.app defaults to ../steam_depot/33362_5/Assassin's Creed 2.app (or
// $AC2_APP); on iOS to "Assassin's Creed 2.app" in the app's Documents folder,
// where the shell (shell_ios.mm) runs this on a thread of its own. Imports the platform layer does not implement yet stop the run
// with their name, caller and a guest backtrace.
//
// Game options (-godmode, -world Firenze, ...; docs/AC2_DEV_OPTIONS.md) are
// parsed with the engine's own InitializeCommandLineOptions, which the retail
// Mac build has but never calls.

#include <TargetConditionals.h>
#include <crt_externs.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>

#include "scimitar/guest_heap.h"
#include "scimitar/image_loader.h"
#include "scimitar/imports.h"
#include "scimitar/runtime.h"

using namespace scimitar;

namespace {

constexpr uint32_t kMainStackSize = 16u << 20;

uint32_t guest_string(GuestMemory& m, const std::string& s) {
    const uint32_t a = heap::alloc(m, (uint32_t)s.size() + 1);
    std::memcpy(m.ptr(a), s.c_str(), s.size() + 1);
    return a;
}

uint32_t guest_vector(GuestMemory& m, const std::vector<std::string>& v) {
    const uint32_t a = heap::alloc(m, 4 * ((uint32_t)v.size() + 1));
    for (size_t k = 0; k < v.size(); k++) m.write<uint32_t>(a + 4 * (uint32_t)k, guest_string(m, v[k]));
    m.write<uint32_t>(a + 4 * (uint32_t)v.size(), 0);
    return a;
}

}  // namespace

#if TARGET_OS_IPHONE
int ac2_main(int argc, char** argv) {
    const std::string default_app = std::string(std::getenv("HOME")) + "/Documents/Assassin's Creed 2.app";
#else
int main(int argc, char** argv) {
    const std::string default_app = "../steam_depot/33362_5/Assassin's Creed 2.app";
#endif
    std::string app = std::getenv("AC2_APP") ? std::getenv("AC2_APP") : default_app;
    int first_option = 1;
    if (argc > 1 && std::string(argv[1]).find(".app") != std::string::npos) app = argv[1], first_option = 2;
    const std::string binary = app + "/Contents/MacOS/scimitar_sf";
    if (access(binary.c_str(), R_OK) != 0) {
        std::fprintf(stderr, "ac2: cannot read %s (pass the game's .app or set AC2_APP)\n", binary.c_str());
        return 2;
    }

    GuestMemory mem;
    LoadedImage image = load_image(mem, binary);
    bind_imports(mem, image);

    // The process as the game sees it.
    std::vector<std::string> args = {binary};
    for (int k = first_option; k < argc; k++) args.push_back(argv[k]);
    set_process_arguments(args);
    std::vector<std::string> env;
    for (char** e = *_NSGetEnviron(); *e; e++) env.push_back(*e);
    const uint32_t g_argv = guest_vector(mem, args), g_envp = guest_vector(mem, env);
    const uint32_t g_apple = guest_vector(mem, {"executable_path=" + binary});

    // The main thread.
    const uint32_t stack = heap::alloc(mem, kMainStackSize, 16);
    Context c;
    c.mem = &mem;
    c.esp = ((stack + kMainStackSize) & ~15u) - 12;
    set_thread_context(&c);

    // Static initializers (__DATA,__mod_init_func), in order, as dyld runs them.
    const recomp::Image& img = *image.image;
    size_t inits = 0;
    for (const recomp::Section& s : img.sections())
        if (s.type() == 9)  // S_MOD_INIT_FUNC_POINTERS
            for (uint32_t a = s.addr; a < s.addr + s.size; a += 4) {
                call_guest(c, mem.read<uint32_t>(a), {(uint32_t)args.size(), g_argv, g_envp, g_apple});
                inits++;
            }
    std::fprintf(stderr, "ac2: %zu static initializers ran\n", inits);

    // The engine's option parser takes the options as one string.
    constexpr uint32_t kInitializeCommandLineOptions = 0x000f32a0;  // void (char*)
    if (args.size() > 1) {
        std::string line;
        for (size_t k = 1; k < args.size(); k++) line += (k > 1 ? " " : "") + args[k];
        call_guest(c, kInitializeCommandLineOptions, {guest_string(mem, line)});
        std::fprintf(stderr, "ac2: game options: %s\n", line.c_str());
    }

    const uint32_t main_fn = img.symbol("_main");
    if (!main_fn) fatal("no _main in %s", binary.c_str());
    const uint32_t r = call_guest(c, main_fn, {(uint32_t)args.size(), g_argv, g_envp, g_apple});
    std::fprintf(stderr, "ac2: main returned %d\n", (int)r);
    return (int)r;
}
