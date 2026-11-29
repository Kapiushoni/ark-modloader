// Mounting .pak files into the engine's pak file system (FPakPlatformFile, UE 4.17).
//
// The Android file layer of the engine only opens paths relative to the app's files folder
// (it drops a leading "/" and every "../"), so a mod's pak is copied to
// <files>/arkml_paks/<mod id>/<name>.pak and mounted as "../../../arkml_paks/...".
// The copy is refreshed only when the source changes.
#pragma once
#include <set>
#include <string>

namespace pak {

// The game's own paks are mounted with orders below ~110 (4 + 100 for *_P.pak); mod paks get
// kModBase + their manifest order so that they always win over the game.
constexpr int kModBase = 1000;

void Setup(const std::string& filesDir);  // the app's files folder (/data/data/<pkg>/files)
bool Available();                         // the pak platform file was found

// Copies `src` for mod `modId` and mounts it. `mount` = "" uses the mount point stored in the
// pak. On failure fills `err`.
bool Mount(const std::string& src, const std::string& modId, int order, const std::string& mount, std::string* err);
bool Unmount(const std::string& src, const std::string& modId);

// Deletes the copies of mods that are not in `keep`.
void Prune(const std::set<std::string>& keep);

// Whether the engine's file system sees `path` (e.g. "../../../ShooterGame/Content/Mods/X.uasset").
bool FileExists(const std::string& path);

}  // namespace pak
