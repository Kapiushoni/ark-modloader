// Developer Tools: an in-game panel for mod makers (MODS -> Developer Tools -> OPEN >).
//   OBJECTS  search every live object by name / class, quick picks (player, controller, world)
//   INSPECT  an object's properties (edit numbers, bools, enums, names, strings, vectors), object
//            references and arrays to follow, functions (those without parameters can be called)
//   CONSOLE  engine console commands with history
//   LOG      the end of loader.log
//   STATS    FPS, memory, objects, world, player position; HUD STATS draws them over the game
// Built on arkml.ui 1.2 (service v3). The window is rebuilt from the state below after every
// action (on the next tick: never inside a UI callback, whose data the rebuild frees).
#include <arkmod.h>
#include <arkml_services.h>
#include <dlfcn.h>
#include <time.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "engine.h"
#include "log.h"
#include "reflect.h"
#include "shim.h"

namespace {

using engine::UObject;

const ArkModAPI* api;
const ArkUiService* gUi;
const void* gSelf;  // owner token: this library's base address
int gWin;

// ------------------------------------------------------------------ state
enum Tab { TObjects, TInspect, TConsole, TLog, TStats };

char gSearch[128] = "";
int gScope = 0;                     // Any | Actors | Classes | Widgets | Components
std::vector<UObject*> gResults;
std::string gResultsNote = "Type a name (or part of it) and press FIND.";

UObject* gTarget = nullptr;
std::vector<UObject*> gHistory;     // objects inspected before (BACK)
char gFilter[64] = "";
int gParents = 0;                   // 0 own class, 1 with parents
std::string gInspectNote;

char gCommand[256] = "";
std::vector<std::string> gCommands; // newest first

int gLogLines = 0;                  // 20 | 50 | 100

int gHudStats = 0;                  // toggle in the MODS panel
int gStatIds[8] = {};
bool gDirty = true;                 // rebuild on the next tick
int gGoTab = -1;                    // switch to this tab after the rebuild

// Things the window's controls point at (callback data, edit buffers); freed on rebuild.
struct Item {
    enum Kind { Object, Prop, Func, Array, Command, Quick } kind;
    UObject* obj = nullptr;
    UObject* field = nullptr;
    std::string text;
    char buf[256] = {};
};
std::deque<Item> gItems;

Item* NewItem(Item::Kind k, UObject* obj = nullptr, UObject* field = nullptr, const std::string& text = "") {
    gItems.push_back(Item{k, obj, field, text});
    return &gItems.back();
}

void Rebuild(int tab = -1) {
    gDirty = true;
    if (tab >= 0) gGoTab = tab;
}

std::string Lower(std::string s) {
    for (char& c : s) c = char(tolower(static_cast<unsigned char>(c)));
    return s;
}

double Now() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

std::string Describe(UObject* o) {
    if (!o) return "null";
    return engine::Name(o) + "   (" + engine::Name(reflect::ClassOf(o)) + ")";
}

// ------------------------------------------------------------------ actions
void Inspect(UObject* o, bool remember = true) {
    if (!o || !engine::IsValid(o)) {
        gInspectNote = "That object is gone.";
        return;
    }
    if (remember && gTarget && gTarget != o) gHistory.push_back(gTarget);
    if (gHistory.size() > 50) gHistory.erase(gHistory.begin());
    gTarget = o;
    gInspectNote.clear();
    Rebuild(TInspect);
}

void Search() {
    static UObject* actorCls = engine::FindObject("/Script/Engine.Actor");
    static UObject* classCls = engine::FindObject("/Script/CoreUObject.Class");
    static UObject* widgetCls = engine::FindObject("/Script/UMG.Widget");
    static UObject* compCls = engine::FindObject("/Script/Engine.ActorComponent");
    UObject* scope[] = {nullptr, actorCls, classCls, widgetCls, compCls};
    const std::string q = Lower(gSearch);
    gResults.clear();
    int found = 0;
    ue4::FFixedUObjectArray& arr = engine::Objects()->ObjObjects;
    for (int i = 0; i < arr.NumElements; ++i) {
        UObject* o = engine::LiveObject(arr.Objects[i]);
        if (!o) continue;
        if (scope[gScope] && !engine::IsA(o, scope[gScope])) continue;
        if (!q.empty() && Lower(engine::Name(o)).find(q) == std::string::npos &&
            Lower(engine::Name(reflect::ClassOf(o))).find(q) == std::string::npos)
            continue;
        if (++found <= 60) gResults.push_back(o);
    }
    char b[96];
    snprintf(b, sizeof b, "%d found%s", found, found > 60 ? ", showing the first 60" : "");
    gResultsNote = b;
    Rebuild(TObjects);
}

UObject* Prop(UObject* o, const char* name) {  // object property of `o`
    int off = o ? engine::PropertyOffset(o, name) : -1;
    if (off < 0) return nullptr;
    UObject* v = ue4::At<UObject*>(o, off);
    return v && engine::IsValid(v) ? v : nullptr;
}

void RunCommand(const std::string& cmd) {
    if (cmd.empty()) return;
    bool ok = engine::ExecCommand(cmd.c_str());
    LOG("devtools: console '%s'%s", cmd.c_str(), ok ? "" : " - no player controller");
    gCommands.erase(std::remove(gCommands.begin(), gCommands.end(), cmd), gCommands.end());
    gCommands.insert(gCommands.begin(), cmd);
    if (gCommands.size() > 15) gCommands.pop_back();
    Rebuild(TConsole);
}

void CallFunction(UObject* obj, UObject* fn) {
    if (!engine::IsValid(obj)) { gInspectNote = "That object is gone."; Rebuild(); return; }
    std::vector<uint8_t> params(size_t(std::max(engine::ParamsSize(fn), 16)) + 16, 0);
    api->process_event(reinterpret_cast<::UObject*>(obj), reinterpret_cast<::UObject*>(fn), params.data());
    gInspectNote = engine::Name(fn) + "() called";
    for (UObject* f = ue4::At<UObject*>(fn, ue4::kStruct_Children); f; f = ue4::At<UObject*>(f, ue4::kField_Next))
        if (engine::IsProperty(f) && (ue4::At<uint64_t>(f, ue4::kProp_Flags) & ue4::CPF_ReturnParm))
            gInspectNote += " -> " + reflect::Format(f, params.data() + ue4::At<int32_t>(f, ue4::kProp_Offset));
    LOG("devtools: %s.%s", engine::Name(obj).c_str(), gInspectNote.c_str());
    Rebuild();
}

// ------------------------------------------------------------------ callbacks (UI, game thread)
void OnObject(void* u) { Inspect(static_cast<Item*>(u)->obj); }
void OnFunc(void* u) { auto* it = static_cast<Item*>(u); CallFunction(it->obj, it->field); }
void OnArray(void* u) {
    auto* it = static_cast<Item*>(u);
    if (!engine::IsValid(it->obj)) return;
    gResults.clear();
    std::vector<UObject*> all;
    reflect::ObjectArray(it->field, reinterpret_cast<uint8_t*>(it->obj) + ue4::At<int32_t>(it->field, ue4::kProp_Offset), &all);
    for (size_t i = 0; i < all.size() && i < 60; ++i) gResults.push_back(all[i]);
    gResultsNote = engine::Name(it->obj) + "." + engine::Name(it->field) + ": " + std::to_string(all.size()) + " objects";
    Rebuild(TObjects);
}
void OnEdit(void* u, const char* text) {
    auto* it = static_cast<Item*>(u);
    if (!engine::IsValid(it->obj)) return;
    std::string err;
    uint8_t* v = reinterpret_cast<uint8_t*>(it->obj) + ue4::At<int32_t>(it->field, ue4::kProp_Offset);
    if (reflect::Write(it->field, v, text, &err)) {
        gInspectNote = engine::Name(it->field) + " = " + reflect::Format(it->field, v);
        LOG("devtools: %s.%s", engine::Name(it->obj).c_str(), gInspectNote.c_str());
    } else {
        gInspectNote = engine::Name(it->field) + ": " + err;
    }
    Rebuild();
}
void OnCommandItem(void* u) { RunCommand(static_cast<Item*>(u)->text); }

void OnFind(void*) { Search(); }
void OnSearchTyped(void*, const char*) { Search(); }
void OnScope(void*, float) { Search(); }
void OnPlayer(void*) {
    UObject* pc = engine::LocalPlayerController();
    UObject* pawn = Prop(pc, "Pawn");
    if (pawn) Inspect(pawn);
    else { gResultsNote = "No player character (main menu?)"; Rebuild(); }
}
void OnController(void*) {
    if (UObject* pc = engine::LocalPlayerController()) Inspect(pc);
}
void OnWorld(void*) {
    if (UObject* w = engine::World()) Inspect(w);
}
void OnGameMode(void*) {
    UObject* gm = Prop(engine::World(), "AuthorityGameMode");
    if (gm) Inspect(gm);
    else { gResultsNote = "No game mode here (a client?)"; Rebuild(); }
}
void OnBack(void*) {
    while (!gHistory.empty()) {
        UObject* o = gHistory.back();
        gHistory.pop_back();
        if (engine::IsValid(o)) { Inspect(o, false); return; }
    }
}
void OnOuter(void*) { if (gTarget && engine::IsValid(gTarget)) Inspect(gTarget->OuterPrivate); }
void OnClass(void*) { if (gTarget && engine::IsValid(gTarget)) Inspect(reflect::ClassOf(gTarget)); }
void OnRefresh(void*) { Rebuild(); }
void OnFilterTyped(void*, const char*) { Rebuild(); }
void OnParents(void*, float) { Rebuild(); }
void OnRun(void*) { RunCommand(gCommand); }
void OnCommandTyped(void*, const char* t) { RunCommand(t ? t : ""); }
void OnLogLines(void*, float) { Rebuild(); }

// ------------------------------------------------------------------ building the window
void BuildObjects() {
    gUi->add_tab(gWin, "OBJECTS");
    gUi->add_input(gWin, "SEARCH", gSearch, sizeof gSearch, OnSearchTyped, nullptr);
    gUi->add_choice(gWin, "KIND", "Any|Actors|Classes|Widgets|Components", &gScope, OnScope, nullptr);
    gUi->begin_row(gWin);
    gUi->add_button(gWin, "FIND", OnFind, nullptr);
    gUi->add_button(gWin, "PLAYER", OnPlayer, nullptr);
    gUi->add_button(gWin, "CONTROLLER", OnController, nullptr);
    gUi->end_row(gWin);
    gUi->begin_row(gWin);
    gUi->add_button(gWin, "WORLD", OnWorld, nullptr);
    gUi->add_button(gWin, "GAME MODE", OnGameMode, nullptr);
    gUi->end_row(gWin);
    gUi->add_label(gWin, gResultsNote.c_str());
    gUi->add_separator(gWin);
    for (UObject* o : gResults) {
        if (!engine::IsValid(o)) continue;
        gUi->add_button(gWin, Describe(o).c_str(), OnObject, NewItem(Item::Object, o));
    }
}

void BuildInspect() {
    gUi->add_tab(gWin, "INSPECT");
    if (!gTarget || !engine::IsValid(gTarget)) {
        gTarget = nullptr;
        gUi->add_label(gWin, "Pick an object on the OBJECTS tab (or PLAYER / WORLD there).");
        return;
    }
    UObject* o = gTarget;
    int h = gUi->add_header(gWin, engine::Name(o).c_str());
    (void)h;
    gUi->add_label(gWin, ("class " + engine::Name(reflect::ClassOf(o)) + "\n" + engine::Path(o)).c_str());
    gUi->begin_row(gWin);
    int back = gUi->add_button(gWin, "< BACK", OnBack, nullptr);
    if (gHistory.empty()) gUi->set_enabled(back, 0);
    gUi->add_button(gWin, "OUTER", OnOuter, nullptr);
    gUi->add_button(gWin, "CLASS", OnClass, nullptr);
    gUi->add_button(gWin, "REFRESH", OnRefresh, nullptr);
    gUi->end_row(gWin);
    gUi->add_input(gWin, "FILTER", gFilter, sizeof gFilter, OnFilterTyped, nullptr);
    gUi->add_choice(gWin, "MEMBERS", "This class|With parents", &gParents, OnParents, nullptr);
    if (!gInspectNote.empty()) {
        int n = gUi->add_label(gWin, gInspectNote.c_str());
        gUi->set_color(n, 1, 0.85f, 0.4f, 1);
    }

    const std::string f = Lower(gFilter);
    auto match = [&](UObject* field) { return f.empty() || Lower(engine::Name(field)).find(f) != std::string::npos; };
    constexpr int kMax = 120;  // rows per list: filter to see the rest

    UObject* cls = reflect::ClassOf(o);
    std::vector<reflect::Member> props = reflect::Properties(cls, gParents == 1);
    gUi->add_header(gWin, ("PROPERTIES (" + std::to_string(props.size()) + ")").c_str());
    int shown = 0, hidden = 0;
    UObject* lastOwner = nullptr;
    for (const reflect::Member& m : props) {
        if (!match(m.field)) continue;
        if (shown >= kMax) { ++hidden; continue; }
        ++shown;
        if (gParents && m.owner != lastOwner) {
            lastOwner = m.owner;
            int l = gUi->add_label(gWin, ("- " + engine::Name(m.owner) + " -").c_str());
            gUi->set_color(l, 0.55f, 0.85f, 1, 1);
        }
        uint8_t* v = reinterpret_cast<uint8_t*>(o) + ue4::At<int32_t>(m.field, ue4::kProp_Offset);
        const std::string label = engine::Name(m.field) + "  : " + reflect::TypeName(m.field);
        if (reflect::Editable(m.field)) {
            Item* it = NewItem(Item::Prop, o, m.field);
            snprintf(it->buf, sizeof it->buf, "%s", reflect::Format(m.field, v).c_str());
            if (engine::TypeOf(m.field) == "StrProperty" && it->buf[0] == '"') {  // edit without the quotes
                std::string s = it->buf;
                snprintf(it->buf, sizeof it->buf, "%s", s.substr(1, s.size() - 2).c_str());
            }
            gUi->add_label(gWin, label.c_str());
            gUi->add_input(gWin, "", it->buf, sizeof it->buf, OnEdit, it);
            continue;
        }
        if (UObject* ref = reflect::ObjectValue(m.field, v)) {
            gUi->add_button(gWin, (engine::Name(m.field) + " = " + Describe(ref) + "  >").c_str(), OnObject,
                           NewItem(Item::Object, ref));
            continue;
        }
        std::vector<UObject*> elems;
        if (reflect::ObjectArray(m.field, v, &elems) && !elems.empty()) {
            gUi->add_button(gWin, (engine::Name(m.field) + " [" + std::to_string(elems.size()) + "]  >").c_str(), OnArray,
                           NewItem(Item::Array, o, m.field));
            continue;
        }
        int l = gUi->add_label(gWin, (label + " = " + reflect::Format(m.field, v)).c_str());
        gUi->set_color(l, 0.8f, 0.82f, 0.85f, 1);
    }
    if (hidden) gUi->add_label(gWin, ("... " + std::to_string(hidden) + " more: use FILTER").c_str());

    std::vector<reflect::Member> fns = reflect::Functions(cls, gParents == 1);
    gUi->add_header(gWin, ("FUNCTIONS (" + std::to_string(fns.size()) + ")").c_str());
    shown = hidden = 0;
    for (const reflect::Member& m : fns) {
        if (!match(m.field)) continue;
        if (shown >= kMax) { ++hidden; continue; }
        ++shown;
        bool noParams = false;
        std::string sig = reflect::Signature(m.field, &noParams);
        if (noParams) {
            gUi->add_button(gWin, ("CALL  " + sig).c_str(), OnFunc, NewItem(Item::Func, o, m.field));
        } else {
            int l = gUi->add_label(gWin, sig.c_str());
            gUi->set_color(l, 0.7f, 0.72f, 0.75f, 1);
        }
    }
    if (hidden) gUi->add_label(gWin, ("... " + std::to_string(hidden) + " more: use FILTER").c_str());
}

void BuildConsole() {
    gUi->add_tab(gWin, "CONSOLE");
    gUi->add_input(gWin, "COMMAND", gCommand, sizeof gCommand, OnCommandTyped, nullptr);
    gUi->add_button(gWin, "RUN", OnRun, nullptr);
    gUi->add_header(gWin, "Quick");
    static const char* kQuick[][3] = {{"stat fps", "stat unit", "stat none"},
                                      {"t.MaxFPS 30", "t.MaxFPS 60", "t.MaxFPS 120"},
                                      {"slomo 0.5", "slomo 1", "slomo 2"}};
    for (auto& row : kQuick) {
        gUi->begin_row(gWin);
        for (const char* c : row) gUi->add_button(gWin, c, OnCommandItem, NewItem(Item::Quick, nullptr, nullptr, c));
        gUi->end_row(gWin);
    }
    if (!gCommands.empty()) {
        gUi->add_header(gWin, "History");
        for (const std::string& c : gCommands) gUi->add_button(gWin, c.c_str(), OnCommandItem, NewItem(Item::Command, nullptr, nullptr, c));
    }
    gUi->add_label(gWin, "Commands go through the player controller (like the game's own console).");
}

std::vector<std::string> LogTail(int lines) {
    std::string dir = api->mod_dir();
    std::string path = dir.substr(0, dir.rfind('/')) + "/loader.log";
    std::vector<std::string> out;
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return out;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    long from = std::max(0L, size - 48 * 1024);
    fseek(f, from, SEEK_SET);
    std::string text(size_t(size - from), '\0');
    size_t n = fread(&text[0], 1, text.size(), f);
    fclose(f);
    text.resize(n);
    size_t end = text.size();
    while (end > 0 && int(out.size()) < lines) {
        size_t start = text.rfind('\n', end - 1);
        std::string line = text.substr(start == std::string::npos ? 0 : start + 1, end - (start == std::string::npos ? 0 : start + 1));
        if (!line.empty()) out.push_back(line);
        if (start == std::string::npos) break;
        end = start;
    }
    std::reverse(out.begin(), out.end());
    return out;
}

void BuildLog() {
    gUi->add_tab(gWin, "LOG");
    gUi->add_choice(gWin, "LINES", "20|50|100", &gLogLines, OnLogLines, nullptr);
    gUi->add_button(gWin, "REFRESH", OnRefresh, nullptr);
    gUi->add_label(gWin, "Newest first.");
    static const int kLines[] = {20, 50, 100};
    std::vector<std::string> lines = LogTail(kLines[std::min(std::max(gLogLines, 0), 2)]);
    std::reverse(lines.begin(), lines.end());
    for (const std::string& line : lines) {
        int l = gUi->add_label(gWin, line.c_str());
        bool error = line.find(" E ") != std::string::npos || line.find("error") != std::string::npos ||
                     line.find("failed") != std::string::npos;
        if (error) gUi->set_color(l, 1, 0.5f, 0.45f, 1);
    }
}

void BuildStats() {
    gUi->add_tab(gWin, "STATS");
    for (int& id : gStatIds) id = gUi->add_label(gWin, "-");
    gUi->add_label(gWin, "HUD STATS in the MODS panel shows the first lines over the game.");
}

void Build() {
    int tab = gGoTab >= 0 ? gGoTab : gUi->get_tab(gWin);
    gGoTab = -1;
    gUi->remove(gWin);  // every control; the window and its place stay
    gItems.clear();    // after remove: no control points at them any more
    BuildObjects();
    BuildInspect();
    BuildConsole();
    BuildLog();
    BuildStats();
    gUi->set_tab(gWin, tab);
}

// ------------------------------------------------------------------ stats
std::string gStats[8];

void UpdateStats(double fps, double ms) {
    char b[160];
    snprintf(b, sizeof b, "FPS %.0f   (%.1f ms)", fps, ms);
    gStats[0] = b;
    long rssPages = 0;
    if (FILE* f = fopen("/proc/self/statm", "r")) {
        long total;
        if (fscanf(f, "%ld %ld", &total, &rssPages) != 2) rssPages = 0;
        fclose(f);
    }
    snprintf(b, sizeof b, "Memory %ld MB", rssPages * 4096 / (1024 * 1024));
    gStats[1] = b;
    UObject* world = engine::World();
    gStats[2] = "World " + (world ? engine::Name(world) : std::string("-"));
    UObject* pawn = Prop(engine::LocalPlayerController(), "Pawn");
    gStats[3] = "Player -";
    if (pawn) {
        UObject* root = Prop(pawn, "RootComponent");
        int off = root ? engine::PropertyOffset(root, "RelativeLocation") : -1;
        if (off >= 0) {
            const float* l = reinterpret_cast<const float*>(reinterpret_cast<uint8_t*>(root) + off);
            snprintf(b, sizeof b, "Player %.0f %.0f %.0f", l[0], l[1], l[2]);
            gStats[3] = b;
        }
    }
    snprintf(b, sizeof b, "Objects %d", engine::Objects()->ObjObjects.NumElements);
    gStats[4] = b;
    ArkModInfo infos[128];
    int n = std::min(shim::loader->mods(infos, 128), 128), loaded = 0;
    for (int i = 0; i < n; ++i) loaded += infos[i].loaded;
    snprintf(b, sizeof b, "Mods %d loaded of %d", loaded, n);
    gStats[5] = b;
    gStats[6] = gTarget && engine::IsValid(gTarget) ? "Inspecting " + engine::Name(gTarget) : "";
    for (int i = 0; i < 8; ++i)
        if (gStatIds[i]) gUi->set_text(gStatIds[i], gStats[i].c_str());
}

void Tick(void*) {
    static double last = Now(), acc = 0;
    static int frames = 0;
    double now = Now();
    acc += now - last;
    last = now;
    ++frames;
    if (acc >= 0.5) {
        UpdateStats(frames / acc, acc * 1000 / frames);
        acc = 0;
        frames = 0;
    }
    if (gDirty) {
        gDirty = false;
        Build();
    }
}

void Draw(void*, float w, float h) {
    if (!gHudStats) return;
    float s = h / 900;
    gUi->draw_rect(w - 430 * s, 100 * s, 410 * s, 150 * s, 0, 0, 0, 0.55f);
    for (int i = 0; i < 4; ++i)
        gUi->draw_text(gStats[i].c_str(), w - 418 * s, (106 + i * 35) * s, 1.4f * s, 0.85f, 1, 0.85f);
}

}  // namespace

extern "C" __attribute__((visibility("default"))) const char* ArkMod_Name() { return "Developer Tools"; }

extern "C" __attribute__((visibility("default"))) int ArkMod_Init(const ArkModAPI* a) {
    api = a;
    if (!shim::Init(a)) return 1;
    if (!engine::InitWithResolver(a->find_symbol)) return 2;
    gUi = static_cast<const ArkUiService*>(a->get_service("arkml.ui"));
    if (!gUi || gUi->version < 3) {
        LOGE("devtools: needs arkml.ui 1.2 (UI service 3)");
        return 3;
    }
    Dl_info info{};
    dladdr(reinterpret_cast<void*>(&ArkMod_Init), &info);
    gSelf = info.dli_fbase;
    gWin = gUi->new_window("Developer Tools", gSelf);
    gUi->window_layout(gWin, 1000, 0, 0, 0);
    a->ui_toggle("HUD STATS", &gHudStats);
    a->on_draw(Draw, nullptr);
    a->on_tick(Tick, nullptr);
    return 0;
}
