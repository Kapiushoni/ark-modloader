# research/

Throw-away mods used while reverse-engineering the game (0.x, old C API, single-file layout):
what each one logged is summarised in ../NOTES.md. They are not built or shipped.

## crash_native / crash_script (1.2.0)

Crash tests for the loader's crash handler (current API, mod folders). Copy into `ArkMods/` by hand.

- `crash_native`: window buttons, or `crash = here | libc` in its config.ini, crash in the mod's own
  code / in libc called from it. Expect `blamed mod: crash_native` and the mod off on the next start.
  Build: `clang++ --target=aarch64-linux-android24 -shared -fPIC -O1 -fno-omit-frame-pointer
  -fvisibility=hidden -static-libstdc++ -I loader/include crash_native.cpp -o lib/arm64/libcrash_native.so`
- `crash_script`: `strlen(0)` through `#pragma native` (button or `crash = yes`). The crash is in
  libc called from the loader, so it is blamed on the running script.
