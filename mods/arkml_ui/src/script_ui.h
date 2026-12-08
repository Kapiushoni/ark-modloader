// UI:: for AngelScript mods (they list "arkml.ui" in their mod.json dependencies).
#pragma once
#include <angelscript.h>

namespace scriptui {
void Register(asIScriptEngine* e);
void RemoveOwner(const void* owner);
void Tick();  // game thread, every few frames: shown editor widgets follow map loads  // a script unloaded: release its callbacks and values
}  // namespace scriptui
