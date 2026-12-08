// Crash test (not bundled): makes the game crash on purpose, to check the loader's crash handler.
// MODS -> Crash Test (native) -> OPEN >. Build: see research/README.md.
#include <arkmod.h>

#include <cstdint>
#include <cstring>

namespace {
const ArkModAPI* api;
int* volatile gNull = nullptr;           // volatile: the compiler must really dereference it
volatile uintptr_t gZero = 0;

// A crash in this library's own code: blamed on this mod by address.
__attribute__((noinline)) void CrashHere(void*) { *gNull = 42; }

// A crash inside libc called from here: the return address in the stack is still ours.
__attribute__((noinline)) void CrashInLibc(void*) {
    volatile size_t n = strlen(reinterpret_cast<const char*>(gZero));
    (void)n;
}
// config.ini "crash = here | libc" crashes on the next check (for automated tests over adb).
void Tick(void*) {
    static int frame = 0;
    if (++frame % 30) return;
    const char* c = api->config_string("crash", "");
    if (!strcmp(c, "here")) CrashHere(nullptr);
    if (!strcmp(c, "libc")) CrashInLibc(nullptr);
}
}  // namespace

extern "C" __attribute__((visibility("default"))) const char* ArkMod_Name() { return "Crash Test (native)"; }

extern "C" __attribute__((visibility("default"))) int ArkMod_Init(const ArkModAPI* a) {
    api = a;
    if (a->version < 3) return 1;
    int w = a->ui_window("Crash Test (native)");
    a->ui_label(w, "Both buttons crash the game on purpose.");
    a->ui_button(w, "CRASH IN THIS MOD", CrashHere, nullptr);
    a->ui_button(w, "CRASH IN LIBC", CrashInLibc, nullptr);
    a->on_tick(Tick, nullptr);
    return 0;
}
