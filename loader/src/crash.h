// Crash handler: when the game crashes (SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP) a report
// goes to ArkMods/crashes/crash-<time>.txt: signal, fault address, registers, backtrace with
// library + offset, which mod is to blame and the last loader.log lines. The game's own handler
// (UE4, then Android's debuggerd) still runs afterwards. On the next start the report gets the
// names of the functions in the backtrace (the game's libUE4.so exports all of them).
//
// On the next start the loader reads the verdict: a mod that crashed the game gets a warning in the
// MODS menu and stays on - the player decides. Only a mod that crashed the game at start twice in a
// row is switched off (otherwise the game would never get to the menu). If the game crashed at
// start twice in a row and no mod could be blamed, that run is in safe mode (only arkml.* mods).
#pragma once
#include <string>

namespace crash {

// Process start: reads ArkMods/crashes/last.txt of the previous run (and removes it). Before mods load.
void Startup(const std::string& modsDir);

// The previous run's crash: the mod it was blamed on ("" = none / unknown) and the report file.
const std::string& BlamedMod();
const std::string& LastReport();

// The blamed mod also crashed the game at start the time before: switch it off.
bool BlamedAtStartTwice();

// This run loads only system mods (two crashes at start in a row without a culprit).
bool SafeMode();

// Installs the signal handlers (engine initialised, so UE4's handlers are already there).
void Install();

// Every library the loader loads for a mod: addresses in it are attributed to that mod.
void RegisterModule(const char* modId, const char* path, const void* base);

// The script of `modId` is running on this thread (nested calls allowed). Game thread.
void EnterScript(const char* modId);
void LeaveScript();

// Called once the game has run for a while without crashing: ends the "crashed at start" streak.
void MarkHealthy();

}  // namespace crash
