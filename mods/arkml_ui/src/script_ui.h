// UI:: for AngelScript mods (they list "arkml.ui" in their mod.json dependencies).
#pragma once
#include <angelscript.h>

namespace scriptui {
void Register(asIScriptEngine* e);
void RemoveOwner(const void* owner);  // a script unloaded: release its callbacks and values
}  // namespace scriptui
