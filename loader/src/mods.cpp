#include "mods.h"

#include <dirent.h>
#include <errno.h>
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>

#include "crash.h"
#include "dispatch.h"
#include "events.h"
#include "engine.h"
#include "hook.h"
#include "log.h"
#include "arkml_services.h"
#include "manifest.h"
#include "pak.h"
#include "sdk.h"
#include "script/host.h"
#include <angelscript.h>
#include "ui.h"

namespace mods {
namespace {

// config.ini keys the SETTINGS page shows: not "toggle.*" (menu toggles) or "state.*" (a mod's own state).
bool UserSetting(const std::string& k) { return k.compare(0, 7, "toggle.") != 0 && k.compare(0, 6, "state.") != 0; }

using engine::UObject;

std::string gModsDir, gCacheDir;
manifest::Version gLoaderVersion;

// ------------------------------------------------------------------ per-mod settings file
struct Config {
    std::string path;
    time_t mtime = 0;
    off_t size = -1;
    double lastCheck = -1;
    std::map<std::string, std::string> kv;
    std::vector<std::string> order;  // keys in file order
};

double Now() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

std::string Trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::map<std::string, std::string> ReadIni(const std::string& path, std::vector<std::string>* order = nullptr) {
    std::map<std::string, std::string> kv;
    if (order) order->clear();
    if (FILE* f = fopen(path.c_str(), "r")) {
        char line[1024];
        while (fgets(line, sizeof line, f)) {
            std::string l = Trim(line);
            if (l.empty() || l[0] == '#' || l[0] == ';') continue;
            size_t eq = l.find('=');
            if (eq == std::string::npos) continue;
            std::string k = Trim(l.substr(0, eq));
            if (order && !kv.count(k)) order->push_back(k);
            kv[k] = Trim(l.substr(eq + 1));
        }
        fclose(f);
    }
    return kv;
}

void Refresh(Config& c) {
    double now = Now();
    if (now - c.lastCheck < 1.0) return;
    c.lastCheck = now;
    struct stat st{};
    bool exists = stat(c.path.c_str(), &st) == 0;
    time_t mt = exists ? st.st_mtime : 0;
    off_t sz = exists ? st.st_size : -1;
    if (mt == c.mtime && sz == c.size) return;
    c.mtime = mt;
    c.size = sz;
    c.kv = ReadIni(c.path, &c.order);
}

// ------------------------------------------------------------------ registry
struct Range { float min, max, step; };

// A mod is a folder ArkMods/<folder>/ with a mod.json. While loaded it has one or more parts;
// each part has its own owner token (library base address / script object) that everything it
// registers through the API is attributed to.
struct Part {
    enum Kind { Pak, Native, Script } kind;
    std::string file;              // relative to the mod folder
    const void* owner = nullptr;
    script::Script* as = nullptr;
    void (*shutdown)() = nullptr;
    bool inlineHooks = false;      // cannot be unloaded at runtime
    std::string group;             // native: AngelScript config group of its registrations
};

struct Mod {
    std::string folder;            // ArkMods/<folder>
    std::string dir;               // full path
    bool present = true;           // folder still exists
    uint64_t stamp = 0;            // fingerprint of the folder's files (settings files left out)
    uint64_t loadedStamp = 0;      // fingerprint of what is loaded
    uint64_t failedStamp = 0;      // last version that failed to load (retried when it changes)
    bool manifestOk = false;
    std::string manifestError;
    manifest::Manifest man;
    std::string id;                // man.id, or the folder name while the manifest is broken
    std::string name;
    bool enabled = true;           // user's choice (mods.ini)
    bool loaded = false;
    bool restartNeeded = false;    // a change could not be applied live (inline hooks)
    std::string note;              // shown in the MODS panel
    std::string crashNote;         // switched off because it crashed the game last time
    int generation = 0;
    std::vector<Part> parts;
    Config cfg;
    std::map<std::string, Range> ranges;  // declared ranges of numeric settings (per load)

    bool Owns(const void* owner) const {
        if (!owner) return false;
        for (const Part& p : parts) if (p.owner == owner) return true;
        return false;
    }
    bool InlineHooks() const {
        for (const Part& p : parts) if (p.inlineHooks) return true;
        return false;
    }
};

std::recursive_mutex gMu;
std::vector<std::unique_ptr<Mod>> gMods;     // in folder order
std::vector<Mod*> gLoadOrder;                // loaded mods, in the order they were loaded
bool gSyncQueued = false;

Mod* ByFolder(const std::string& folder) {
    for (auto& m : gMods) if (m->folder == folder) return m.get();
    return nullptr;
}
Mod* ByOwner(const void* owner) {
    if (!owner) return nullptr;
    for (auto& m : gMods) if (m->loaded && m->Owns(owner)) return m.get();
    return nullptr;
}
Part* PartByOwner(const void* owner) {
    for (auto& m : gMods)
        for (Part& p : m->parts) if (p.owner == owner) return &p;
    return nullptr;
}

const void* OwnerOf(const void* addr) {
    Dl_info info{};
    return dladdr(addr, &info) ? info.dli_fbase : nullptr;
}

bool EndsWith(const std::string& s, const char* suf) {
    size_t n = strlen(suf);
    return s.size() > n && s.compare(s.size() - n, n, suf) == 0;
}

// ------------------------------------------------------------------ folder fingerprint
// Hash of (relative path, size, mtime) of every file in the folder. Settings (*.ini) and logs
// are left out: mods read and write them while running, which must not trigger a reload. So is
// the top-level lang/ folder: the i18n mod reads translations itself and applies them live.
void Fnv(uint64_t& h, const void* data, size_t n) {
    auto p = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x100000001b3ull;
}

void Walk(const std::string& dir, const std::string& rel, int depth, uint64_t& h, int& files) {
    if (depth > 6 || files > 2000) return;
    DIR* d = opendir(dir.c_str());
    if (!d) return;
    std::vector<std::string> names;
    while (dirent* e = readdir(d))
        if (e->d_name[0] != '.') names.push_back(e->d_name);
    closedir(d);
    std::sort(names.begin(), names.end());  // readdir order is not stable
    for (const std::string& n : names) {
        std::string full = dir + "/" + n, r = rel.empty() ? n : rel + "/" + n;
        struct stat st{};
        if (stat(full.c_str(), &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (rel.empty() && n == "lang") continue;
            Walk(full, r, depth + 1, h, files);
            continue;
        }
        if (EndsWith(n, ".ini") || EndsWith(n, ".log")) continue;
        ++files;
        Fnv(h, r.data(), r.size() + 1);
        int64_t meta[2] = {static_cast<int64_t>(st.st_size), static_cast<int64_t>(st.st_mtime)};
        Fnv(h, meta, sizeof meta);
    }
}

uint64_t Fingerprint(const std::string& dir) {
    uint64_t h = 0xcbf29ce484222325ull;
    int files = 0;
    Walk(dir, "", 0, h, files);
    return h | 1;  // never 0 (0 = "nothing loaded / failed")
}

// ------------------------------------------------------------------ mods.ini (enable state)
std::string EnablePath() { return gModsDir + "/mods.ini"; }

void SaveEnabled() {
    std::map<std::string, std::string> kv = ReadIni(EnablePath());
    for (auto it = kv.begin(); it != kv.end();)  // keys of single-file mods (before 1.0)
        it = EndsWith(it->first, ".so") || EndsWith(it->first, ".lua") ? kv.erase(it) : std::next(it);
    for (auto& m : gMods) kv[m->id] = m->enabled ? "1" : "0";
    if (FILE* f = fopen(EnablePath().c_str(), "w")) {
        fputs("# ArkModLoader: 1 = mod enabled, 0 = disabled (also switchable in the in-game MODS panel)\n", f);
        for (auto& [k, v] : kv) fprintf(f, "%s = %s\n", k.c_str(), v.c_str());
        fclose(f);
    }
}

// ------------------------------------------------------------------ services
struct ServiceEntry { const void* ptr; const void* owner; };
std::map<std::string, ServiceEntry> gServices;

void RemoveServices(const void* owner) {
    for (auto it = gServices.begin(); it != gServices.end();)
        it = it->second.owner == owner ? gServices.erase(it) : std::next(it);
}

// ------------------------------------------------------------------ API attribution
// Functions below are called from mod code; the caller's module identifies the mod.
#define CALLER_MOD() ByOwner(OwnerOf(__builtin_return_address(0)))

const char* ConfigLookup(Mod* m, const char* key, const std::string& def) {
    static const char* kEmpty = "";
    if (!m || !key) return kEmpty;
    Refresh(m->cfg);
    auto it = m->cfg.kv.find(key);
    if (it != m->cfg.kv.end()) return it->second.c_str();
    // Unknown key: append it with its default so the user can discover and edit it.
    if (FILE* f = fopen(m->cfg.path.c_str(), "a")) {
        if (m->cfg.size <= 0) fprintf(f, "# Settings for %s (edit while the game runs)\n", m->name.c_str());
        fprintf(f, "%s = %s\n", key, def.c_str());
        fclose(f);
    }
    m->cfg.lastCheck = -1;  // pick up the new file state next call
    return m->cfg.kv.emplace(key, def).first->second.c_str();
}

// Sets key = value in the mod's ini, keeping every other line (comments included).
void ConfigWrite(Mod* m, const std::string& key, const std::string& value) {
    std::vector<std::string> lines;
    bool replaced = false;
    if (FILE* f = fopen(m->cfg.path.c_str(), "r")) {
        char buf[1024];
        while (fgets(buf, sizeof buf, f)) {
            std::string l = buf;
            while (!l.empty() && (l.back() == '\n' || l.back() == '\r')) l.pop_back();
            std::string t = Trim(l);
            size_t eq = t.find('=');
            if (!replaced && !t.empty() && t[0] != '#' && t[0] != ';' && eq != std::string::npos && Trim(t.substr(0, eq)) == key) {
                l = key + " = " + value;
                replaced = true;
            }
            lines.push_back(l);
        }
        fclose(f);
    } else {
        lines.push_back("# Settings for " + m->name + " (edit while the game runs)");
    }
    if (!replaced) lines.push_back(key + " = " + value);
    if (FILE* f = fopen(m->cfg.path.c_str(), "w")) {
        for (const std::string& l : lines) fprintf(f, "%s\n", l.c_str());
        fclose(f);
    }
    if (!m->cfg.kv.count(key)) m->cfg.order.push_back(key);
    m->cfg.kv[key] = value;
    m->cfg.lastCheck = -1;
}

void DeclareRange(Mod* m, const std::string& key, float min, float max, float step) {
    if (!m || !(max >= min)) return;
    m->ranges[key] = Range{min, max, step > 0 ? step : 0};
}

__attribute__((noinline)) const char* ApiConfigString(const char* key, const char* def) {
    std::lock_guard<std::recursive_mutex> l(gMu);
    return ConfigLookup(CALLER_MOD(), key, def ? def : "");
}
__attribute__((noinline)) int ApiConfigInt(const char* key, int def) {
    std::lock_guard<std::recursive_mutex> l(gMu);
    const char* v = ConfigLookup(CALLER_MOD(), key, std::to_string(def));
    char* end;
    long r = strtol(v, &end, 10);
    return end != v ? int(r) : def;
}
__attribute__((noinline)) float ApiConfigFloat(const char* key, float def) {
    std::lock_guard<std::recursive_mutex> l(gMu);
    char buf[32];
    snprintf(buf, sizeof buf, "%g", def);
    const char* v = ConfigLookup(CALLER_MOD(), key, buf);
    char* end;
    float r = strtof(v, &end);
    return end != v ? r : def;
}
__attribute__((noinline)) void ApiUiToggle(const char* label, int* value) {
    ui::AddToggle(label, value, OwnerOf(__builtin_return_address(0)));
}

__attribute__((noinline)) void ApiConfigRange(const char* key, float min, float max, float step) {
    std::lock_guard<std::recursive_mutex> l(gMu);
    if (key) DeclareRange(CALLER_MOD(), key, min, max, step);
}

__attribute__((noinline)) void ApiConfigSet(const char* key, const char* value) {
    std::lock_guard<std::recursive_mutex> l(gMu);
    if (Mod* m = CALLER_MOD(); m && key) ConfigWrite(m, key, value ? value : "");
}

__attribute__((noinline)) int ApiUiWindow(const char* title) {
    return ui::NewWindow(title, OwnerOf(__builtin_return_address(0)));
}

__attribute__((noinline)) void ApiProvideService(const char* name, const void* service) {
    std::lock_guard<std::recursive_mutex> l(gMu);
    if (!name || !*name) return;
    const void* owner = OwnerOf(__builtin_return_address(0));
    auto it = gServices.find(name);
    if (it != gServices.end() && it->second.owner != owner && service) {
        LOGE("service \"%s\" is already provided by another mod", name);
        return;
    }
    if (service) gServices[name] = ServiceEntry{service, owner};
    else gServices.erase(name);
    LOG("service \"%s\" %s", name, service ? "provided" : "withdrawn");
}

__attribute__((noinline)) const char* ApiModDir() {
    std::lock_guard<std::recursive_mutex> l(gMu);
    Mod* m = CALLER_MOD();
    return m ? m->dir.c_str() : gModsDir.c_str();
}

void ApiLog(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    logx::WriteV(4, "mod", fmt, ap);
    va_end(ap);
}

UObject* U(::UObject* o) { return reinterpret_cast<UObject*>(o); }
::UObject* C(UObject* o) { return reinterpret_cast<::UObject*>(o); }

int CopyOut(const std::string& s, char* buf, int n) {
    if (!buf || n <= 0) return static_cast<int>(s.size());
    int len = std::min<int>(static_cast<int>(s.size()), n - 1);
    std::memcpy(buf, s.data(), len);
    buf[len] = 0;
    return len;
}

ArkModAPI MakeApi() {
    ArkModAPI a{};
    a.version = ARKMOD_API_VERSION;
    a.mods_dir = gModsDir.c_str();
    a.log = ApiLog;
    a.find_symbol = [](const char* n) { return engine::Sym(n); };
    a.find_object = [](const char* p) { return C(engine::FindObject(p)); };
    a.object_name = [](::UObject* o, char* b, int n) { return CopyOut(engine::Name(U(o)), b, n); };
    a.object_path = [](::UObject* o, char* b, int n) { return CopyOut(engine::Path(U(o)), b, n); };
    a.object_class = [](::UObject* o) { return o ? C(reinterpret_cast<UObject*>(U(o)->ClassPrivate)) : nullptr; };
    a.is_a = [](::UObject* o, ::UObject* c) { return engine::IsA(U(o), U(c)) ? 1 : 0; };
    a.for_each_object = [](::UObject* cls, ArkObjectVisitor cb, void* user) {
        auto& arr = engine::Objects()->ObjObjects;
        int visited = 0;
        for (int i = 0; i < arr.NumElements; ++i) {
            UObject* o = engine::LiveObject(arr.Objects[i]);
            if (!o || engine::IsCDO(o) || (cls && !engine::IsA(o, U(cls)))) continue;
            ++visited;
            if (!cb(C(o), user)) break;
        }
        return visited;
    };
    a.get_world = [] { return C(engine::World()); };
    a.property_offset = [](::UObject* s, const char* n) { return engine::PropertyOffset(U(s), n); };
    a.find_function = [](::UObject* s, const char* n) { return C(engine::FindField(U(s), n)); };
    a.params_size = [](::UObject* f) { return engine::ParamsSize(U(f)); };
    a.process_event = [](::UObject* o, ::UObject* f, void* p) { dispatch::CallOriginal(U(o), U(f), p); };
    a.hook_function = [](const char* p, ArkPreHook pre, ArkPostHook post, void* u) {
        return dispatch::AddHook(p, pre, post, u, OwnerOf(pre ? reinterpret_cast<void*>(pre) : reinterpret_cast<void*>(post)));
    };
    a.run_on_game_thread = [](ArkTask t, void* u) { dispatch::Post(t, u, OwnerOf(reinterpret_cast<void*>(t))); };
    a.on_tick = [](ArkTask t, void* u) { dispatch::AddTick(t, u, OwnerOf(reinterpret_cast<void*>(t))); };
    a.inline_hook = [](void* target, void* repl) -> void* {
        {
            std::lock_guard<std::recursive_mutex> l(gMu);
            if (Part* p = PartByOwner(OwnerOf(repl))) p->inlineHooks = true;
        }
        const char* err = "?";
        void* orig = hook::InlineHook(target, repl, &err);
        if (!orig) LOGE("inline_hook(%p) failed: %s", target, err);
        return orig;
    };
    a.make_text = [](const char* s, ArkText* out) {
        engine::FText t = engine::MakeText(s);
        std::memcpy(out, &t, sizeof t);
    };
    a.text_to_utf8 = [](const ArkText* t, char* b, int n) {
        return CopyOut(engine::TextToUtf8(*reinterpret_cast<const engine::FText*>(t)), b, n);
    };
    a.exec_command = [](const char* cmd) { return engine::ExecCommand(cmd) ? 1 : 0; };
    // v2
    a.config_string = ApiConfigString;
    a.config_int = ApiConfigInt;
    a.config_float = ApiConfigFloat;
    a.ui_toggle = ApiUiToggle;
    a.on_draw = [](ArkDrawFn fn, void* u) { ui::AddDraw(fn, u, OwnerOf(reinterpret_cast<void*>(fn))); };
    a.draw_rect = ui::DrawRect;
    a.draw_text = ui::DrawText;
    a.on_touch = [](ArkTouchFn fn, void* u) { ui::AddTouch(fn, u, OwnerOf(reinterpret_cast<void*>(fn))); };
    // v3
    a.ui_window = ApiUiWindow;
    a.config_range = ApiConfigRange;
    a.config_set = ApiConfigSet;
    a.on_new_object = [](::UObject* cls, ArkObjectFn fn, void* u) {
        events::OnNewObject(U(cls), reinterpret_cast<events::NewObjectFn>(fn), u, OwnerOf(reinterpret_cast<void*>(fn)));
    };
    a.load_object = [](const char* path) { return C(engine::LoadObject(path)); };
    a.spawn_actor = [](::UObject* cls, float x, float y, float z, float yaw) {
        return C(engine::SpawnActor(U(cls), x, y, z, yaw));
    };
    a.ui_label = ui::AddLabel;
    a.ui_button = ui::AddButton;
    a.ui_check = ui::AddCheck;
    a.ui_number = ui::AddNumber;
    a.ui_set_text = ui::SetText;
    a.ui_show = ui::ShowWindow;
    a.ui_visible = [](int w) { return ui::WindowVisible(w) ? 1 : 0; };
    // v4
    a.mod_dir = ApiModDir;
    a.script_engine = []() -> void* { return script::Init() ? script::Engine() : nullptr; };
    a.provide_service = ApiProvideService;
    a.get_service = [](const char* name) { return Service(name); };
    return a;
}

ArkModAPI gApi;

// ------------------------------------------------------------------ lifecycle (game thread)
bool CopyFile(const std::string& from, const std::string& to) {
    FILE* in = fopen(from.c_str(), "rb");
    if (!in) return false;
    FILE* out = fopen(to.c_str(), "wb");
    if (!out) { fclose(in); return false; }
    char buf[64 * 1024];
    size_t n;
    bool ok = true;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) ok &= fwrite(buf, 1, n, out) == n;
    fclose(in);
    ok &= fclose(out) == 0;
    chmod(to.c_str(), 0700);
    return ok;
}

void DropRegistrations(const void* owner) {
    dispatch::RemoveOwner(owner);
    ui::RemoveOwner(owner);
    events::RemoveOwner(owner);
    std::lock_guard<std::recursive_mutex> l(gMu);
    RemoveServices(owner);
}

// Undoes the mod's parts (newest first). Returns false if one of them cannot be unloaded live.
bool UnloadParts(Mod& m) {
    if (m.InlineHooks()) return false;
    for (auto it = m.parts.rbegin(); it != m.parts.rend(); ++it) {
        Part& p = *it;
        if (p.kind == Part::Pak) {
            // Objects already loaded from it stay in memory; new loads no longer see its files.
            if (!pak::Unmount(m.dir + "/" + p.file, m.id)) LOGE("  %s: unmounting %s failed", m.id.c_str(), p.file.c_str());
        } else if (p.kind == Part::Script) {
            script::Unload(p.as);     // runs OnUnload(), drops registrations, discards the module
        } else {
            if (p.shutdown) p.shutdown();
            DropRegistrations(p.owner);
            if (asIScriptEngine* se = script::Engine(); se && !p.group.empty()) {
                int r = se->RemoveConfigGroup(p.group.c_str());
                if (r < 0 && r != asINVALID_ARG) LOGE("  %s: script registrations still in use (%d)", p.file.c_str(), r);
            }
            // The library stays mapped (no dlclose): a callback might still be on another
            // thread's stack. The next load uses a fresh copy, so this only costs memory.
        }
    }
    m.parts.clear();
    return true;
}

bool LoadNative(Mod& m, const std::string& rel, std::string* err) {
    std::string src = m.dir + "/" + rel;
    // Copy to app-private storage (no exec from /sdcard) under a new name per load, so a changed
    // file is really loaded again instead of returning the cached handle. The counter is
    // process-wide: a cache path must never be reused while an older copy (never dlclose'd) is
    // still mapped, or we would overwrite live code.
    static int sCopies = 0;
    std::string base = rel.substr(rel.rfind('/') + 1);
    std::string dst = gCacheDir + "/" + m.id + "." + std::to_string(++sCopies) + "." + base;
    if (!CopyFile(src, dst)) { *err = rel + ": cannot read the file"; return false; }
    void* h = dlopen(dst.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!h) { *err = rel + ": " + dlerror(); return false; }
    auto init = reinterpret_cast<int (*)(const ArkModAPI*)>(dlsym(h, "ArkMod_Init"));
    Part p{Part::Native, rel};
    p.shutdown = reinterpret_cast<void (*)()>(dlsym(h, "ArkMod_Shutdown"));
    Dl_info info{};
    void* any = init ? reinterpret_cast<void*>(init) : dlsym(h, "ArkMod_Name");
    // A library without ArkMod_Init is a plain helper (loaded for other libraries of the mod).
    p.owner = any && dladdr(any, &info) ? info.dli_fbase : h;
    if (info.dli_fbase) crash::RegisterModule(m.id.c_str(), dst.c_str(), info.dli_fbase);
    p.group = m.id + "/" + rel;
    m.parts.push_back(p);  // before Init, so config/toggle calls made from Init resolve to this mod
    if (!init) {
        LOG("  %s: library loaded (no ArkMod_Init)", rel.c_str());
        return true;
    }
    // Script registrations made by the library go into its own config group (removed on unload).
    asIScriptEngine* se = script::Init() ? script::Engine() : nullptr;
    if (se) se->BeginConfigGroup(p.group.c_str());
    int rc = init(&gApi);
    if (se) se->EndConfigGroup();
    if (rc != 0) {
        *err = rel + ": ArkMod_Init returned " + std::to_string(rc);
        return false;
    }
    return true;
}


bool LoadScript(Mod& m, const std::string& rel, std::string* err) {
    script::Host host;
    host.modId = m.id;
    host.modDir = m.dir;
    Mod* mp = &m;
    host.config = [mp](const std::string& key, const std::string& def) {
        std::lock_guard<std::recursive_mutex> l(gMu);
        return std::string(ConfigLookup(mp, key.c_str(), def));
    };
    host.save = [mp](const std::string& key, const std::string& value) {
        std::lock_guard<std::recursive_mutex> l(gMu);
        ConfigWrite(mp, key, value);
    };
    host.range = [mp](const std::string& key, float mn, float mx, float step) {
        std::lock_guard<std::recursive_mutex> l(gMu);
        DeclareRange(mp, key, mn, mx, step);
    };
    Part p{Part::Script, rel};
    m.parts.push_back(p);  // before running OnLoad(), so its registrations resolve to this mod
    std::string e;
    script::Script* s = script::Load(m.dir + "/" + rel, host, &e);
    if (!s) {
        m.parts.pop_back();
        *err = rel + ": " + e;
        return false;
    }
    m.parts.back().as = s;
    m.parts.back().owner = s;
    return true;
}

bool Load(Mod& m) {
    ++m.generation;
    m.note.clear();
    m.ranges.clear();
    m.parts.clear();
    m.loaded = true;  // registrations made while loading must resolve to this mod
    std::string err;
    bool ok = true;
    for (const manifest::Pak& p : m.man.paks) {
        std::string e;
        if (!(ok = pak::Mount(m.dir + "/" + p.file, m.id, pak::kModBase + p.order, p.mount, &e))) {
            err = p.file + ": " + e;
            break;
        }
        m.parts.push_back(Part{Part::Pak, p.file});
        LOG("  mounted %s (order %d%s%s)", p.file.c_str(), pak::kModBase + p.order, p.mount.empty() ? "" : ", at ",
            p.mount.c_str());
    }
    if (ok)
        for (const std::string& lib : m.man.native)
            if (!(ok = LoadNative(m, lib, &err))) break;
    if (ok && !m.man.script.empty()) {
        ok = LoadScript(m, m.man.script, &err);
    }
    if (!ok) {
        LOGE("mod '%s' failed to load: %s", m.id.c_str(), err.c_str());
        m.failedStamp = m.stamp;
        m.note = "failed to load - see loader.log";
        if (!UnloadParts(m)) {  // stays half-loaded until the game restarts
            LOGE("  '%s' used inline hooks before failing: restart the game", m.id.c_str());
            m.loadedStamp = m.stamp;
            m.restartNeeded = true;
            gLoadOrder.push_back(&m);
            return false;
        }
        m.loaded = false;
        return false;
    }
    m.loadedStamp = m.stamp;
    m.failedStamp = 0;
    gLoadOrder.push_back(&m);
    LOG("loaded '%s' %s (%s/, gen %d)%s", m.name.c_str(), m.man.version.c_str(), m.folder.c_str(), m.generation,
        m.InlineHooks() ? " [uses inline hooks: restart needed to unload]" : "");
    return true;
}

// Returns false if the mod cannot be unloaded at runtime.
bool Unload(Mod& m) {
    if (!m.loaded) return true;
    if (!UnloadParts(m)) return false;
    m.loaded = false;
    m.loadedStamp = 0;
    gLoadOrder.erase(std::remove(gLoadOrder.begin(), gLoadOrder.end(), &m), gLoadOrder.end());
    LOG("unloaded '%s'", m.name.c_str());
    return true;
}

// ------------------------------------------------------------------ resolution
// Decides which mods should run and in which order, then unloads / loads to get there.
// Runs on the game thread whenever something changed.

struct Plan {
    std::vector<Mod*> order;                  // mods that should be loaded, dependencies first
    std::map<Mod*, std::string> blocked;      // why a mod does not run
};

Plan Resolve() {
    Plan plan;
    std::map<std::string, Mod*> byId;  // candidates that may still run
    for (auto& up : gMods) {
        Mod* m = up.get();
        if (!m->present) continue;
        if (!m->manifestOk) { plan.blocked[m] = "bad mod.json - see loader.log"; continue; }
        if (crash::SafeMode() && m->id.compare(0, 6, "arkml.") != 0) {
            plan.blocked[m] = "safe mode (2 crashes at start) - restart to retry";
            continue;
        }
        if (!m->enabled) { plan.blocked[m] = m->crashNote; continue; }
        if (byId.count(m->id)) { plan.blocked[m] = "duplicate id (also in " + byId[m->id]->folder + "/)"; continue; }
        if (!m->man.loader.empty() && !manifest::Satisfies(gLoaderVersion, m->man.loader)) {
            plan.blocked[m] = "needs loader " + m->man.loader;
            continue;
        }
        if (m->failedStamp && m->failedStamp == m->stamp && !m->loaded) {
            plan.blocked[m] = "failed to load - see loader.log";
            continue;
        }
        byId[m->id] = m;
    }
    auto installed = [&](const std::string& id) {
        for (auto& up : gMods) if (up->present && up->id == id) return true;
        return false;
    };
    // Drops candidates whose required dependencies are not candidates (any more), until stable.
    auto dropUnmet = [&] {
        for (bool changed = true; changed;) {
            changed = false;
            for (auto it = byId.begin(); it != byId.end();) {
                Mod* m = it->second;
                std::string why;
                for (const manifest::Dependency& d : m->man.deps) {
                    auto dep = byId.find(d.id);
                    if (dep == byId.end()) {
                        if (d.optional) continue;
                        why = installed(d.id) ? "needs " + d.id + " (it is not loaded)" : "needs " + d.id + " " + d.range;
                        break;
                    }
                    if (!manifest::Satisfies(dep->second->man.ver, d.range)) {
                        why = "needs " + d.id + " " + d.range + " (found " + dep->second->man.version + ")";
                        break;
                    }
                }
                if (why.empty()) { ++it; continue; }
                plan.blocked[m] = why;
                it = byId.erase(it);
                changed = true;
            }
        }
    };
    auto folderIndex = [&](Mod* m) {
        for (size_t i = 0; i < gMods.size(); ++i) if (gMods[i].get() == m) return i;
        return gMods.size();
    };
    while (true) {
        dropUnmet();
        // Ordering edges between candidates: a -> b means a loads before b.
        std::map<Mod*, std::set<Mod*>> next;
        std::map<Mod*, int> indeg;
        for (auto& [id, m] : byId) indeg[m];
        auto edge = [&](Mod* a, Mod* b) {
            if (a != b && next[a].insert(b).second) ++indeg[b];
        };
        for (auto& [id, m] : byId) {
            for (const manifest::Dependency& d : m->man.deps)
                if (byId.count(d.id)) edge(byId[d.id], m);
            for (const std::string& x : m->man.loadAfter)
                if (byId.count(x)) edge(byId[x], m);
            for (const std::string& x : m->man.loadBefore)
                if (byId.count(x)) edge(m, byId[x]);
        }
        // Kahn's algorithm; ties broken by folder order, so the result is stable.
        std::vector<Mod*> ready, order;
        for (auto& [m, d] : indeg) if (d == 0) ready.push_back(m);
        while (!ready.empty()) {
            auto best = std::min_element(ready.begin(), ready.end(),
                                         [&](Mod* a, Mod* b) { return folderIndex(a) < folderIndex(b); });
            Mod* m = *best;
            ready.erase(best);
            order.push_back(m);
            for (Mod* b : next[m])
                if (--indeg[b] == 0) ready.push_back(b);
        }
        if (order.size() == byId.size()) { plan.order = order; break; }
        // Some mods are on a cycle (or wait for one). Block exactly the ones on a cycle, then
        // try again: the ones that only waited are ordered next round (or lose a dependency).
        std::set<Mod*> left;
        for (auto& [m, d] : indeg) if (d > 0) left.insert(m);
        std::map<Mod*, std::set<Mod*>> reach;  // within the leftover mods
        for (Mod* v : left) {
            std::vector<Mod*> stack(next[v].begin(), next[v].end());
            while (!stack.empty()) {
                Mod* x = stack.back();
                stack.pop_back();
                if (!left.count(x) || !reach[v].insert(x).second) continue;
                for (Mod* y : next[x]) stack.push_back(y);
            }
        }
        std::vector<std::pair<Mod*, std::string>> cyclic;
        for (Mod* v : left) {
            if (!reach[v].count(v)) continue;
            std::string names;  // the mods on v's cycle(s), in folder order
            for (auto& up : gMods) {
                Mod* x = up.get();
                if (reach[v].count(x) && reach[x].count(v)) names += (names.empty() ? "" : ", ") + x->id;
            }
            cyclic.push_back({v, names});
        }
        for (auto& [m, names] : cyclic) {
            plan.blocked[m] = "load order cycle: " + names + " (dependencies / load_after / load_before)";
            byId.erase(m->id);
        }
    }
    return plan;
}

bool DependsOn(Mod* m, Mod* dep) {
    for (const manifest::Dependency& d : m->man.deps)
        if (d.id == dep->id) return true;
    return false;
}

void Sync() {
    Plan plan = Resolve();
    std::set<Mod*> want(plan.order.begin(), plan.order.end());

    // 1. What has to go: loaded mods that should not run or whose files changed, plus every
    //    loaded mod that depends on one of those (it is reloaded against the new version).
    std::set<Mod*> drop;
    for (Mod* m : gLoadOrder)
        if (!want.count(m) || m->loadedStamp != m->stamp) drop.insert(m);
    for (bool changed = true; changed;) {
        changed = false;
        for (Mod* m : gLoadOrder)
            if (!drop.count(m))
                for (Mod* d : drop)
                    if (DependsOn(m, d)) { drop.insert(m); changed = true; break; }
    }
    std::vector<Mod*> loaded = gLoadOrder;
    for (auto it = loaded.rbegin(); it != loaded.rend(); ++it) {  // dependents first
        Mod* m = *it;
        if (!drop.count(m)) continue;
        bool changedFiles = m->loadedStamp != m->stamp && want.count(m);
        if (changedFiles) LOG("reloading '%s' (files changed)", m->name.c_str());
        if (!Unload(*m)) {
            m->restartNeeded = true;
            m->loadedStamp = m->stamp;  // don't retry every sync
            LOG("'%s' uses inline hooks: restart the game to apply the change", m->name.c_str());
        }
    }

    // 2. Load what should run, dependencies first.
    for (Mod* m : plan.order) {
        if (m->loaded) continue;
        bool depsOk = true;
        for (const manifest::Dependency& d : m->man.deps) {
            if (d.optional) continue;
            auto dep = std::find_if(gLoadOrder.begin(), gLoadOrder.end(), [&](Mod* x) { return x->id == d.id; });
            if (dep == gLoadOrder.end()) { depsOk = false; m->note = "needs " + d.id + " (failed to load)"; break; }
        }
        if (depsOk) Load(*m);
    }

    // 3. Notes for the panel.
    for (auto& up : gMods) {
        Mod* m = up.get();
        auto b = plan.blocked.find(m);
        if (m->restartNeeded) m->note = "restart the game to apply";
        else if (b != plan.blocked.end()) {
            if (m->note != b->second && !b->second.empty())
                LOG("'%s' (%s/) not loaded: %s", m->id.c_str(), m->folder.c_str(), b->second.c_str());
            m->note = b->second;
        } else if (m->loaded) m->note = m->crashNote;  // a warning, or nothing
    }
    // Pak copies are kept only for mods that have them mounted.
    std::set<std::string> paks;
    for (Mod* m : gLoadOrder)
        for (const Part& p : m->parts)
            if (p.kind == Part::Pak) paks.insert(m->id);
    pak::Prune(paks);
    // Mods whose folder is gone and that are unloaded can be forgotten.
    gMods.erase(std::remove_if(gMods.begin(), gMods.end(), [](auto& m) { return !m->present && !m->loaded; }),
                gMods.end());
}

void RunSync(void*) {
    if (script::AnyBusy()) {  // reached from inside a script callback: try again later
        dispatch::Post(RunSync, nullptr, nullptr);
        return;
    }
    std::lock_guard<std::recursive_mutex> l(gMu);
    gSyncQueued = false;
    Sync();
}

void QueueSync() {
    if (gSyncQueued) return;
    gSyncQueued = true;
    dispatch::Post(RunSync, nullptr, nullptr);
}

}  // namespace

void Setup(const std::string& modsDir, const std::string& cacheDir, const char* loaderVersion) {
    gModsDir = modsDir;
    gCacheDir = cacheDir;
    pak::Setup(cacheDir.substr(0, cacheDir.rfind('/')));  // the app's files folder
    manifest::ParseVersion(loaderVersion, &gLoaderVersion);
    mkdir(cacheDir.c_str(), 0700);
    // Copies from previous runs are not mapped in this process: safe to delete.
    if (DIR* d = opendir(cacheDir.c_str())) {
        while (dirent* e = readdir(d))
            if (e->d_name[0] != '.') unlink((cacheDir + "/" + e->d_name).c_str());
        closedir(d);
    }
    gApi = MakeApi();
}

void Scan() {
    // Folders with a mod.json; old single-file mods (.so / .lua directly in ArkMods) are reported once.
    std::vector<std::string> folders;
    static std::set<std::string> sWarnedLoose;
    if (DIR* d = opendir(gModsDir.c_str())) {
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n[0] == '.') continue;
            std::string full = gModsDir + "/" + n;
            struct stat st{};
            if (stat(full.c_str(), &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) {
                if (access((full + "/mod.json").c_str(), F_OK) == 0) folders.push_back(n);
            } else if ((EndsWith(n, ".so") || EndsWith(n, ".lua")) && sWarnedLoose.insert(n).second) {
                LOG("%s ignored: mods are folders with a mod.json now (see mods/MANIFEST.md)", n.c_str());
            }
        }
        closedir(d);
    }
    std::sort(folders.begin(), folders.end());
    std::map<std::string, uint64_t> stamps;
    for (const std::string& f : folders) stamps[f] = Fingerprint(gModsDir + "/" + f);
    std::map<std::string, std::string> enabledIni = ReadIni(EnablePath());

    std::lock_guard<std::recursive_mutex> l(gMu);
    bool changed = false, newMods = false;
    for (const std::string& folder : folders) {
        Mod* m = ByFolder(folder);
        uint64_t stamp = stamps[folder];
        if (m && m->present && m->stamp == stamp) continue;
        bool isNew = !m;
        if (!m) {
            auto nm = std::make_unique<Mod>();
            nm->folder = folder;
            nm->dir = gModsDir + "/" + folder;
            m = nm.get();
            gMods.push_back(std::move(nm));
            std::sort(gMods.begin(), gMods.end(), [](auto& a, auto& b) { return a->folder < b->folder; });
            newMods = true;
        }
        m->present = true;
        m->stamp = stamp;
        changed = true;
        std::string err;
        manifest::Manifest man;
        m->manifestOk = manifest::Load(m->dir, &man, &err);
        if (!m->manifestOk) {
            if (m->manifestError != err) LOGE("%s/: %s", folder.c_str(), err.c_str());
            m->manifestError = err;
            if (!m->loaded) m->id = folder, m->name = folder;
            continue;
        }
        m->manifestError.clear();
        for (const std::string& w : man.warnings) LOG("%s/mod.json: %s", folder.c_str(), w.c_str());
        // A running mod keeps its parts; the new manifest is used by the reload Sync() does
        // (the stamp differs from the loaded one).
        m->man = man;
        m->id = man.id;
        m->name = man.name;
        m->cfg.path = m->dir + "/config.ini";
        // Before 1.0 settings lived in ArkMods/<id>.ini: move them into the mod folder once.
        std::string old = gModsDir + "/" + m->id + ".ini";
        if (access(m->cfg.path.c_str(), F_OK) != 0 && access(old.c_str(), F_OK) == 0) {
            if (rename(old.c_str(), m->cfg.path.c_str()) == 0) LOG("moved %s.ini into %s/config.ini", m->id.c_str(), folder.c_str());
            else LOGE("could not move %s.ini into %s/: %s", m->id.c_str(), folder.c_str(), strerror(errno));
        }
        if (isNew) {
            // Saved choice; before 1.0 it was keyed by file name (libfoo.so / foo.lua).
            for (const std::string& key : {m->id, "lib" + m->id + ".so", m->id + ".lua"}) {
                auto it = enabledIni.find(key);
                if (it != enabledIni.end()) { m->enabled = it->second != "0"; break; }
            }
            // It crashed the game last time: a warning in the MODS menu, the player decides. Only a
            // mod that crashed the game at start twice in a row is switched off (else the game never
            // gets to the menu). System mods (arkml.*) stay: without them there is no menu at all.
            if (m->id == crash::BlamedMod() && m->enabled) {
                bool off = crash::BlamedAtStartTwice() && m->id.compare(0, 6, "arkml.") != 0;
                if (off) m->enabled = false;
                m->crashNote = off ? "turned off: crashed the game at start twice"
                                   : "crashed the game last time (ArkMods/crashes)";
                LOGE("'%s' crashed the game last time (%s)%s", m->id.c_str(), crash::LastReport().c_str(),
                     off ? ", at start twice in a row: turned off" : "");
            }
        }
        LOG("found %s %s (%s/)%s", m->id.c_str(), man.version.c_str(), folder.c_str(), m->enabled ? "" : " [disabled]");
    }
    for (auto& m : gMods)
        if (m->present && !stamps.count(m->folder)) {
            m->present = false;
            changed = true;
            LOG("%s/ removed", m->folder.c_str());
        }
    if (newMods) SaveEnabled();
    if (changed) QueueSync();
}

void SetEnabled(const std::string& id, bool enabled) {
    std::lock_guard<std::recursive_mutex> l(gMu);
    bool found = false;
    for (auto& m : gMods)
        if (m->id == id) {
            found = true;
            m->enabled = enabled;
            m->crashNote.clear();  // the player has seen the warning and decided
            if (enabled) m->restartNeeded = false;
        }
    if (!found) return;
    SaveEnabled();
    LOG("mod '%s' %s by user", id.c_str(), enabled ? "enabled" : "disabled");
    Sync();
}

const std::string& Dir() { return gModsDir; }

// ------------------------------------------------------------------ the "loader" service
namespace {

struct ModSnapshot {
    std::string id, name, version, note, description, authors, dir, icon;
    std::vector<const void*> owners;
};
std::vector<ModSnapshot> gSnap;
std::vector<std::pair<std::string, std::string>> gSettingsSnap;

int SvcMods(ArkModInfo* out, int max) {
    std::lock_guard<std::recursive_mutex> l(gMu);
    gSnap.clear();
    std::vector<ArkModInfo> infos;
    for (auto& m : gMods) {
        if (!m->present && !m->loaded) continue;
        int errors = 0;
        for (const Part& p : m->parts) {
            if (p.kind == Part::Script) errors += script::ErrorCount(p.as);
        }
        std::string note = m->note;
        if (note.empty() && errors > 0) note = "script errors - see loader.log";
        bool settings = false;
        if (m->loaded) {
            Refresh(m->cfg);
            for (const std::string& k : m->cfg.order) settings |= UserSetting(k);
        }
        ModSnapshot snap{m->id, m->name, m->man.version, note, m->man.description, "", m->dir, ""};
        for (const std::string& a : m->man.authors) snap.authors += (snap.authors.empty() ? "" : ", ") + a;
        std::string icon = m->dir + "/" + (m->man.icon.empty() ? "icon.png" : m->man.icon);
        if (access(icon.c_str(), R_OK) == 0) snap.icon = icon;
        for (const Part& p : m->parts)
            if (p.owner) snap.owners.push_back(p.owner);
        gSnap.push_back(std::move(snap));
        ArkModInfo info{};
        info.enabled = m->enabled;
        info.loaded = m->loaded;
        info.errors = errors;
        info.has_settings = settings;
        infos.push_back(info);
    }
    int n = int(infos.size());
    for (int i = 0; i < n && i < max; ++i) {
        ArkModInfo r = infos[i];
        ModSnapshot& sn = gSnap[i];
        r.id = sn.id.c_str();
        r.name = sn.name.c_str();
        r.version = sn.version.c_str();
        r.note = sn.note.c_str();
        r.owners = sn.owners.data();
        r.owner_count = int(sn.owners.size());
        r.description = sn.description.c_str();
        r.authors = sn.authors.c_str();
        r.dir = sn.dir.c_str();
        r.icon = sn.icon.c_str();
        out[i] = r;
    }
    return n;
}

void SvcSetEnabled(const char* id, int enabled) { if (id) SetEnabled(id, enabled != 0); }

int SvcSettings(const void* owner, ArkSettingInfo* out, int max) {
    std::lock_guard<std::recursive_mutex> l(gMu);
    gSettingsSnap.clear();
    Mod* m = ByOwner(owner);
    if (!m) return 0;
    Refresh(m->cfg);
    std::vector<ArkSettingInfo> rows;
    for (const std::string& k : m->cfg.order) {
        if (!UserSetting(k)) continue;
        gSettingsSnap.push_back({k, m->cfg.kv[k]});
        auto r = m->ranges.find(k);
        ArkSettingInfo si{nullptr, nullptr, r != m->ranges.end(), 0, 0, 0};
        if (si.ranged) si.min = r->second.min, si.max = r->second.max, si.step = r->second.step;
        rows.push_back(si);
    }
    int n = int(rows.size());
    for (int i = 0; i < n && i < max; ++i) {
        rows[i].key = gSettingsSnap[i].first.c_str();
        rows[i].value = gSettingsSnap[i].second.c_str();
        out[i] = rows[i];
    }
    return n;
}

void SvcSaveSetting(const void* owner, const char* key, const char* value) {
    std::lock_guard<std::recursive_mutex> l(gMu);
    if (Mod* m = ByOwner(owner); m && key) ConfigWrite(m, key, value ? value : "");
}

void SvcRestoreToggle(const void* owner, const char* label, int* value) {
    std::lock_guard<std::recursive_mutex> l(gMu);
    Mod* m = ByOwner(owner);
    if (!m || !value || !label) return;
    Refresh(m->cfg);
    auto it = m->cfg.kv.find(std::string("toggle.") + label);
    if (it != m->cfg.kv.end()) *value = (it->second == "1" || it->second == "true" || it->second == "on") ? 1 : 0;
}

void SvcSaveToggle(const void* owner, const char* label, int value) {
    std::lock_guard<std::recursive_mutex> l(gMu);
    if (Mod* m = ByOwner(owner); m && label) ConfigWrite(m, std::string("toggle.") + label, value ? "1" : "0");
}

int SvcBusy() { return script::AnyBusy(); }
int SvcDumpSdk(const char* filter) {
    sdk::Result r = sdk::Dump(gModsDir + "/sdk", filter ? filter : "");
    if (!r.ok) LOGE("sdk dump failed: %s", r.error.c_str());
    if (r.ok) script::WritePredefined(gModsDir + "/sdk");
    return r.ok;
}
// Language of mod texts: owned by the "arkml.i18n" mod (English without it).
const char* SvcLang() {
    auto* s = static_cast<const ArkI18nService*>(Service("arkml.i18n"));
    return s && s->version >= 1 ? s->lang() : "en";
}
void SvcRescan() { Scan(); }
int SvcRemoveMod(const char* id) {
    std::lock_guard<std::recursive_mutex> l(gMu);
    Mod* m = nullptr;
    for (auto& x : gMods) if (x->present && x->id == (id ? id : "")) m = x.get();
    if (!m) return 0;
    std::string trash = gModsDir + "/.trash";
    mkdir(trash.c_str(), 0770);
    std::string dst = trash + "/" + m->folder + "." + std::to_string(time(nullptr));
    if (rename(m->dir.c_str(), dst.c_str()) != 0) {
        LOGE("could not move %s/ to .trash: %s", m->folder.c_str(), strerror(errno));
        return 0;
    }
    LOG("'%s' moved to .trash/%s by user", m->id.c_str(), dst.substr(trash.size() + 1).c_str());
    Scan();  // sees the folder gone: unloads it
    return 1;
}

const ArkLoaderService kLoaderService = {
    ARKML_LOADER_SERVICE_VERSION, SvcMods, SvcSetEnabled, SvcSettings, SvcSaveSetting, SvcRestoreToggle,
    SvcSaveToggle, SvcBusy, SvcDumpSdk, script::CurrentOwner, script::CallExternal, SvcLang, SvcRescan, SvcRemoveMod};

}  // namespace

const void* Service(const char* name) {
    if (!name) return nullptr;
    if (!strcmp(name, "loader")) return &kLoaderService;
    std::lock_guard<std::recursive_mutex> l(gMu);
    auto it = gServices.find(name);
    return it == gServices.end() ? nullptr : it->second.ptr;
}

}  // namespace mods
