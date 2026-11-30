// Shared by the mod libraries (arkml.ui, arkml.modmenu): connects code written against the loader's
// internals (dispatch::, hook::, logx::, mods::) to the public API (ArkModAPI) and the "loader" service.
#pragma once
#include <string>
#include <vector>

#include "arkml_services.h"

// Mod list rows and settings as the loader reports them (shared by the UI library and the menu).
namespace ui {
// What the panel shows for one mod (provided by the mods module).
struct ModRow {
    std::string id;        // key for SetEnabled
    std::string name;
    bool enabled;          // user's choice (persisted)
    bool loaded;           // currently running
    std::string note;      // e.g. "restart the game to apply", "failed to load - see loader.log"
    std::vector<const void*> owners;  // owner tokens of its loaded parts (toggles are looked up by them)
    bool hasSettings;      // its config.ini has settings (other than remembered toggles)

    bool Owns(const void* o) const {
        for (const void* x : owners) if (x == o) return true;
        return false;
    }
    const void* Owner() const { return owners.empty() ? nullptr : owners[0]; }
    std::string version, description, authors, icon;  // from mod.json; icon = full path or ""
};

// One "key = value" line of a mod's ini, for the SETTINGS window.
struct Setting {
    std::string key, value;
    bool ranged;           // the mod declared min/max/step for it
    float min, max, step;
};
}  // namespace ui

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
