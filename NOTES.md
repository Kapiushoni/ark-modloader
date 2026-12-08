# ARK Mobile mod loader — notes

## Target
- `com.studiowildcard.wardrumstudios.ark` 2.0.29 (versionCode 152), UE **4.17** (PhysX paths `++UE4+Release-4.17`).
- `libUE4.so` arm64, 115 MB, **272k exported dynamic symbols** incl. game module (`AShooter*`, `APrimal*`).
- Runs on MuMu 12 (Android 12) through Intel `libhoudini` (ARM→x86 translation).

## Key symbols (file offsets)
| symbol | offset |
|---|---|
| `UObject::ProcessEvent` `_ZN7UObject12ProcessEventEP9UFunctionPv` | 0x3648550 |
| `AActor::ProcessEvent` | 0x4667b60 |
| `FName::GetNames()` → `TNameEntryArray&` | 0x34f38e8 |
| `GUObjectArray` | 0x74f21d8 |
| `GWorld` / `GEngine` | 0x762b238 / 0x7628518 |
| `StaticFindObject(UClass*,UObject*,const wchar_t*,bool)` | 0x365c628 |
| `StaticLoadObject(...)` | 0x365e864 |

## Layouts (verified at runtime)
- `TCHAR` = `wchar_t` (4 bytes).
- UObjectBase: vtbl 0x0, flags 0x8, InternalIndex 0xC, Class 0x10, FName 0x18 (8 bytes), Outer 0x20.
- FUObjectArray.ObjObjects at +0x10 → {Objects*, Max, Num}; FUObjectItem = 0x18.
- TNameEntryArray: 128 chunk ptrs × 16384, then NumElements, NumChunks (0x408 total).
- FNameEntry: Index (bit0 = wide) @0, HashNext @8, name @0x10.

## Injection
- Root on MuMu: patched `libgnustl_shared.so` (DT_NEEDED `libarkmodloader.so`, via LIEF) copied
  into `/data/app/.../lib/arm64/` with `system:system 755 apk_data_file`. No APK re-sign needed.
- `tools/deploy.sh [secs]` deploys + restarts + prints log; `tools/deploy.sh --restore` reverts.
- Original lib backup: `backup/libgnustl_shared.so.orig`.

## Results (2026-11-23)
- Loader loads, finds libUE4, names + objects resolve correctly (`Package /Script/CoreUObject` …).
- **Own arm64 inline hook on ProcessEvent works under houdini** (thousands of calls, function names logged).
- Dobby master fails to build with NDK r27 (asm + OSMemory errors) — not used.
- Google Play Games sign-in on launch pushes the game to background and Android kills it; not a loader crash.
  Fixed by signing in to Google in MuMu.

## v0.1.0 (2026-11-23) — mod system
- Reflection offsets (runtime-verified): UField::Next 0x28; UStruct Super 0x30 / Children 0x38 /
  PropertiesSize 0x40; UProperty ArrayDim 0x30 / ElementSize 0x34 / Flags 0x38 / Offset 0x50.
- Public C API `loader/include/arkmod.h` (v1): hooks by function path (pre/post, can block),
  per-frame ticks, game-thread tasks, find/iterate objects, property offsets, call UFunctions,
  FText helpers, console command, raw inline hooks.
- Mods: `*.so` in `/sdcard/Android/data/<pkg>/files/ArkMods/`, copied to app-private
  `files/arkmods_cache/` before dlopen. Log also written to `ArkMods/loader.log`.
- Example `mods/hello_menu`: renames main-menu "PLAY ARK" → "PLAY ARK (MODDED)" — verified on screen.

## v0.2.0 (2026-11-23) — hot-load + in-game verification
- Loader rescans ArkMods every 3 s and loads new `.so` files (by file name; to update a mod, use a new name or restart).
- Verified in single-player M_TheIsland: local PC `PlayerControllerBlueprint_C`, pawn `PlayerPawnTest_Female_C`,
  position via RootComponent.RelativeLocation tracks movement; `exec_command("stat fps")` works (overlay shows ~15 FPS on MuMu).
- Offsets: PlayerController.Player 1584, Controller.Pawn 1496.

## Cheat menu mod (2026-11-23)
- `IsAllowedToCheat` = 0 → ShooterCheatManager Fly/God etc. do nothing (console `fly`/`cheat fly` too).
- Works instead: `CharacterMovementComponent.SetMovementMode(5)` (fly), status component
  `CurrentStatusValues`/`MaxStatusValues` (float[12]: 0 health, 1 stamina, 2 torpor, 3 oxygen, 4 food, 5 water),
  `MaxWalkSpeed`.
- ARK HUD never fires `HUD.ReceiveDrawHUD`; menu draws after inline-hooked `AShooterHUD::DrawHUD`
  using `HUD.DrawRect/DrawText` via ProcessEvent (Canvas valid there).
- `PlayerController.GetInputTouchState` never sees touches (mobile UI eats them) → input via inline hooks on
  `FSlateApplication::OnTouchStarted/Moved/Ended`; touches on the menu are consumed.
- Hot-reloading a mod that inline-hooks the same function again fails (prologue already patched) → restart.
- CMake leaves stale `.so` in `loader/build/mods` — delete removed mods there or deploy.sh re-pushes them.
- Flight v3 (current, user's choice): FLY toggle in menu + on-screen UP/DOWN buttons
  (tap = keep moving until tapped again, press >0.35 s = move while held; hover zeroes small Z drift).
  The v2 Minecraft-style controls below were tried and reverted at the user's request.
- Flight v2 (Minecraft-style, reverted), hooks: `APrimalCharacter::OnStartJump` (double jump toggles fly; in flight
  jump = rise toggle), `OnRunToggle`/`OnStartRunning` (in flight = fast toggle),
  `AShooterCharacter::OnPressCrouchProneToggle`/`Crouch(bool)` (in flight = descend toggle).
  NOT hookable: `OnPressCrouch`/`OnPressProne` are 4-byte stubs (inline hook writes 16 bytes!).
- Raw bits seen in disasm: APrimalCharacter running flag = `*(u32*)(this+0xb90) & 4`; jump pressed = `*(u16*)(this+0x6e4) & 4`.

## Known limitations / next
- `inline_hook` only handles prologues without PC-relative instructions (no relocation yet).
- `make_text` leaks one FText ref per call (negligible).
- No mod unload/reload.

## v0.4.0 (2026-11-23) — settings, live reload, in-game mod list, git
- API v2 (appended, v1 mods still work): config_string/int/float (ArkMods/<id>.ini, missing keys
  auto-appended, re-read on change), ui_toggle, on_draw + draw_rect/draw_text, on_touch; optional
  `ArkMod_Shutdown`.
- MODS panel moved into the loader (`ui.cpp`: AShooterHUD::DrawHUD + Slate touch hooks); lists mods
  with ON/OFF (persisted in ArkMods/mods.ini) and each mod's toggles.
- Live reload (`mods.cpp`): scan every 3 s; new → load, changed → Shutdown + unload + load fresh copy,
  removed → unload. Unload drops everything the mod registered (owner = module base via dladdr of the
  callback / return address). No dlclose (code may still be on a stack); mods that used inline_hook
  can't be unloaded live → "restart the game to apply".
- Bug found in testing: re-adding a deleted mod reused cache name `<id>.1.so` while the old copy was
  still mapped → overwrote live code → SIGSEGV. Fixed: process-wide copy counter + cache wiped at start.
- cheat_menu and hello_menu ported to v2 (no own inline hooks → fully hot-reloadable).
- Verified on MuMu (main menu): load, config edit live, reload, delete/unload, re-add ×2, no crash.
  In-game panel verified on M_TheIsland: mod list, toggles, FLY + UP/DOWN, disable (unload) and re-enable Cheat Menu.
- Git: repo initialised; `main` = 0.2.0 baseline, work on branch `v0.4`. Game binaries / re dumps ignored.
- Attempted relocating hook engine (v0.3.0) was abandoned (see conversation); hook.cpp is the 0.2.0 one.

## v0.5.0 (2026-11-23) — Lua mods + scrollable MODS panel
- Lua 5.4.7 vendored in `loader/lua` (MIT, sha256 verified), one lua_State per `ArkMods/*.lua`.
- `lua_runtime.cpp`: `ark` API (log/config/toggle/on_tick/on_draw/on_touch/hook/draw_*/find/objects/
  player/controller/world/time), reflection-backed UObject / UStruct userdata (__index/__newindex by
  property name, bound UFunction calls with named or positional params), validity check via
  GUObjectArray[idx]==ptr (never dereferences a stale pointer), errors via pcall + traceback (rate-limited).
- UProperty subclass data at +0x78 verified (Struct / PropertyClass / Inner / Enum; Bool ByteOffset 0x79,
  ByteMask 0x7A).
- Safety: unload deferred while a script is on the stack (`luart::AnyBusy`); dead Script shells kept so
  late callbacks bail out; Lua hooks ignored off the game thread; dispatch runs one task batch per call.
- MODS panel scrolls (drag; tap vs drag threshold; scrollbar); fully-visible rows only.
- Verified in-game: Lua overlay (struct read), UFunction call with FString return, toggle tap writes
  JumpZVelocity (525 -> 1575), shutdown() restores it, live reload, syntax + runtime errors logged
  without crash, 10-row scroll test.

## v0.6.0 (2026-11-24) — remembered toggles + Windows installer
- Toggles tapped in the MODS panel are saved as `toggle.<label> = 0/1` in the mod's ini (other lines
  kept) and restored when the toggle is registered — works for C and Lua mods without changes.
  Verified: SPEED BOOST / SUPER JUMP / SHOW POSITION survived a game restart.
- Installer (`installer/`, packaged by `tools/make_dist.sh` into `dist/ArkModLoader-<ver>[.zip]`):
  install.bat / uninstall.bat -> install.ps1. Finds MuMu + adb, starts the emulator, checks root and
  versionCode 152, optional game install from .xapk (-Xapk or Downloads), backs up libgnustl_shared.so
  to %LOCALAPPDATA%\ArkModLoader\backup\<ver>, patches it on the PC with Python+LIEF (private venv in
  %LOCALAPPDATA%\ArkModLoader\python; game files are never shipped), installs loader + mods, launches
  the game and waits for the loader's log line. Uninstall restores the exact backup, or (no backup)
  strips the DT_NEEDED with `patch_needed.py --remove`.
- Verified: clean install, update install, uninstall (sha256 identical to original), no-backup
  uninstall (game starts fine). NOT tested: -Xapk game install (would delete the user's save).
- Test finding fixed: the `py` launcher existed without a registered Python — installer now picks the
  first interpreter that actually runs.
- No-root / phone installer (APK repack) deliberately not done.

## v0.7.0 (2026-11-24) — Magisk module for phones (Zygisk)
- `magisk/` + `tools/make_magisk.sh` -> `dist/ArkModLoader-<ver>-magisk.zip` (Magisk / KernelSU+ZygiskNext,
  arm64). Game files are NOT modified: Zygisk module (`magisk/zygisk/module.cpp`, target `arkml_zygisk`)
  matches nice_name == game package in preAppSpecialize, reads `loader/libarkmodloader.so` + `mods/*` +
  `VERSION` from the module dir; in postAppSpecialize stages the mods in `<app>/files/arkml_bundle` and
  loads the loader (module fd via android_dlopen_ext -> memfd -> copy in code_cache). Other apps:
  DLCLOSE_MODULE_LIBRARY. `zygisk.hpp` vendored from zygisk-module-sample with API version 5 -> 4.
- Injected loader sits in the default linker namespace, libUE4 in the app's classloader namespace ->
  `dlopen("libUE4.so", NOLOAD)` fails. New `elfsym.cpp`: dl_iterate_phdr + GNU/SysV hash lookup of
  dynamic symbols (IFUNC resolved with bionic's arm64 args); `engine::Sym` falls back to it.
  Wait for libUE4 extended to 30 min (loader now starts at process start).
- Loader copies `files/arkml_bundle/*` into ArkMods once per bundle VERSION (marker `ArkMods/.bundled_version`).
- Verified on MuMu: forced ELF path (`-DARKML_FORCE_ELFSYM`) with the real libUE4 — symbols, ProcessEvent
  hook, engine ready, MODS panel, all mods load; bundle seeding + no re-seed after deleting a mod;
  normal dlopen path still works. ELF lookup == dlsym for libc/libm/liblog on x86_64 and arm64.
- NOT tested: the Zygisk module itself on a real Magisk phone (MuMu has its own root, no Zygisk).

## v0.8.0 (2026-11-24) — MODS panel on UMG + MODS entry in the main menu
- `umg.cpp`: runtime UMG toolkit. Widgets via `StaticConstructObject_Internal` (optional template = live
  widget to copy its look; `Detach` then clears Slot/Slots/delegates so the copy doesn't share the
  template's place or its OnClicked bindings), BlueprintCallable setters via ProcessEvent with
  reflection-built params, overlay via `UWidget::TakeWidget` + `UShooterGameViewportClient::
  AddViewportWidgetContent` (re-added after each map load; root object created with RootSet 1<<30,
  verified against GEngine's FUObjectItem flags).
- Main menu: `MainMenuUI_C` tree = ... VerticalBox `ButtonPanel` -> CanvasPanel `ExitPanel` -> Button
  `ExitButton` -> ScaleBox -> TextBlock "EXIT". MODS entry = copies of those four (slots copied with
  `CopySlot`), ButtonPanel's anchor span grown by 4/3 (it is anchor-stretched 0.03..0.33), and each frame
  the copies mirror the originals' RenderTransform/RenderOpacity/Visibility (menu animations).
  Live widgets vs. the class's template tree: template has the class (MainMenuUI_C) in its outer chain.
- Clicks: inline hook on `UButton::SlateHandleClicked` (FReply returned via x8, passed through);
  button -> action map; actions applied on the next tick, never inside Slate's click.
- Findings: UMG `ScrollBox` created at runtime lays out content with no width (rows invisible) in this
  build; ARK's `ScrollBoxAutoSize` (copied from the main menu's patch-notes `ScrollBoxAutoSize_0`)
  works, content needs a SizeBox MinDesiredWidth. `EButtonTouchMethod` in 4.17 = {DownAndUp, PreciseTap}
  (PreciseTap = 1). `SlateChildSize` lives in /Script/UMG. Copies of hidden style holders inherit
  Collapsed -> set Visibility explicitly.
- In-game MODS button moved to top centre (the right edge has ARK's notices); hidden while the panel
  is open. Mods' on_draw/on_touch unchanged (HUD canvas / Slate hooks).
- Verified on MuMu: entry under EXIT in menu style, slides away with the menu, panel opens in menu and
  in game, mod ON/OFF (Hello Menu unload/load), toggles (FLY -> flying), saved to ini, swipe scroll
  with 20+ rows, tap vs swipe, X closes, no crash.
- NOT tested: returning from a game to the main menu (a new MainMenuUI instance gets its own entry by design).

## v0.9.0 (2026-11-24) — mod windows + SETTINGS (API v3)
- API v3 (appended to ArkModAPI): ui_window/label/button/check/number/set_text/show/visible,
  config_range. Lua: `ark.window(title)` -> w:label/button/check/number/show/hide/toggle/visible/
  set_title; controls :set_text, .on, .value; `ark.config(key, def, min, max, step)`.
- ui.cpp: model (gWindows/gControls, ids, under gMu; any thread) vs. widgets (built in UiTick on the
  game thread). Shared `BuildFrame` for the MODS panel and windows; lists always built first and
  attached last (ScrollBoxAutoSize + SizeBox). One frame open at a time. Callbacks are called from
  ApplyControl outside the lock; removed windows are taken off screen on the next tick
  (RemoveFromParent). Windows are listed under their mod ("OPEN >").
- SETTINGS: rows for mods whose ini has non-`toggle.` keys; the window is rebuilt from the ini on
  each open (file order kept: Config.order), numbers via -/+ (declared range or step guessed from the
  value), true/false|on/off|yes/no as checks, other text read-only. Writes via ConfigWrite.
- Verified on MuMu: Lua window with label/button/check/number (callbacks, set_text, hide from Lua),
  removing the mod while its window is open (window and row disappear, no crash), Cheat Menu SETTINGS
  (C config_range: multiplier step 0.5) writes fly_speed/speed_multiplier to the ini, Hello Menu text
  setting read-only.
- SDK dump (`sdk.cpp`; panel row "DUMP SDK", Lua `ark.dump_sdk([filter])`): classes/structs/enums
  sorted by path, fields with type/offset/size, functions with params and flags. Layouts verified in
  disasm: UEnum Names TArray<{FName,int64}> at 0x40 (GetNameByIndex), UFunction::FunctionFlags at 0x88
  (ProcessEvent tests bit 0x400), MapProperty ValueProp at 0x80, EnumProperty/ClassProperty second
  pointer at 0x80. Main menu: 3016 classes (1026 *_C), 1356 structs, 670 enums, 3.6 MB; cross-checked
  TextBlock.Text 0x1b0, CurrentStatusValues[12] @0x960, EButtonTouchMethod {DownAndUp, PreciseTap}.
- API v3 objects: `events.cpp` registers an FUObjectArray create listener (vtable {~D1,~D0,
  NotifyUObjectCreated}; CDOs/archetypes skipped; matching ones queued, delivered next tick if the
  slot still holds the same object). C on_new_object/load_object/spawn_actor; Lua ark.on_new_object,
  ark.load (StaticLoadObject with UObject class), ark.spawn (GameplayStatics BeginDeferred... +
  FinishSpawningActor, collision AdjustIfPossibleButAlwaysSpawn), ark.delay/every/cancel (per-script
  tick), TArray element get/set + whole-array assignment for plain element types (FMemory::Realloc).
- Verified in game: timers (every x3 + cancel), HiddenActors 0 -> 2 -> 0 with element check, Dodo
  spawned next to the player and reported by on_new_object. Timers are frame-driven (first delay fired
  after 7 s because the game stalls while starting).
- Config writing: Lua `ark.save_config(key, value)`, C `config_set` (both via ConfigWrite).
- New Lua mods (items 8-10 of the plan), written from the SDK dump: `mods/spawner` (PrimalDinoCharacter
  .SpawnDino with base level, fallback ark.spawn; PrimalItem.AddNewItem resources into
  MyInventoryComponent), `mods/teleport` (3 points in teleport.ini, K2_TeleportTo, "up 1000"),
  `mods/rates` (ShooterGameMode *Multiplier fields x user factor, originals restored on shutdown).
  STATUS: they load without errors on MuMu, but have NOT been tried in game yet. Dino paths other
  than Carno/Ptero/Direbear/Galli/... are guessed from the PC layout (the mod reports "not in this
  version" if ark.load fails). Rates: unverified whether every field is read live by the game.
  TODO: make_dist.sh / make_magisk.sh still bundle only lua_example.lua; add these mods + docs.

## v0.9.0 continued (2026-11-24) — bundled mods verified, Russian UI
- Spawner verified in game: all 12 dino + 13 resource paths load; SpawnDino's level parameters are
  ignored on mobile (always level 1) -> PrimalCharacterStatusComponent.SetBaseLevel(lvl, false) after
  spawning (Raptor level 30: HP 320/320 shown by the game; Trike 375 -> 900 HP). AddNewItem gave
  100 Metal Ingot / Cementing Paste into the inventory.
- Teleport verified: K2_TeleportTo moves the player (+3000 X confirmed), points saved in teleport.ini.
- Rates verified on XP: AddExperience(100, generic) gave +200 at x1 and +400 at x2 -> the game reads
  ShooterGameMode.XPMultiplier live. Other fields not individually measured.
- Finding: tapping the respawn screen's button through the MODS button area once ended the game with
  System.exit(0) (clean exit, not a crash; cause not identified). The in-game MODS button is now hidden
  while the player has no pawn (death/respawn screens); respawn after that worked normally.
- i18n.cpp: UI language from ArkMods/loader.ini `language = auto|en|ru` (auto = persist.sys.locale),
  Russian strings for the panel/SETTINGS/SDK rows; Lua `ark.lang()`. Cyrillic renders in the game font
  but is wider than Slate measures -> state column is a fixed-width SizeBox, text left-aligned.
  Spawner/Teleport/Rates are bilingual. `ark.save_config` / C `config_set` write ini values.
- make_dist.sh / make_magisk.sh bundle lua_example, spawner, teleport, rates.
- CI: `.github/workflows/build.yml` (ubuntu, nttld/setup-ndk r27c): build, make_dist + make_magisk,
  artifacts; tag v* = release (tag must equal kVersion). Packaging no longer needs PowerShell:
  `tools/zipdir.py` (forward slashes, 755 for scripts, CRLF check); scripts pick the first python that
  runs (skips the Windows Store stub). NOT run on GitHub yet (nothing pushed).
- Templates: mods/template/my_mod.lua (verified: MaxWalkSpeed 492.8 -> 1200 via the MY FEATURE row,
  restored on unload) and my_mod.cpp (builds with the one-line clang++ from QUICKSTART, loads, init 0).
  mods/QUICKSTART.md = "first mod in 5 minutes".

## Performance on MuMu (2026-11-26)
- Hardware tested: i5-13420H, Intel UHD only. MuMu instance: 1280x720, 6 vCPU / 6 GB, Vulkan renderer.
- FPS cap: ShooterGame/Config/DefaultEngine.ini (pakchunk0) has `SmoothedFrameRateRange` upper bound
  30 (bSmoothFrameRate=true from BaseEngine). Override in the user's
  `files/ShooterGame/Saved/Config/Android/Engine.ini` with `[/Script/Engine.Engine]`
  UpperBound 61 — the game keeps it (re-saved after a run). Engine is UE 4.17, TCHAR = 4 bytes.
- Measured with SurfaceFlinger `--latency` on the game's BLAST layer (main menu flythrough, very noisy:
  only alternating A/B samples are meaningful). On battery ~17-20 FPS, on AC ~22-25 (peaks 40-50).
- Bottleneck: not the GPU (host 3D ~20%), not one saturated thread: game thread ~75%, render thread
  ~55-60% — both wait, most likely on the emulator's GL bridge. DX vs Vulkan renderer: ~17 vs ~19.
- Already on in the game: a.ParallelAnimUpdate/Evaluation, tick.AllowAsyncComponentTicks,
  r.OneFrameThreadLag, gc.AllowParallelGC; r.AllowOcclusionQueries=0. RHI.SyncIntervalOgl=1.
- A/B, no effect: RHI.SyncIntervalOgl 0, OpenGL.UseMapBuffer 0 (first +2.5 did not reproduce over 14
  pairs), async tick dispatch/end-of-frame + forced parallel anim (slightly worse), OpenGL
  .UseStagingBuffer 0 (worse), loader + all mods vs none (no difference), MuMuVMMHeadless High priority.
  MuMu already pins its VM process to the P-cores (affinity 0xFF).
- mods/perf (libperf.so): reads/writes any int/float/bool cvar by name via
  FConsoleManager::FindConsoleVariable + vtable slots matched against the exported
  FConsoleVariable*<T>::GetFloat/Set symbols; perf.ini `cvar = value` live, "-" restores. All "-"
  by default. Not tested in a loaded map (dinos) — the remaining idea is throttling distant dinos'
  tick/animation, which needs in-world measurement.
- In a loaded map (The Island, standing still, 11 PrimalDinoCharacter in memory): freezing every dino
  (actor, mesh, movement and AI controller ticks off) vs normal, 8 A/B pairs: 25.8 vs 25.1 FPS — no
  gain, so throttling distant dinos cannot help. Host GPU 3D 30-45% in the world. FPS swings 18-32
  even on a static view: the limit is the emulator's frame pipeline, not game-side CPU or GPU work.
- The game already runs on the Vulkan RHI on MuMu (not GLES): the UE4 game thread calls vkCreateDevice
  (goldfish_vulkan "Detected Unreal Engine game", vulkan.ranchu.so loaded) and the process has an
  RHIThread, which UE 4.17 only creates for Vulkan. So the OpenGL.* / RHI.SyncIntervalOgl A/B tests above
  could not have had an effect. GameUserSettings.ini lives in /data/data/<pkg>/files/ShooterGame/Saved/
  Config/Android/ (internal storage, root only), not on /sdcard.
- vCPU count, main menu, on AC, 60 s windows (SurfaceFlinger --latency on the BLAST layer): 6 vCPU
  33.8/30.8/26.7; 12 vCPU (max, = all host threads) 30.6/27.0/27.4/25.1 after warm-up; 6 vCPU again
  24.6/25.1/24.3/17.6 (redwood scene). No gain from more cores; the menu flythrough cycles beach/snow/
  redwoods and the scene changes FPS more than the setting does. Left at 6 vCPU.

## v1.0 work (2026-11-29) — mod folders + pak mounting
- Mods are folders with mod.json (see mods/MANIFEST.md); resolver verified on MuMu: missing dep,
  version mismatch, loader version, duplicate id, two separate cycles reported separately, optional
  dep, dependent unloaded before / reloaded after its dependency, folder removal, config.ini edits do
  not reload, panel ON/OFF, old ArkMods/<id>.ini + mods.ini keys migrated.
- adb push cannot create sub-folders under Android/data on Android 12 (secure_mkdirs: chown EPERM):
  deploy.sh pushes to /data/local/tmp and `cp -r` from there (shell can).
- Game paks: OBB = stored zip; main obb holds pakchunk0-Android.pak (34285 files, mount ../../../),
  patch obb pakchunk1-Android.pak (23609 files, mount ../../../ShooterGame/Content/PrimalEarth/).
  Pak version 4, index NOT encrypted, entries zlib (64 KB blocks) or stored, none encrypted, no .sig
  files; cooked as .uasset + .uexp (+ .ubulk). In-data entry header = index entry with Offset 0;
  v4 block offsets are absolute; SHA1 over the stored (compressed) bytes. tools/pak.py reads
  (also straight from an .obb) and writes this format (verified byte layout against the game's).
- Mounting: FPlatformFileManager::Get() -> FindPlatformFile(L"PakFile") -> FPakPlatformFile::Mount(
  file, order, mountpoint|null). The engine's Android file layer only opens paths relative to
  /data/data/<pkg>/files (leading "/" and every "../" are dropped: absolute /sdcard paths and
  "../../../../sdcard/..." both fail) -> the loader copies mod paks to files/arkml_paks/<id>/ (only
  when size/mtime differ) and mounts "../../../arkml_paks/<id>/x.pak" at order 1000 + manifest order.
  Unsigned paks mount fine (no signing check in this build).
- Verified: a pak with copies of game assets under a NEW path (/Game/Mods/PakTest/...) loads:
  DinoColorSet_Galli_C and Dodo_Character_BP_C (BlueprintGeneratedClass) from the mod pak; the Dodo
  copy spawns in M_TheIsland and walks around (AI, mesh, status component OK). Cooked packages do
  not store their own path in a way that breaks loading from another path. Pak hot reload
  (unmount -> copy -> mount) works. Classes loaded in the main menu are GC'd on map travel unless
  referenced: load them when needed.
- Creating NEW blueprint logic still needs the UE 4.17 editor (cook for Android, project named
  ShooterGame); without it: copies of game assets with edited properties (next: uasset/uexp editor).

## AngelScript host (2026-11-29)
- AngelScript 2.39.0 vendored in loader/angelscript (zlib). One change: ConfigError() honours
  `asSoftConfigErrors` so a failed on-demand registration does not poison the engine (AS otherwise
  sets configFailed and refuses every later build). Native calling convention works on arm64 under
  houdini (AS_ARM64): FString returned by value (x8), float/int/bool/handle args verified.
- One engine, one module per mod (name = mod id). Entry points by name: OnLoad(), OnUnload(),
  OnTick(float). CScriptBuilder for #include (must stay inside the mod folder) and #pragma.
  Line callback aborts a call after 5 s (endless loop -> "aborted", game continues). Exceptions are
  logged with a call stack (file:line:col), rate-limited to 1/s per script.
- Game types from reflection, registered on demand: the host tokenizes the script files; type
  names (C++ style: A/U prefix for classes, F for structs, enums as-is) and member names that occur
  as identifiers are registered (members of every registered type are filtered by the token set,
  inherited ones included; member types get registered too, until stable). 4377 types known in the
  main menu; a script naming ~10 types compiles in ~120 ms.
  - classes: asOBJ_REF|asOBJ_NOCOUNT (raw pointers). Core methods on all: GetName, GetPathName,
    GetClass, GetOuter, IsA, IsValid, GetAddress; `X::StaticClass()` (a namespace may share the
    name of a type: works). Casts: opImplCast to registered ancestors, checked opCast to descendants.
  - numeric / native bool / struct / FString / FName / FText fields: RegisterObjectProperty at the
    offset (direct). Object, weak, bitfield-bool, enum, fixed-array (indexed accessor) and TArray
    (TArray<T>@ view: Num, [i], Add, RemoveAt, Empty) fields via generic accessors (validity checked).
  - UFunctions: generic thunk, parameter block from UStruct::InitializeStruct / DestroyStruct
    (exported), ProcessEvent via dispatch::CallOriginal (bypasses hooks, like the C API). Out params
    -> &out, arrays -> array<T> (&in / &out / return). Static functions on the CDO
    (/Script/Pkg.Default__Class), registered in namespace <Class>.
  - structs: value types with UScriptStruct::InitializeStruct / CopyScriptStruct / DestroyStruct;
    size = PropertiesSize aligned to MinAlignment (UStruct+0x44; FVector 12, FTransform 48).
    FVector/FRotator/FVector2D/FLinearColor/FVector4 get constructors, + - * / and Size/ToString.
- Native calls: `#pragma native "decl" "mangled symbol"` binds any exported engine function
  (asCALL_CDECL / asCALL_CDECL_OBJFIRST for "Type::Method"). Verified: APrimalCharacter::IsAlive,
  GetMaxHealth, AActor::GetDistanceTo(const AActor*), FMath::ClampAngle, FormatIntToHumanReadable.
- Native mods get the engine through api->script_engine(); their registrations go into a config
  group per library (removed on unload).
- Verified in game: field chains (pawn.CharacterMovement.MaxWalkSpeed), static array
  (CurrentStatusValues[0]), K2_GetActorLocation -> FVector, UGameplayStatics::GetAllActorsOfClass out
  array, Tags.Add/RemoveAt, enum compare (MovementMode == MOVE_Walking), SpawnActor + SetActorScale3D
  (giant dodo), FString field write (TamedName), pre-hook on Actor.ReceiveTick with
  Params.GetFloat("DeltaSeconds"), OnNewObject, hot reload with OnUnload, import between mods,
  compile errors with file:line:col, 5 s abort. Character.OnLanded is not delivered via ProcessEvent.

## UI as a mod, Lua removed (2026-11-29)
- arkml.ui (mods/arkml_ui) = former ui.cpp/umg.cpp + shim (dispatch/hook/log -> ArkModAPI, mods:: ->
  "loader" service). It uses inline hooks, so it cannot be unloaded live. Provides "arkml.ui"; the
  loader forwards ArkModAPI ui_* / on_draw / on_touch to it. UI:: for scripts registered through
  api->script_engine() (config group of the library). Verified: panel lists C / script mods with
  toggles, windows, SETTINGS; script window controls (Label/Button/Check/Number) call back; HUD
  drawing from UI::OnDraw; script hot reload releases its callbacks.
- A mod library cannot call AngelScript's global functions (asGetActiveContext...): they live
  hidden in the loader; only the virtual interfaces work. Script-side owner comes from the
  "loader" service (script_owner), calls through script_call.
- Lua 5.4 removed (loader/lua, lua_runtime). spawner / teleport / rates / example and the template
  are AngelScript now. Verified in game: Spawner (APrimalDinoCharacter::SpawnDino static with 14
  params -> "Raptor - Lvl 30: 480/480"; UPrimalItem::AddNewItem 100 metal ingot), Teleport (save /
  go, point migrated from the old teleport.ini), Rates (XP 1 -> 3, taming 2.5 -> 5 via
  ark::FieldAddress + mem::ReadFloat/WriteFloat; restored by OnUnload).
- The respawn screen's buttons need a press of ~250 ms (adb `input tap` is too short).
- OPEN: one SIGSEGV on the game thread (pc in houdini's translation cache, no ARM backtrace) at
  17:20:23, ~2 s after a script mod loaded, while churning mod folders in the world (Teleport
  window open, player had died and respawned before). Not reproduced by the same sequence nor by
  83 hot reloads of 5 script mods in the world afterwards.

## Mod assets without the editor (2026-11-29)
- tools/uasset.py reads / edits cooked 4.17 packages: they are "unversioned" (FileVersionUE4 = 0 ->
  4.17 = 513), legacy -7, no custom versions. Name map entries carry two hashes: low = FCrc::
  Strihash_DEPRECATED (MSB-first CRC table, uppercased), high = FCrc::StrCrc32 over 4-byte chars
  (verified against all stored names). Adding a name shifts every summary offset field, the total
  header size, BulkDataStartOffset and every export SerialOffset; adding a tag grows the export's
  SerialSize and shifts later exports. New tags go before the export's "None" terminator.
- Dodo_Character_BP: CDO Default__Dodo_Character_BP_C, component templates CollisionCylinder,
  CharMoveComp (MaxWalkSpeed 65), CharacterMesh0. MaxWalkSpeed 65 -> 400 in a copy under
  /Game/Mods/TurboDodo/ -> spawned instances walk at 400 (normal dodos 65). RelativeScale3D on the
  capsule template does NOT stick: ARK scales dinos itself at spawn (Dodo Scale / GetAdultScale3D).
- mods/turbo_dodo = pak + script + manifest; its pak is built from the user's own game files by
  tools/make_turbo_dodo.py (game assets are never committed; *.pak ignored). Removing the mod
  unmounts the pak and deletes its copy in files/arkml_paks.

## 1.0.1 / 1.1.0 (2026-11-29 .. 30)
- as.predefined: generated from reflection over all known types (no registration) + the script
  engine's registered API. Crash found: the type-name cache kept classes the game had unloaded
  (blueprints of a previous map) -> ScanTypes now drops invalid entries.
- arkml.modmenu split from arkml.ui (service v2: overlay, style, on_click, items, open_settings,
  set_modal, any_window_open). The menu mod has no inline hooks, so it reloads live; on unload it
  must give the main menu's ButtonPanel its height back (AddMenuEntry scales it by n/(n-1)) — first
  try forgot it, the buttons shifted and a tap landed on EXIT (System.exit(0), not a crash).
  Click handlers are owned by the menu library's base address so the UI drops them on unload.
- ark::HookNative: permanent inline hook per function -> stub from a pool of 32 (template naked
  functions) that saves x0-x8 / d0-d7 into a 176-byte block and calls the dispatcher; CallWithRegs
  re-enters the original with those registers. Verified: 6083 APrimalCharacter::IsAlive calls in
  3 s, GetMaxHealth result replaced (999 seen by a #pragma native call), mod removed fine.
- ark::Hook paths use engine names (ShooterCharacter, not AShooterCharacter): the script name is now
  mapped. Verified in game: drinking water (tap on the water surface, not the hand button) fires
  ark::Hook("AShooterCharacter.ServerCheckDrinkingWater") and HookNative on the RPC and its
  _Implementation.
- Probe mods moved from mods/ to research/.

## Netplay (2026-11-30)
- The client build has the server code: `open M_TheIsland?listen` from the main menu loads the
  single-player save as a listen server (IsServer, not standalone, UDP 7777 bound).
- MuMu (Hyper-V backend): bridge mode lists no adapters; NAT port forwards in the .nemu are rebuilt
  from vm_config.json on every start. Hence tools/netplay: udptun (in the guest, TCP<->UDP, one UDP
  socket per player) + netplay_relay.py (PC, UDP 7777 on all NICs <-> adb forward tcp:7778).
  A second instance reaches the PC as 10.0.2.2.
- Join refused with "Free Slots Full." (shown as the Primal Pass popup): ShooterGameSession has
  MaxPlayers 8 and NumReservedSlotsConfig 10 -> set the reservation to 0.
- Host crash when a remote player is in the world: UTargetingObject::UpdateHighlight ->
  AShooterHUD::CanShowMultiUseUIFor with HUD null (remote PCs have none) -> HookNative returns false.
- Loader crash in for_each_object (IsA on a half-built / dying object): iterate with
  engine::LiveObject, which skips Async/AsyncLoading/Unreachable/PendingKill items.
- Player id on the server: FUniqueNetIdString "a_<number>" (string at +24 of the id object).
  A cloned MuMu instance has the same id as the original (not from android_id / IMEI / MAC):
  the server takes the joiner for a second login of the host and "kicks" the host
  (UPrimalPlayerData::MatchesPlayer -> FNetControlMessage<20>::Send to a null connection = crash;
  netplay skips the send). Real players on other devices have their own id - not yet tested.
- In a network session the host's single-player character is not matched (new id) - needs a new
  survivor with a new name.
- Tether ("friends get teleported to me"): AShooterGameMode::ListenServerClampPlayerLocations moves
  any player further than 30590 * GListenServerTetherDistanceMultiplier (about 306 m) from the host,
  or in a different set of TileStreamingVolumes (The Island has 28). The game state's
  ListenServerTetherDistanceMultiplier (0x850) is copied into the global every tick - write both.
  Netplay 0.2.0: leash_distance_m sets the multiplier, 0 skips the function (SetReturn).
- Map streaming on the listen server: UWorld::Tick -> UWorldComposition::UpdateStreamingState()
  takes the FIRST local player's view location only and calls UpdateStreamingState(const FVector*,
  int Num); GetDistanceVisibleLevels loops over all Num locations (union of TileStreamingVolumes and
  distance tiles). The Island: 319 streaming levels, ~48 loaded around one player. Outside them the
  server has only a coarse proxy terrain (line traces: up to ~4 m off, no rocks / caves / meshes).
  Netplay hooks UpdateStreamingState(ptr, n): copies the n locations + remote pawns' locations into a
  FMemory::Malloc'd FVector[16] and passes that (a fake far point: +15 levels, detailed terrain).
- The clamp's tile test: host's tile volumes (EncompassesPoint of every ATileStreamingVolume) vs the
  player's; none shared -> teleport regardless of distance. Netplay sets a flag around the original
  clamp and returns true from AVolume::EncompassesPoint for tile volumes inside it -> only the
  distance test remains. EncompassesPoint: ~1700 calls/s on the host, almost all from the clamp.
  Verified on the host alone (no remote player to pull back yet).
- "New survivor after death / restart": on mobile HandleStartingNewPlayer is empty and
  DoServerCheckUnfreeze only calls ClientShowSpawnUI when GameState.bAllowSpawnPointSelection, so
  PlayerData is never loaded from <uid>.arkprofile and the spawn UI offers only a new survivor.
  Fix: hook DoServerCheckUnfreeze_Implementation; if the PC has no pawn and no MyPlayerData, call
  GetPlayerDataFor(pc, created, bForce=false, cfg, bAutoCreate=false, bDontSave=true) (loads the
  profile through vtable+0xbf0 LoadPlayerData) and, if found, StartNewShooterPlayer(pc, false, true,
  cfg) -> HandleNewPlayer possesses the saved body or shows the respawn screen. Verified as host
  (restart alive, restart after death); remote clients not yet tested.
- Server settings: ShooterGameMode / ShooterGameState float and bool fields (DayCycleSpeedScale,
  DinoDamageMultiplier, ...); netplay writes them each second while hosting, remembers the game's
  values and restores them on reset / unload.

## 1.2.0 (2026-12-07) — i18n as a mod (arkml.i18n)
- Core has no languages any more: loader/src/i18n.* removed; loader service `lang` and script
  `ark::Lang()` / new `ark::Tr(text)` ask the "arkml.i18n" service (English without it).
- mods/arkml_i18n: language = config `language` game (default) | device | code. Game language via
  /Script/Engine.Default__KismetInternationalizationLibrary GetCurrentLanguage / SetCurrentLanguage
  (Culture, SaveToConfig=false) through ProcessEvent; `game_language` switches ARK itself live (main
  menu "OPTIONS" -> "Настройки", "EXIT" -> "ВЫХОД") and gives the original language back when cleared
  or on unload. Device: persist.sys.locale / ro.product.locale.
- The game has 23 cultures in pakchunk0 (ShooterGame/Content/Localization/Game/<c>/ShooterGame.locres,
  LocRes version 1 "compact": magic GUID, u8 version, i64 offset of the string array (FStrings,
  negative length = UTF-16), then namespaces -> keys {FString key, u32 source hash, i32 string index}).
  Read at runtime with FFileHelper::LoadFileToArray("../../../ShooterGame/Content/Localization/Game/
  <c>/ShooterGame.locres") through the pak layer; en x ru = 5926 English->Russian pairs by key.
- Lookup: owner's lang/<code>.txt (then base code), every mod's file, game dict exact, then for
  ALL-CAPS text the game dict by uppercased English with the result uppercased (Latin/Greek/Cyrillic).
  Results interned (stable pointers). Files: "English = translation", # comments, \n \t \= escapes,
  "quoted" keeps edge spaces. Reload when language / file mtimes / owner tokens change (2 s tick),
  `revision()` bumps.
- arkml.ui translates mod window texts at build time with the window owner (scripts keep English);
  rebuilds window lists on revision change. arkml.modmenu translates mod names/descriptions and the
  toggle/window labels of a mod page (actions keep the English key), Relocalize() rebuilds everything
  incl. the MODS entry text. Their old copies of i18n.cpp replaced by mods/shared/i18n.cpp (service
  client, owner = own library base via dladdr).
- No optional dependency on arkml.i18n: with one, disabling the language mod reloaded arkml.modmenu
  and every mod above arkml.ui (cascade). The client looks the service up on each call instead.
- Loader folder fingerprint skips the top-level lang/ folder: editing a translation does not reload
  the mod (verified: Spawner not reloaded, i18n picked the file up).
- Built-in script mods: T("en","ru") / RU tables converted to ark::Tr + lang/ru.txt (spawner, teleport,
  rates, netplay, template); window labels stay English in code.
- Verified on MuMu: live switch en -> ru (menu, MODS entry, Spawner window), game_language=ru switches
  ARK and clearing it switches back, disabling / enabling the mod live (only it loads), restart keeps
  the setting, loader.ini migrated to loader.ini.old.

## 1.2.0 — crash handler (loader/src/crash.cpp)

- `sigaction` for SEGV/BUS/ILL/FPE/ABRT/TRAP with SA_ONSTACK, installed after engine init (UE4's
  handlers are already in place) and chained to the old handler afterwards; for SEGV & co. the
  handler resets to SIG_DFL and returns, so the faulting instruction kills the process for real.
  Alternate signal stack is set only on the game thread (posted through dispatch).
- Report built in a static buffer with hand-written formatting (no malloc/stdio in the handler):
  regs from `ucontext_t.uc_mcontext` (arm64: regs[31], sp, pc, pstate), backtrace = pc, lr, then
  the frame-pointer chain bounded to 16 MB above sp. Library names/offsets from a table filled
  with `dl_iterate_phdr` at install (56 libraries) plus every mod library at dlopen.
- Blame: innermost frame inside a mod library, else the innermost script on the script stack
  (`crash::EnterScript` in `script::Call`). Verdict in `crashes/last.txt` (mod, file, uptime),
  read by `crash::Startup` before mods load; `early_crashes` counts unattributed crashes in the
  first 90 s, reset after 2 min of play (t == 40 in the scan loop) or after a safe-mode run.
- Log keeps the last 40 lines in a ring (`logx::Recent`) for the report.
- On MuMu (x86_64 host, arm64 through NativeBridge) the reports are right: native null write →
  `crash_native.5.libcrash_native.so+0x1898 [mod crash_native]`; script `strlen(0)` →
  `libc.so+0x49b90`, blamed on the running script. debuggerd's own tombstone shows the
  translator's x86 registers, which is why our arm64 report is the useful one there.
  Our FATAL log line also shows up as debuggerd's "Abort message".

## 1.2.0 — arkml.ui 1.2 (service v3)

- Windows: model = flat control list; RowBegin/RowEnd and Tab are markers. Only the active tab's
  page is built (whole scroll list again on add/remove/tab switch, same reason as before: widgets
  added to a shown ScrollBoxAutoSize get no width). Tab strip is a HorizontalBox outside the scroll.
- Slider / EditableTextBox: their delegates cannot be bound from native code, so open windows poll
  `GetValue` / `GetText` every frame (one ProcessEvent each) and compare with what was shown.
- EditableTextBox 4.17 takes colors from `WidgetStyle.{Background,Foreground}Color` (SlateColor,
  ColorUseRule 0), not the widget's own properties; font copied from the game's TextBlock
  (FontObject + typeface + size only, never the whole FSlateFontInfo: it holds a TSharedPtr).
  On Android a tap opens UE4's native text dialog (Ok/Cancel); GetText changes after Ok.
- Slider: default thumb too small for touch -> `WidgetStyle.NormalThumbImage.ImageSize` 30x30,
  `BarThickness` 6 (umg::SetProp takes dotted paths through struct properties, kProp_Extra = struct).
- ProgressBar in ARK has `SetPercent(float, int32 InterpKey)` (extra param vs stock UE).
- Floating windows: not counted by AnyOpen (mod touch handlers keep working), not closed by other
  windows, hidden while a modal menu (MODS screen) is open.

## 1.2.0 — devtools (mods/devtools)

- Native mod on the arkml.ui v3 service. The whole window is rebuilt (`remove(window)` + add again)
  after every action, on the next tick: never inside a UI callback (the rebuild frees the callback
  data, and other queued callbacks may still point at it). Only the active tab's page is built.
- Android text input: UE4 copies every keystroke into the EditableTextBox while its system dialog
  is open, and HasKeyboardFocus stays true even after OK. arkml.ui hooks the JNI export
  `Java_com_epicgames_ue4_GameActivity_nativeVirtualKeyboardResult` (OK / Cancel) and reports an
  input's text only after it; without the hook (other platforms) at once.
- `stat none` does not clear `stat fps` in this build; `stat fps` again toggles it off.
- Testing over adb: the dialog's field needs a tap before `input text` (else the text goes nowhere).

## 1.2.0 — graphics (mods/graphics)

- Console variables through `mods/shared/cvar.*` (IConsoleManager singleton + FindConsoleVariable,
  Set / GetFloat found through the vtables of the exported FConsoleVariable* classes), set with
  ECVF_SetByConsole: higher than the scalability (`sg.*`) the game's own menu sets, so the game
  menu does not undo them. Checked once a second; a value changed behind our back is set again.
- Game defaults on MuMu (main menu): r.ScreenPercentage 68, r.ViewDistanceScale 0.6,
  grass/foliage.DensityScale 0.4, r.ShadowQuality 2, Shadow.MaxResolution 1024, CSM.MaxCascades 1,
  r.MaxAnisotropy 4, r.MobileHDR 1, r.MobileMSAA 1. Not in this build: grass.CullDistanceScale,
  r.LandscapeLOD*DistributionScale, r.MobileFrameRate.
- Main menu on MuMu: game values ~24 FPS, Potato ~24 (CPU-bound), Ultra ~17.

## 1.2.0 — AmberInstaller (amberinstaller/)

- Java app, no Gradle (aapt2 -> javac with core-lambda-stubs.jar -> d8 -> zipalign -> apksigner),
  ~75 KB, minSdk 24. Key `amber.keystore` (gitignored, keep it: updates need the same key).
- Assets: only the release's `-magisk.zip` (loader/libarkmodloader.so, mods/bundle.tar, VERSION).
  Module mode: `magisk --install-module` / `ksud module install` / `apd module install`.
  Direct mode: loader into the game's lib dir (owner and SELinux context copied from
  libgnustl_shared.so), VERSION + bundle.tar into <game data>/files/arkml_bundle (game uid, context
  of the data dir) - the loader's SeedBundledMods picks them up as for the Magisk module.
- ElfPatch.java adds DT_NEEDED without LIEF. What it took to load under MuMu's Intel Houdini (the
  ARM translator gives only "dlopen failed"; an arm64 test binary calling dlopen + dlerror showed
  the first cause):
  1. Android 10+ linker reads DT_NEEDED names through the .dynstr *section header* (sh_link of
     .dynamic): "get_string CHECK 'index < strtab_size_' failed" until that header is moved too.
  2. The new DT_NEEDED first in .dynamic (as LIEF does).
  3. The new PT_LOAD (in the PT_NOTE's slot) right after the other PT_LOADs, page-aligned, and its
     data right after the loaded part of the file; .symtab/.strtab/section headers move down by
     whole pages. A segment after the section header table loads in a plain executable under
     Houdini but not in the app process.
- Status of a direct install comes from the dynamic section (a grep for the name is wrong: the
  string stays in .dynstr after an uninstall), the version from arkml_bundle/VERSION or loader.log.
- Tested on MuMu: status, uninstall (LIEF-patched and own), install from GitHub (1.1.4), from a
  file (1.2.0, bundled mods updated), game starts with and without the loader. Module mode
  (Magisk / KernelSU / APatch) not tested: no such device.

## 1.2.0 — website (site/)

- Plain HTML/CSS/JS, no build step. Russian is the HTML itself, English is a dictionary in app.js
  (keys = data-t attributes); the choice is kept in localStorage, default from navigator.language.
- site/mods.js is generated by tools/make_site.py from tools/bundled_mods.txt (names and
  descriptions from mod.json, Russian from lang/ru.txt; icons copied to site/mods/). The Pages
  workflow regenerates it on deploy.
- Download buttons point at the releases page and switch to direct asset links (.apk, -magisk.zip,
  the MuMu .zip) once the GitHub API answers.
- Screenshots in site/img are from MuMu (1.2.0, main menu).
- Publishing needs: Settings -> Pages -> Source: GitHub Actions, then a push to main.

## 1.2.0 — dedicated server (Netplay 0.3.0)
- No server build of ARK Mobile exists; the client keeps the server code (listen server), so
  "dedicated" = the listen server without a local player. Config `dedicated = true`: at the main
  menu (UGameplayStatics::GetCurrentLevelName contains "MainMenu") netplay runs `open <map>?listen`
  (retried every 30 s).
- Rendering: static FViewport::SetGameRenderingEnabled(false, 0) (_ZN9FViewport23SetGameRenderingEnabledEbi)
  stops the whole viewport draw, UMG included -> the screen is black, our windows are not visible.
  MuMu: game process ~172% CPU with rendering, ~131% without (host idle on The Island).
- The single-player save possesses the host's survivor on map load. Dedicated: UnPossess() +
  SetSleeping(true, false) -> the body sleeps in the world like a logged-out player; the local
  DoServerCheckUnfreeze is skipped so the host never gets the spawn screen. Turning the mode off at
  runtime leaves the host bodiless (respawn screen) -> takes effect on the next start.
- Saving: AShooterGameMode::SaveWorld(false, false) (_ZN16AShooterGameMode9SaveWorldEbb) writes
  M_TheIsland.ark (+ .arktribe); fine while hosting. Game mode has TimeUntilNextSave (0x7a0) and
  AutoSavePeriodMinutes (0x7a8) - not relied on; netplay saves every save_minutes itself.
- Leash (ListenServerClampPlayerLocations) is skipped in dedicated mode (no host pawn to pull to).
- Clone of the server instance joining (same player id) takes over the sleeping host survivor -
  that is the "saved survivor restored" path; tested: joined via 10.0.2.2, walked, left.
  The server notices a player who vanished (app killed) after ~3 min (net driver timeout).
- tools/netplay/dedicated.py: sets the config through adb, restarts the game if running, starts
  udptun + relay (netplay_relay.serve), watchdog (pidof every 5 s -> relaunch), prints [netplay]
  log lines (tail -n +N, reset on a new pid). Killed game: back hosting in ~35 s.

## 1.2.0 — crash handler changes (after review)
- Blamed mod is NOT switched off any more: crashNote "crashed the game last time (ArkMods/crashes)"
  shown while it stays loaded (Resolve notes: loaded -> note = crashNote); cleared on any user
  toggle. Switched off only when the same mod crashed the game at start (uptime < 90 s) two runs in
  a row: crashes/early_mod_crashes = "<mod> <n>".
- Symbolization: crash::Install (game libraries loaded) rewrites the previous report: frames
  "libX.so+0xOFF" -> dladdr(base + off) -> __cxa_demangle (dlsym RTLD_DEFAULT), parameters cut.
  libUE4.so exports everything (nearest symbol is usually the right function); libarkmodloader's
  internals are hidden, libc under Houdini is not resolved by dladdr.
- Hang after a crash: on MuMu the chained UE4 handler left the game thread asleep on a futex
  (signals blocked), process alive and frozen forever. Handler now does signal(SIGALRM, SIG_DFL);
  alarm(8) before chaining -> process ends 8 s later at the latest (verified: exits ~8 s after).

## UE 4.17 editor environment — step 1: how the game is cooked (2026-12-08)
- Engine: "++UE4+Release-4.17" (build path strings in libUE4.so); patch number not recorded. The
  launcher offers 4.17.2; patches within 4.17 keep the package format.
- Cook target: Android ASTC only (bMultiTargetFormat_ASTC, all other formats off), ES3.1 + Vulkan
  (Engine/GlobalShaderCache-GLSL_ES3_1_ANDROID.bin, -SF_VULKAN_ES31_ANDROID.bin), MobileHDR on,
  forward shading off. Packages unversioned, licensee 0, no custom versions = stock serialization.
- main.obb: pak v4, mount ../../../ (Engine + ShooterGame, 34285 files, incl. all engine content
  and ShooterGame/AssetRegistry.bin + DevelopmentAssetRegistry.bin); patch.obb: mount
  ../../../ShooterGame/Content/PrimalEarth/ (23609 files).
- tools/ue/ShooterGame = project template with those settings (project must be named ShooterGame
  so /Game/... maps to the game's content). Game's renderer/Android sections copied, without its
  keys / IDs. Mod assets go under Content/Mods/<mod>/.
- Classes of the game (/Script/ShooterGame.*) are native code in libUE4.so, not assets: blueprints
  that derive from them need stub C++ classes in the editor (later, generated from the SDK dump).
  The game's cooked blueprints cannot be opened in the editor (graphs stripped by cooking).
