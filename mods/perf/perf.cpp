// Perf: engine console variables that cut CPU work without touching how the game looks.
// ARK Mobile on an x86 emulator is CPU-bound (ARM code is translated), so the wins are in
// threading: animation, ticking and GC off the game thread. Each tweak is a line in
// perf/config.ini ("cvar = value", "-" = leave the game's value); edits apply while the game
// runs, and switching the mod off (or setting "-") puts the game's own value back.
#include <arkmod.h>

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {

const ArkModAPI* api;

struct Tweak {
    const char* name;
    const char* def;   // value written to config.ini the first time ("-" = off by default)
    const char* help;
};

// All default to "-": on MuMu (main menu, A/B-measured) none of these changed FPS, so the mod is
// a tool to experiment with; see NOTES.md.
const Tweak kTweaks[] = {
    {"a.ParallelAnimUpdate", "-", "animation update on worker threads"},
    {"a.ParallelAnimEvaluation", "-", "animation evaluation on worker threads"},
    {"a.ForceParallelAnimUpdate", "-", "parallel anim update even where the game disables it"},
    {"a.ParallelBlendPhysics", "-", "ragdoll blending on worker threads"},
    {"tick.AllowAsyncComponentTicks", "-", "component ticks on worker threads"},
    {"tick.AllowAsyncTickDispatch", "-", "tick dispatch on worker threads"},
    {"tick.AllowAsyncTickCleanup", "-", "tick cleanup on worker threads"},
    {"tick.AllowConcurrentTickQueue", "-", "concurrent tick queue"},
    {"tick.DoAsyncEndOfFrameTasks", "-", "end-of-frame tasks run alongside the frame"},
    {"r.OneFrameThreadLag", "-", "game and render threads overlap by one frame"},
    {"r.RHIThread.Enable", "-", "separate RHI thread"},
    {"r.FinishCurrentFrame", "-", "0 = do not wait for the GPU at frame end"},
    {"gc.AllowParallelGC", "-", "garbage collection on worker threads"},
    {"gc.TimeBetweenPurgingPendingKillObjects", "-", "seconds between garbage purges"},
    {"a.URO.Enable", "-", "update-rate optimisation for distant skeletal meshes"},
    {"s.AsyncLoadingThreadEnabled", "-", "async loading thread"},
    // CPU<->GPU sync points: on an emulator every wait crosses the VM boundary.
    {"RHI.SyncIntervalOgl", "-", "0 = do not wait for vsync on present (OpenGL)"},
    {"r.VSync", "-", "vsync"},
    {"r.NumBufferedOcclusionQueries", "-", "frames of occlusion results in flight (more = fewer GPU waits)"},
    {"r.AllowOcclusionQueries", "-", "hardware occlusion queries"},
    {"g.TimeToBlockOnRenderFence", "-", "ms the game thread sleeps between render-fence polls"},
    {"OpenGL.UseMapBuffer", "-", "upload buffers via glMapBuffer"},
    {"OpenGL.UseStagingBuffer", "-", "upload buffers via a staging buffer"},
    {"OpenGL.UseBufferDiscard", "-", "orphan buffers on update"},
    {"OpenGL.UBODirectWrite", "-", "write uniform buffers directly"},
    {"OpenGL.UseEmulatedUBs", "-", "emulated uniform buffers"},
};
constexpr int kCount = sizeof(kTweaks) / sizeof(kTweaks[0]);

// ---------------------------------------------------------------- console variables via libUE4
using FindVarFn = void* (*)(const void* mgr, const wchar_t* name);
using GetFloatFn = float (*)(const void* var);
using SetFn = void (*)(void* var, const wchar_t* value, uint32_t flags);
constexpr uint32_t kSetByConsole = 0x09000000;  // EConsoleVariableFlags::ECVF_SetByConsole (UE 4.17)

void** gSingleton;
FindVarFn gFind;
std::vector<void*> gGetFloatImpls, gSetImpls;

struct Var {
    void* obj = nullptr;
    GetFloatFn get = nullptr;
    SetFn set = nullptr;
    bool looked = false;
    bool applied = false;   // we changed it and must restore
    std::string original;   // game's value before we touched it
    std::string current;    // value we last applied
};
Var gVars[kCount];
int gEnabled = 1;
int gLastEnabled = -1;
int gFrame = 0;

std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

std::string Num(float v) {
    char b[32];
    if (v == std::floor(v) && std::fabs(v) < 1e9f) snprintf(b, sizeof b, "%d", static_cast<int>(v));
    else snprintf(b, sizeof b, "%g", v);
    return b;
}

// Finds the vtable slot of a virtual whose implementations we know by symbol.
template <class Fn>
Fn Slot(void* obj, const std::vector<void*>& impls) {
    void** vt = *static_cast<void***>(obj);
    for (int i = 0; i < 48; ++i)
        for (void* f : impls)
            if (vt[i] == f) return reinterpret_cast<Fn>(f);
    return nullptr;
}

Var& Lookup(int i) {
    Var& v = gVars[i];
    if (v.looked) return v;
    v.looked = true;
    void* mgr = gSingleton ? *gSingleton : nullptr;
    if (!mgr) { v.looked = false; return v; }
    v.obj = gFind(mgr, Wide(kTweaks[i].name).c_str());
    if (!v.obj) { api->log("perf: %s not found", kTweaks[i].name); return v; }
    v.get = Slot<GetFloatFn>(v.obj, gGetFloatImpls);
    v.set = Slot<SetFn>(v.obj, gSetImpls);
    if (!v.get || !v.set) {
        api->log("perf: %s has an unknown type, skipped", kTweaks[i].name);
        v.obj = nullptr;
    }
    return v;
}

void SetVar(int i, Var& v, const std::string& value) {
    v.set(v.obj, Wide(value).c_str(), kSetByConsole);
}

void Apply() {
    for (int i = 0; i < kCount; ++i) {
        Var& v = Lookup(i);
        if (!v.obj) continue;
        std::string want = gEnabled ? api->config_string(kTweaks[i].name, kTweaks[i].def) : "-";
        if (want.empty()) want = "-";
        if (want == "-") {
            if (v.applied) {
                SetVar(i, v, v.original);
                api->log("perf: %s restored to %s (now %s)", kTweaks[i].name, v.original.c_str(), Num(v.get(v.obj)).c_str());
                v.applied = false;
                v.current.clear();
            }
            continue;
        }
        if (v.applied && want == v.current) continue;
        if (!v.applied) v.original = Num(v.get(v.obj));
        SetVar(i, v, want);
        float now = v.get(v.obj);
        v.applied = true;
        v.current = want;
        api->log("perf: %s %s -> %s (now %s)", kTweaks[i].name, v.original.c_str(), want.c_str(), Num(now).c_str());
    }
}

void Tick(void*) {
    if (++gFrame % 30 && gEnabled == gLastEnabled) return;  // config is re-read at most once a second anyway
    gLastEnabled = gEnabled;
    Apply();
}

void LogAll() {
    std::string s = "perf: game values:";
    for (int i = 0; i < kCount; ++i) {
        Var& v = Lookup(i);
        if (v.obj) s += std::string(" ") + kTweaks[i].name + "=" + Num(v.get(v.obj));
    }
    api->log("%s", s.c_str());
}

}  // namespace

extern "C" __attribute__((visibility("default"))) const char* ArkMod_Name() { return "Perf"; }

extern "C" __attribute__((visibility("default"))) int ArkMod_Init(const ArkModAPI* a) {
    api = a;
    if (a->version < 2) return 1;
    gSingleton = static_cast<void**>(a->find_symbol("_ZN15IConsoleManager9SingletonE"));
    gFind = reinterpret_cast<FindVarFn>(a->find_symbol("_ZNK15FConsoleManager19FindConsoleVariableEPKw"));
    for (const char* t : {"16FConsoleVariableIiE", "16FConsoleVariableIfE", "19FConsoleVariableRefIiE",
                          "19FConsoleVariableRefIfE", "19FConsoleVariableRefIbE", "22FConsoleVariableBitRef"}) {
        if (void* g = a->find_symbol((std::string("_ZNK") + t + "8GetFloatEv").c_str())) gGetFloatImpls.push_back(g);
        if (void* s = a->find_symbol((std::string("_ZN") + t + "3SetEPKw21EConsoleVariableFlags").c_str())) gSetImpls.push_back(s);
    }
    if (!gSingleton || !gFind || gGetFloatImpls.empty() || gSetImpls.empty()) return 2;
    a->ui_toggle("PERF TWEAKS", &gEnabled);
    LogAll();
    a->on_tick(Tick, nullptr);
    return 0;
}

extern "C" __attribute__((visibility("default"))) void ArkMod_Shutdown() {
    gEnabled = 0;
    Apply();
}
