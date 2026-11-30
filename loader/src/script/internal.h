// Shared between the script host files (not for mods).
#pragma once
#include <angelscript.h>

#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "host.h"

namespace script {

// A script function to call later (callback, hook, timer). Holds a reference to the function
// (and to the object for delegates).
struct Callback {
    Script* s = nullptr;
    asIScriptFunction* fn = nullptr;
    ~Callback();
};

struct Timer {
    int id;
    double due, interval;   // interval 0 = once
    Callback* cb;
};

struct Script {
    Host host;
    asIScriptModule* module = nullptr;
    bool dead = false;      // unloaded (late callbacks bail out)
    int errors = 0;
    double lastErrorLog = -1e9;
    int suppressed = 0;
    std::vector<std::unique_ptr<Callback>> callbacks;
    std::vector<Timer> timers;
    int nextTimer = 1;
    asIScriptFunction* onTick = nullptr;
    double lastTick = 0;
};

// Script whose code is running right now (from the active context), or nullptr.
Script* Current();

// Calls `fn` (of script `s`) with arguments set by `args`; on success calls `ret` (may be
// null) with the finished context. Exceptions and timeouts are logged and counted.
bool Call(Script* s, asIScriptFunction* fn, const std::function<void(asIScriptContext*)>& args,
          const std::function<void(asIScriptContext*)>& ret = nullptr);

// Keeps `fn` alive for the script's lifetime.
Callback* Keep(Script* s, asIScriptFunction* fn);

// Raises a script exception in the calling script (no effect outside script code).
void Throw(const std::string& msg);

double Now();

// Registration helpers: a failed registration poisons the engine (no more builds), so every
// call is checked and reported.
void Check(int r, const char* what, const std::string& decl);

// api.cpp: loader services (log, config, timers, hooks, objects, memory).
void RegisterApi(asIScriptEngine* e);
void RunTimers(Script* s);
void DropScript(Script* s);   // registrations owned by s (hooks, events, ...)

// native_hook.cpp: ark::HookNative (inline hooks on engine functions for scripts).
void RegisterNativeHooks(asIScriptEngine* e);
void DropNativeHooks(Script* s);

// ue.cpp: game types from reflection, registered on demand.
void RegisterUeCore(asIScriptEngine* e);
// Registers the game types and members named by `tokens` (identifiers used by a script).
void PrepareUe(const std::set<std::string>& tokens);
bool IsUeType(const std::string& asName);  // a game class / struct / enum of that name exists

}  // namespace script
