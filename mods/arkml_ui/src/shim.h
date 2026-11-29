// The UI mod is built from the loader's UI sources; this connects them to the loader through the
// public API (ArkModAPI) and the "loader" service instead of the loader's internals.
#pragma once
#include <string>
#include <vector>

#include "arkml_services.h"
#include "ui.h"

namespace shim {
extern const ArkModAPI* api;
extern const ArkLoaderService* loader;
bool Init(const ArkModAPI* a);  // false if the loader is too old
}  // namespace shim

// Same names the UI code used inside the loader.
namespace mods {
std::vector<ui::ModRow> PanelRows();
void SetEnabled(const std::string& id, bool enabled);
std::vector<ui::Setting> Settings(const void* owner);
void SaveSetting(const void* owner, const std::string& key, const std::string& value);
void RestoreToggle(const void* owner, const std::string& label, int* value);
void SaveToggle(const void* owner, const std::string& label, int value);
bool Busy();
bool DumpSdk();
void Rescan();
bool RemoveMod(const std::string& id);
std::string IconsDir();  // the UI mod's own icons (check_on.png, trash.png, ...)
}  // namespace mods
