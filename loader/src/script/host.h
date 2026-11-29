// AngelScript host: one script engine for all mods, one module per mod (named after its id).
// All script code runs on the game thread.
#pragma once
#include <functional>
#include <string>

class asIScriptEngine;

namespace script {

struct Host {
    std::string modId;
    std::string modDir;
    // Settings of the mod (config.ini), same mechanism as native mods.
    std::function<std::string(const std::string& key, const std::string& def)> config;
    std::function<void(const std::string& key, float min, float max, float step)> range;
    std::function<void(const std::string& key, const std::string& value)> save;
};

struct Script;

bool Init();                 // once, engine ready (game thread)
asIScriptEngine* Engine();   // for native mods that extend the script API (see arkmod.h)

// Compiles and starts the mod's script (entry file + #includes). On success returns the script
// (its address owns everything it registers); on failure nullptr and a message in `err`.
Script* Load(const std::string& entryPath, Host host, std::string* err);

// Calls OnUnload(), drops its registrations and discards the module.
void Unload(Script* s);

int ErrorCount(const Script* s);  // runtime errors so far (shown in the MODS panel)

// For the "loader" service (see arkml_services.h).
const void* CurrentOwner();       // the running script's owner token, or nullptr
int CallExternal(void* fn, void (*args)(void* ctx, void* user), void (*ret)(void* ctx, void* user), void* user);
bool AnyBusy();                   // a script is executing (unloading must wait)

// Declarations of the script API and every game type, for editors (as.predefined). Game thread.
std::string Predefined();
// Writes <dir>/as.predefined; false if the script engine is not running.
bool WritePredefined(const std::string& dir);

}  // namespace script
