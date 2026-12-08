// Graphics: the engine's console variables behind a window (MODS -> Graphics -> OPEN >).
// Presets from POTATO to ULTRA, or every setting by hand; anything left alone keeps the game's own
// value. Choices are saved in graphics/config.ini and applied again at start. A value the game
// overwrites (its own settings menu, a map load) is set again; switching the mod off puts every
// game value back.
#include <arkmod.h>
#include <arkml_services.h>
#include <dlfcn.h>
#include <time.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "cvar.h"

namespace {

const ArkModAPI* api;
const ArkUiService* gUi;
int gWin;

double Now() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

// ------------------------------------------------------------------ settings
struct Setting {
    const char* var;
    const char* label;
    int tab;                 // 0 QUALITY, 1 EFFECTS, 2 FPS
    enum Kind { Slider, Choice, Check } kind;
    float min, max, step;    // slider
    const char* options;     // choice: "Low|High"
    const char* values;      // choice: "0|1" (same count)
    // state
    cvar::Var* cv = nullptr;
    bool custom = false;     // set by the user / a preset (else the game's value)
    float value = 0;         // slider
    int index = 0;           // choice
    int on = 0;              // check
    bool saved = false;      // the game's value is in `original` (we changed the variable)
    float original = 0;
    double dirtyAt = -1;     // apply after a short pause (sliders are dragged)
    bool warned = false;
    int label_id = 0;
    std::vector<float> vals;
};

Setting gSettings[] = {
    {"r.ScreenPercentage", "RENDER RESOLUTION %", 0, Setting::Slider, 30, 150, 5},
    {"r.ViewDistanceScale", "VIEW DISTANCE", 0, Setting::Slider, 0.2f, 3, 0.1f},
    {"r.StaticMeshLODDistanceScale", "MESH DETAIL", 0, Setting::Choice, 0, 0, 0, "Low|Normal|High|Ultra", "2|1|0.6|0.3"},
    {"r.SkeletalMeshLODBias", "CREATURE DETAIL", 0, Setting::Choice, 0, 0, 0, "Low|Normal|High", "2|1|0"},
    {"grass.DensityScale", "GRASS", 0, Setting::Slider, 0, 2, 0.1f},
    {"foliage.DensityScale", "TREES AND BUSHES", 0, Setting::Slider, 0.1f, 2, 0.1f},
    {"r.ShadowQuality", "SHADOWS", 0, Setting::Choice, 0, 0, 0, "Off|Low|Medium|High|Very high|Max", "0|1|2|3|4|5"},
    {"r.Shadow.MaxResolution", "SHADOW RESOLUTION", 0, Setting::Choice, 0, 0, 0, "512|1024|2048|4096", "512|1024|2048|4096"},
    {"r.Shadow.DistanceScale", "SHADOW DISTANCE", 0, Setting::Slider, 0.3f, 3, 0.1f},
    {"r.Shadow.CSM.MaxCascades", "SHADOW CASCADES", 0, Setting::Choice, 0, 0, 0, "1|2|3|4", "1|2|3|4"},
    {"r.MaxAnisotropy", "TEXTURE FILTERING", 1, Setting::Choice, 0, 0, 0, "Off|2x|4x|8x|16x", "1|2|4|8|16"},
    {"r.MipMapLODBias", "TEXTURE SHARPNESS", 1, Setting::Choice, 0, 0, 0, "Soft|Normal|Sharp", "1|0|-1"},
    {"r.Streaming.PoolSize", "TEXTURE MEMORY MB", 1, Setting::Choice, 0, 0, 0, "256|512|768|1024", "256|512|768|1024"},
    {"r.DetailMode", "SMALL DETAILS", 1, Setting::Choice, 0, 0, 0, "Low|Medium|High", "0|1|2"},
    {"r.BloomQuality", "BLOOM", 1, Setting::Choice, 0, 0, 0, "Off|Low|Medium|High|Max", "0|1|2|3|5"},
    {"r.Tonemapper.Sharpen", "SHARPEN", 1, Setting::Slider, 0, 2, 0.1f},
    {"r.Fog", "FOG", 1, Setting::Check},
    {"r.EmitterSpawnRateScale", "PARTICLES", 1, Setting::Slider, 0.1f, 2, 0.1f},
    {"t.MaxFPS", "FPS LIMIT", 2, Setting::Choice, 0, 0, 0, "None|30|45|60|90|120", "0|30|45|60|90|120"},
    {"r.VSync", "VSYNC", 2, Setting::Check},
};

// Presets: "var=value" pairs; settings not named keep the game's value.
struct Preset { const char* name; const char* values; };
const Preset kPresets[] = {
    {"Custom", nullptr},
    {"Game", ""},
    {"Potato", "r.ScreenPercentage=50 r.ViewDistanceScale=0.4 r.StaticMeshLODDistanceScale=2 r.SkeletalMeshLODBias=2 "
               "grass.DensityScale=0 foliage.DensityScale=0.3 r.ShadowQuality=0 r.MaxAnisotropy=1 r.DetailMode=0 "
               "r.BloomQuality=0 r.EmitterSpawnRateScale=0.5"},
    {"Performance", "r.ScreenPercentage=60 r.ViewDistanceScale=0.5 r.StaticMeshLODDistanceScale=1 grass.DensityScale=0.2 "
                    "foliage.DensityScale=0.3 r.ShadowQuality=1 r.Shadow.MaxResolution=512 r.MaxAnisotropy=2 "
                    "r.DetailMode=1 r.EmitterSpawnRateScale=0.7"},
    {"Balanced", "r.ScreenPercentage=75 r.ViewDistanceScale=0.8 grass.DensityScale=0.5 foliage.DensityScale=0.5 "
                 "r.ShadowQuality=2 r.Shadow.MaxResolution=1024 r.MaxAnisotropy=4"},
    {"Quality", "r.ScreenPercentage=90 r.ViewDistanceScale=1.2 r.StaticMeshLODDistanceScale=0.6 r.SkeletalMeshLODBias=0 "
                "grass.DensityScale=0.8 foliage.DensityScale=0.8 r.ShadowQuality=3 r.Shadow.MaxResolution=2048 "
                "r.Shadow.DistanceScale=1.5 r.Shadow.CSM.MaxCascades=2 r.MaxAnisotropy=8 r.DetailMode=2"},
    {"Ultra", "r.ScreenPercentage=100 r.ViewDistanceScale=2 r.StaticMeshLODDistanceScale=0.3 r.SkeletalMeshLODBias=0 "
              "grass.DensityScale=1.2 foliage.DensityScale=1 r.ShadowQuality=5 r.Shadow.MaxResolution=4096 "
              "r.Shadow.DistanceScale=2.5 r.Shadow.CSM.MaxCascades=3 r.MaxAnisotropy=16 r.MipMapLODBias=-1 "
              "r.DetailMode=2 r.Tonemapper.Sharpen=0.5"},
};
constexpr int kPresetCount = sizeof(kPresets) / sizeof(kPresets[0]);
int gPreset = 0;
int gStatusId = 0;
double gFps = 0;
bool gEnabled = true;

std::vector<float> Floats(const char* s) {
    std::vector<float> out;
    for (const char* p = s; p && *p;) {
        char* end = nullptr;
        out.push_back(strtof(p, &end));
        p = *end == '|' ? end + 1 : end;
        if (end == p && *p) break;
    }
    return out;
}

float Current(const Setting& s) {  // what the controls say
    if (s.kind == Setting::Slider) return s.value;
    if (s.kind == Setting::Check) return s.on ? 1.f : 0.f;
    return s.index >= 0 && s.index < int(s.vals.size()) ? s.vals[size_t(s.index)] : 0.f;
}

void ShowValue(Setting& s, float v) {  // controls follow v
    if (s.kind == Setting::Slider) s.value = std::fmin(std::fmax(v, s.min), s.max);
    else if (s.kind == Setting::Check) s.on = v != 0;
    else {
        int best = 0;
        for (size_t i = 0; i < s.vals.size(); ++i)
            if (std::fabs(s.vals[i] - v) < std::fabs(s.vals[size_t(best)] - v)) best = int(i);
        s.index = best;
    }
}

void UpdateLabel(Setting& s) {
    if (!s.label_id) return;
    gUi->set_visible(s.label_id, !s.custom);  // "game value" under settings left alone
}

// Sets the variable (or gives the game's value back).
void Apply(Setting& s) {
    s.dirtyAt = -1;
    if (!s.cv) return;
    if (s.custom && gEnabled) {
        if (!s.saved) {
            s.original = cvar::Get(s.cv);
            s.saved = true;
        }
        std::string v = cvar::Num(Current(s));
        cvar::Set(s.cv, v);
        api->log("graphics: %s = %s (game: %s)", s.var, v.c_str(), cvar::Num(s.original).c_str());
    } else if (s.saved) {
        cvar::Set(s.cv, cvar::Num(s.original));
        s.saved = false;
        api->log("graphics: %s back to the game's %s", s.var, cvar::Num(s.original).c_str());
    }
}

// config.ini keys under "state." are the mod's own: the MODS settings page does not list them.
std::string Key(const Setting& s) { return std::string("state.") + s.var; }

void Save(const Setting& s) { api->config_set(Key(s).c_str(), s.custom ? cvar::Num(Current(s)).c_str() : "-"); }

void Changed(Setting& s) {  // by the user
    s.custom = true;
    s.dirtyAt = Now();
    gPreset = 0;  // Custom
    api->config_set("state.preset", kPresets[0].name);
    Save(s);
    UpdateLabel(s);
}

void OnSlider(void* u, float) { Changed(*static_cast<Setting*>(u)); }

void ApplyPreset(int p) {
    if (p <= 0 || p >= kPresetCount) return;
    const std::string values = std::string(" ") + kPresets[p].values + " ";
    for (Setting& s : gSettings) {
        size_t at = values.find(std::string(" ") + s.var + "=");
        s.custom = at != std::string::npos;
        if (s.custom) ShowValue(s, strtof(values.c_str() + at + strlen(s.var) + 2, nullptr));
        else if (s.saved) ShowValue(s, s.original);
        Save(s);
        UpdateLabel(s);
        Apply(s);
    }
    api->config_set("state.preset", kPresets[p].name);
    api->log("graphics: preset %s", kPresets[p].name);
}

void OnPreset(void*, float v) { ApplyPreset(int(v)); }

// ------------------------------------------------------------------ window
void Build() {
    std::string presets;
    for (int i = 0; i < kPresetCount; ++i) presets += std::string(i ? "|" : "") + kPresets[i].name;
    gUi->add_choice(gWin, "PRESET", presets.c_str(), &gPreset, OnPreset, nullptr);
    gStatusId = gUi->add_label(gWin, "-");
    static const char* kTabs[] = {"QUALITY", "EFFECTS", "FPS"};
    for (int t = 0; t < 3; ++t) {
        gUi->add_tab(gWin, kTabs[t]);
        for (Setting& s : gSettings) {
            if (s.tab != t) continue;
            if (!s.cv) continue;  // not in this game build
            if (s.kind == Setting::Slider)
                gUi->add_slider(gWin, s.label, &s.value, s.min, s.max, s.step, OnSlider, &s);
            else if (s.kind == Setting::Choice)
                gUi->add_choice(gWin, s.label, s.options, &s.index, OnSlider, &s);
            else
                gUi->add_check(gWin, s.label, &s.on, OnSlider, &s);
            s.label_id = gUi->add_label(gWin, "game value");
            gUi->set_color(s.label_id, 0.6f, 0.65f, 0.7f, 1);
            UpdateLabel(s);
        }
        if (t == 2) gUi->add_label(gWin, "A lower FPS limit keeps the device cooler and saves battery.");
    }
    gUi->add_spacer(gWin, 8);  // on the last tab; the button below shows on it too
    gUi->set_tab(gWin, 0);
}

// ------------------------------------------------------------------ tick
bool gStarted = false;

void Start() {  // the console manager exists: find the variables, load the saved choices
    for (Setting& s : gSettings) {
        s.cv = cvar::Find(s.var);
        if (!s.cv) { api->log("graphics: %s is not in this game build", s.var); continue; }
        if (s.kind == Setting::Choice) s.vals = Floats(s.values);
        ShowValue(s, cvar::Get(s.cv));
        std::string saved = api->config_string(Key(s).c_str(), "-");
        if (saved != "-" && !saved.empty()) {
            s.custom = true;
            ShowValue(s, strtof(saved.c_str(), nullptr));
            Apply(s);
        }
    }
    std::string preset = api->config_string("state.preset", "Game");
    for (int i = 0; i < kPresetCount; ++i)
        if (preset == kPresets[i].name) gPreset = i;
    Build();
}

void Tick(void*) {
    static double last = Now(), lastCheck = 0, acc = 0;
    static int frames = 0;
    double now = Now();
    acc += now - last;
    last = now;
    ++frames;
    if (acc >= 0.5) { gFps = frames / acc; acc = 0; frames = 0; }

    if (!gStarted) {
        if (!cvar::Find("r.ScreenPercentage") && !cvar::Find("t.MaxFPS")) return;  // console not up yet
        gStarted = true;
        Start();
    }
    for (Setting& s : gSettings)
        if (s.dirtyAt >= 0 && now - s.dirtyAt > 0.4) Apply(s);
    if (now - lastCheck < 1) return;
    lastCheck = now;
    for (Setting& s : gSettings) {
        if (!s.cv) continue;
        float game = cvar::Get(s.cv);
        if (!s.custom || !gEnabled) {
            if (!s.saved) ShowValue(s, game);  // follow the game's own value
            continue;
        }
        if (s.dirtyAt < 0 && std::fabs(game - Current(s)) > 1e-3f) {  // the game set it again
            if (!s.warned) api->log("graphics: the game changed %s to %s, setting it again", s.var, cvar::Num(game).c_str());
            s.warned = true;
            cvar::Set(s.cv, cvar::Num(Current(s)));
        }
    }
    char b[160];
    Setting& res = gSettings[0];
    snprintf(b, sizeof b, "FPS %.0f   render %s%%", gFps, res.cv ? cvar::Num(cvar::Get(res.cv)).c_str() : "-");
    gUi->set_text(gStatusId, b);
}

}  // namespace

extern "C" __attribute__((visibility("default"))) const char* ArkMod_Name() { return "Graphics"; }

extern "C" __attribute__((visibility("default"))) int ArkMod_Init(const ArkModAPI* a) {
    api = a;
    if (!cvar::Init(a)) return 2;
    gUi = static_cast<const ArkUiService*>(a->get_service("arkml.ui"));
    if (!gUi || gUi->version < 3) {
        a->log("graphics: needs arkml.ui 1.2 (UI service 3)");
        return 3;
    }
    Dl_info info{};
    dladdr(reinterpret_cast<void*>(&ArkMod_Init), &info);
    gWin = gUi->new_window("Graphics", info.dli_fbase);
    gUi->window_layout(gWin, 860, 0, 0, 0);
    a->on_tick(Tick, nullptr);
    return 0;
}

extern "C" __attribute__((visibility("default"))) void ArkMod_Shutdown() {
    gEnabled = false;
    for (Setting& s : gSettings) Apply(s);  // the game's values back
}
