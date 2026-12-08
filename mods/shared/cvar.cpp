#include "cvar.h"

#include <arkmod.h>

#include <cmath>
#include <cstdio>
#include <map>
#include <vector>

namespace cvar {
namespace {

using FindVarFn = void* (*)(const void* mgr, const wchar_t* name);
using GetFloatFn = float (*)(const void* var);
using SetFn = void (*)(void* var, const wchar_t* value, uint32_t flags);
constexpr uint32_t kSetByConsole = 0x09000000;  // EConsoleVariableFlags::ECVF_SetByConsole (UE 4.17)

const ArkModAPI* api;
void** gSingleton;
FindVarFn gFind;
std::vector<void*> gGetFloat, gSet;

// The vtable slot of a virtual whose implementations we know by symbol.
template <class Fn>
Fn Slot(void* obj, const std::vector<void*>& impls) {
    void** vt = *static_cast<void***>(obj);
    for (int i = 0; i < 48; ++i)
        for (void* f : impls)
            if (vt[i] == f) return reinterpret_cast<Fn>(f);
    return nullptr;
}

std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

}  // namespace

struct Var {
    void* obj = nullptr;
    GetFloatFn get = nullptr;
    SetFn set = nullptr;
};

bool Init(const ArkModAPI* a) {
    api = a;
    gSingleton = static_cast<void**>(a->find_symbol("_ZN15IConsoleManager9SingletonE"));
    gFind = reinterpret_cast<FindVarFn>(a->find_symbol("_ZNK15FConsoleManager19FindConsoleVariableEPKw"));
    for (const char* t : {"16FConsoleVariableIiE", "16FConsoleVariableIfE", "16FConsoleVariableI7FStringE",
                          "19FConsoleVariableRefIiE", "19FConsoleVariableRefIfE", "19FConsoleVariableRefIbE",
                          "22FConsoleVariableBitRef"}) {
        if (void* g = a->find_symbol((std::string("_ZNK") + t + "8GetFloatEv").c_str())) gGetFloat.push_back(g);
        if (void* s = a->find_symbol((std::string("_ZN") + t + "3SetEPKw21EConsoleVariableFlags").c_str())) gSet.push_back(s);
    }
    return gSingleton && gFind && !gGetFloat.empty() && !gSet.empty();
}

Var* Find(const char* name) {
    static std::map<std::string, Var> cache;
    auto it = cache.find(name);
    if (it != cache.end()) return it->second.obj ? &it->second : nullptr;
    void* mgr = gSingleton ? *gSingleton : nullptr;
    if (!mgr) return nullptr;  // not yet: try again later
    Var v;
    v.obj = gFind(mgr, Wide(name).c_str());
    if (v.obj) {
        v.get = Slot<GetFloatFn>(v.obj, gGetFloat);
        v.set = Slot<SetFn>(v.obj, gSet);
        if (!v.get || !v.set) {
            api->log("cvar: %s has a type we cannot use", name);
            v.obj = nullptr;
        }
    }
    Var& stored = cache[name] = v;
    return stored.obj ? &stored : nullptr;
}

float Get(Var* v) { return v && v->get ? v->get(v->obj) : 0.f; }

void Set(Var* v, const std::string& value) {
    if (v && v->set) v->set(v->obj, Wide(value).c_str(), kSetByConsole);
}

std::string Num(float v) {
    char b[32];
    if (v == std::floor(v) && std::fabs(v) < 1e9f) snprintf(b, sizeof b, "%d", static_cast<int>(v));
    else snprintf(b, sizeof b, "%g", v);
    return b;
}

}  // namespace cvar
