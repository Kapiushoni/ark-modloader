// Mod registry: mod folders (ArkMods/<folder>/mod.json), dependency resolution and load order,
// load / unload / hot-reload, enable state (ArkMods/mods.ini), per-mod settings
// (ArkMods/<folder>/config.ini), the ArkModAPI table and the service registry.
#pragma once
#include <string>

namespace mods {

void Setup(const std::string& modsDir, const std::string& cacheDir, const char* loaderVersion);
const std::string& Dir();  // the ArkMods folder

// Loader thread: compare the folder with the registry and queue loads/reloads/unloads
// (they run on the game thread).
void Scan();

// Game thread.
void SetEnabled(const std::string& id, bool enabled);

// A service provided by a loaded mod (or the loader's own "loader"), or nullptr.
const void* Service(const char* name);

}  // namespace mods
