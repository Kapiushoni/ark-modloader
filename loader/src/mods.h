// Mod registry: mod folders (ArkMods/<folder>/mod.json), dependency resolution and load order,
// load / unload / hot-reload, enable state (ArkMods/mods.ini), per-mod settings
// (ArkMods/<folder>/config.ini) and the ArkModAPI table.
#pragma once
#include <string>
#include <vector>

#include "ui.h"

namespace mods {

void Setup(const std::string& modsDir, const std::string& cacheDir, const char* loaderVersion);
const std::string& Dir();  // the ArkMods folder

// Loader thread: compare the folder with the registry and queue loads/reloads/unloads
// (they run on the game thread).
void Scan();

// Game thread.
void SetEnabled(const std::string& id, bool enabled);
std::vector<ui::ModRow> PanelRows();

// Panel toggles are remembered per mod as "toggle.<label> = 0/1" in its config.ini.
void RestoreToggle(const void* owner, const std::string& label, int* value);
void SaveToggle(const void* owner, const std::string& label, int value);

// The mod's settings in file order (remembered toggles left out) and writing one back.
std::vector<ui::Setting> Settings(const void* owner);
void SaveSetting(const void* owner, const std::string& key, const std::string& value);

}  // namespace mods
