// UI:: for scripts.
//
//   UI::Control t = UI::Toggle("GOD MODE");             // ON/OFF row under the mod in the MODS panel
//   if (t.On) ...
//   UI::Window w("My Mod");                              // listed under the mod ("OPEN >")
//   UI::Control lbl = w.Label("Position: -");
//   w.Button("TELEPORT", function() { ... });
//   UI::Control fly = w.Check("FLY", false, function(bool on) { ... });
//   UI::Control mult = w.Number("SPEED", 1, 10, 0.5f, 2, function(float v) { ... });
//   lbl.Text = "Position: 1 2 3";  mult.Value = 3;  w.Show();
//   UI::OnDraw(function(float w, float h) { UI::DrawRect(10, 10, 100, 20, 0, 0, 0, 0.5f); UI::DrawText("hi", 14, 12); });
//   UI::OnTouch(function(int phase, int finger, float x, float y) { return false; });
//
// 1.2 (service v3):
//   w.Layout(600, 0, UI::Right, true);                   // width, height (0 = full), anchor, floating
//   w.Tab("ITEMS");                                      // next controls go on this tab
//   w.Header("Section"); w.Separator(); w.Spacer(20);
//   w.BeginRow(); w.Button("A"); w.Button("B"); w.EndRow();
//   UI::Control mode = w.Choice("MODE", "Easy|Normal|Hard", 1, function(int i) { ... });
//   UI::Control vol = w.Slider("VOLUME", 0, 100, 1, 50, function(float v) { ... });
//   UI::Control name = w.Input("NAME", "", function(const string &in s) { ... });  name.Text
//   UI::Control bar = w.Progress("LOADING", 0.3f);  bar.Value = 0.5f;
//   w.Image("icon.png", 96, 96);                         // from the mod folder
//   c.Visible = false; c.Enabled = false; c.Color(1, 0.5f, 0.5f); c.Remove(); w.Clear(); w.ActiveTab = 1;
//
// 1.3: windows made in the UE 4.17 editor (Widget Blueprints cooked into the mod's pak, tools/ue):
//   UI::Widget hud = UI::LoadWidget("/Game/Mods/MyMod/W_Menu");   // class W_Menu_C, kept until unload
//   hud.OnClick("OkButton", function() { hud.Hide(); });          // names from the editor's Hierarchy
//   hud.SetText("Title", "Hello"); hud.GetText("Title"); hud.SetVisible("Panel", false);
//   hud.SetEnabled("OkButton", false); hud.Show(); hud.Toggle(); hud.Visible; hud.Has("X");
//   ark::FindObject(hud.PathOf("Title"))                            // the UMG object, for reflection
//
// Windows and controls are small values holding an id: copying them is fine; when the mod
// unloads, everything it created goes away and stale ids are ignored.
#include "script_ui.h"

#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "engine.h"
#include "log.h"
#include "shim.h"
#include "ui.h"
#include "umg.h"

namespace scriptui {
namespace {

using ue4::UObject;

asIScriptEngine* E = nullptr;

struct Callback {
    asIScriptFunction* fn;
    const void* owner;
};
struct Value {           // storage behind a check / number / toggle / choice / slider / input / bar
    int i = 0;
    float f = 0;
    const void* owner;
    char text[1024] = {};
    bool input = false;
};

std::vector<std::unique_ptr<Callback>> gCallbacks;
std::map<int, std::unique_ptr<Value>> gValues;   // control id -> value
int gNextToggleId = -1;                          // toggles get negative ids

const void* Owner() {
    const void* o = shim::loader->script_owner();
    if (!o) LOGE("ui: UI:: called outside of a mod's script");
    return o;
}

Callback* Keep(asIScriptFunction* fn, const void* owner) {
    if (!fn) return nullptr;
    gCallbacks.push_back(std::make_unique<Callback>(Callback{fn, owner}));  // takes the handle's reference
    return gCallbacks.back().get();
}

// ------------------------------------------------------------------ trampolines (game thread)
void ClickTramp(void* u) {
    auto* c = static_cast<Callback*>(u);
    if (c->fn) shim::loader->script_call(c->fn, nullptr, nullptr, nullptr);
}
void CheckTramp(void* u, float v) {
    auto* c = static_cast<Callback*>(u);
    if (!c->fn) return;
    bool on = v != 0;
    shim::loader->script_call(c->fn, [](void* ctx, void* p) { static_cast<asIScriptContext*>(ctx)->SetArgByte(0, *static_cast<bool*>(p)); },
                              nullptr, &on);
}
void NumberTramp(void* u, float v) {
    auto* c = static_cast<Callback*>(u);
    if (!c->fn) return;
    shim::loader->script_call(c->fn, [](void* ctx, void* p) { static_cast<asIScriptContext*>(ctx)->SetArgFloat(0, *static_cast<float*>(p)); },
                              nullptr, &v);
}
void ChoiceTramp(void* u, float v) {
    auto* c = static_cast<Callback*>(u);
    if (!c->fn) return;
    int i = int(v);
    shim::loader->script_call(c->fn, [](void* ctx, void* p) { static_cast<asIScriptContext*>(ctx)->SetArgDWord(0, asDWORD(*static_cast<int*>(p))); },
                              nullptr, &i);
}
void TextTramp(void* u, const char* text) {
    auto* c = static_cast<Callback*>(u);
    if (!c->fn) return;
    std::string s = text ? text : "";
    shim::loader->script_call(c->fn, [](void* ctx, void* p) { static_cast<asIScriptContext*>(ctx)->SetArgAddress(0, p); },
                              nullptr, &s);
}
void DrawTramp(void* u, float w, float h) {
    auto* c = static_cast<Callback*>(u);
    if (!c->fn) return;
    float wh[2] = {w, h};
    shim::loader->script_call(c->fn, [](void* ctx, void* p) {
        auto* x = static_cast<asIScriptContext*>(ctx);
        x->SetArgFloat(0, static_cast<float*>(p)[0]);
        x->SetArgFloat(1, static_cast<float*>(p)[1]);
    }, nullptr, wh);
}
int TouchTramp(void* u, int phase, int finger, float x, float y) {
    auto* c = static_cast<Callback*>(u);
    if (!c->fn) return 0;
    struct T { int phase, finger; float x, y; bool taken; } t{phase, finger, x, y, false};
    shim::loader->script_call(c->fn, [](void* ctx, void* p) {
        auto* q = static_cast<T*>(p);
        auto* k = static_cast<asIScriptContext*>(ctx);
        k->SetArgDWord(0, asDWORD(q->phase));
        k->SetArgDWord(1, asDWORD(q->finger));
        k->SetArgFloat(2, q->x);
        k->SetArgFloat(3, q->y);
    }, [](void* ctx, void* p) { static_cast<T*>(p)->taken = static_cast<asIScriptContext*>(ctx)->GetReturnByte() != 0; }, &t);
    return t.taken ? 1 : 0;
}

// ------------------------------------------------------------------ Window / Control values
struct Handle { int id; };

void WindowCtor(const std::string& title, Handle* h) {
    const void* o = Owner();
    h->id = o ? ui::NewWindow(title.c_str(), o) : 0;
}
void HandleDefault(Handle* h) { h->id = 0; }

Handle MakeControl(int id) { return Handle{id}; }

Handle WinLabel(const std::string& text, Handle* w) { return MakeControl(ui::AddLabel(w->id, text.c_str())); }
Handle WinButton(const std::string& text, asIScriptFunction* fn, Handle* w) {
    Callback* c = Keep(fn, Owner());
    return MakeControl(ui::AddButton(w->id, text.c_str(), c ? ClickTramp : nullptr, c));
}
Handle WinCheck(const std::string& label, bool on, asIScriptFunction* fn, Handle* w) {
    const void* o = Owner();
    auto v = std::make_unique<Value>();
    v->i = on ? 1 : 0;
    v->owner = o;
    Callback* c = Keep(fn, o);
    int id = ui::AddCheck(w->id, label.c_str(), &v->i, c ? CheckTramp : nullptr, c);
    if (id) gValues[id] = std::move(v);
    return MakeControl(id);
}
Handle WinNumber(const std::string& label, float mn, float mx, float step, float value, asIScriptFunction* fn, Handle* w) {
    const void* o = Owner();
    auto v = std::make_unique<Value>();
    v->f = value < mn ? mn : value > mx ? mx : value;
    v->owner = o;
    Callback* c = Keep(fn, o);
    int id = ui::AddNumber(w->id, label.c_str(), &v->f, mn, mx, step, c ? NumberTramp : nullptr, c);
    if (id) gValues[id] = std::move(v);
    return MakeControl(id);
}
Handle WinHeader(const std::string& t, Handle* w) { return MakeControl(ui::AddHeader(w->id, t.c_str())); }
Handle WinSeparator(Handle* w) { return MakeControl(ui::AddSeparator(w->id)); }
Handle WinSpacer(float h, Handle* w) { return MakeControl(ui::AddSpacer(w->id, h)); }
void WinBeginRow(Handle* w) { ui::BeginRow(w->id); }
void WinEndRow(Handle* w) { ui::EndRow(w->id); }
Handle WinTab(const std::string& t, Handle* w) { return MakeControl(ui::AddTab(w->id, t.c_str())); }
Handle WinChoice(const std::string& label, const std::string& options, int index, asIScriptFunction* fn, Handle* w) {
    const void* o = Owner();
    auto v = std::make_unique<Value>();
    v->i = index;
    v->owner = o;
    Callback* c = Keep(fn, o);
    int id = ui::AddChoice(w->id, label.c_str(), options.c_str(), &v->i, c ? ChoiceTramp : nullptr, c);
    if (id) gValues[id] = std::move(v);
    return MakeControl(id);
}
Handle WinSlider(const std::string& label, float mn, float mx, float step, float value, asIScriptFunction* fn, Handle* w) {
    const void* o = Owner();
    auto v = std::make_unique<Value>();
    v->f = value < mn ? mn : value > mx ? mx : value;
    v->owner = o;
    Callback* c = Keep(fn, o);
    int id = ui::AddSlider(w->id, label.c_str(), &v->f, mn, mx, step, c ? NumberTramp : nullptr, c);
    if (id) gValues[id] = std::move(v);
    return MakeControl(id);
}
Handle WinInput(const std::string& label, const std::string& value, asIScriptFunction* fn, Handle* w) {
    const void* o = Owner();
    auto v = std::make_unique<Value>();
    snprintf(v->text, sizeof v->text, "%s", value.c_str());
    v->input = true;
    v->owner = o;
    Callback* c = Keep(fn, o);
    int id = ui::AddInput(w->id, label.c_str(), v->text, int(sizeof v->text), c ? TextTramp : nullptr, c);
    if (id) gValues[id] = std::move(v);
    return MakeControl(id);
}
Handle WinProgress(const std::string& label, float value, Handle* w) {
    auto v = std::make_unique<Value>();
    v->f = value;
    v->owner = Owner();
    int id = ui::AddProgress(w->id, label.c_str(), &v->f);
    if (id) gValues[id] = std::move(v);
    return MakeControl(id);
}
Handle WinImage(const std::string& path, float width, float height, Handle* w) {
    return MakeControl(ui::AddImage(w->id, path.c_str(), width, height));
}
void WinClear(Handle* w) { ui::Remove(w->id); }  // the values of removed controls stay until the mod unloads
void WinLayout(float width, float height, int anchor, bool floating, Handle* w) {
    ui::WindowLayout(w->id, width, height, anchor, floating);
}
int WinGetTab(Handle* w) { return ui::GetTab(w->id); }
void WinSetTab(int t, Handle* w) { ui::SetTab(w->id, t); }
void WinShow(Handle* w) { ui::ShowWindow(w->id, 1); }
void WinHide(Handle* w) { ui::ShowWindow(w->id, 0); }
void WinToggle(Handle* w) { ui::ShowWindow(w->id, -1); }
bool WinVisible(Handle* w) { return ui::WindowVisible(w->id); }
void WinSetTitle(const std::string& t, Handle* w) { ui::SetText(w->id, t.c_str()); }

// Text: an input field's text; for any other control its label (write only).
void CtlSetText(const std::string& t, Handle* c) {
    if (c->id <= 0) return;
    auto it = gValues.find(c->id);
    if (it != gValues.end() && it->second->input) snprintf(it->second->text, sizeof it->second->text, "%s", t.c_str());
    else ui::SetText(c->id, t.c_str());
}
std::string CtlGetText(Handle* c) {
    auto it = gValues.find(c->id);
    return it != gValues.end() && it->second->input ? std::string(it->second->text) : std::string();
}
int CtlGetIndex(Handle* c) { auto it = gValues.find(c->id); return it != gValues.end() ? it->second->i : 0; }
void CtlSetIndex(int i, Handle* c) { if (auto it = gValues.find(c->id); it != gValues.end()) it->second->i = i; }
void CtlSetVisible(bool v, Handle* c) { ui::SetVisible(c->id, v); }
void CtlSetEnabled(bool v, Handle* c) { ui::SetEnabled(c->id, v); }
void CtlColor(float r, float g, float b, float a, Handle* c) { ui::SetColor(c->id, r, g, b, a); }
void CtlResetColor(Handle* c) { ui::SetColor(c->id, 1, 1, 1, -1); }
void CtlSetOptions(const std::string& o, Handle* c) { ui::SetOptions(c->id, o.c_str()); }
void CtlRemove(Handle* c) {
    ui::Remove(c->id);
    gValues.erase(c->id);
    c->id = 0;
}
bool CtlGetOn(Handle* c) { auto it = gValues.find(c->id); return it != gValues.end() && it->second->i != 0; }
void CtlSetOn(bool on, Handle* c) { if (auto it = gValues.find(c->id); it != gValues.end()) it->second->i = on ? 1 : 0; }
float CtlGetValue(Handle* c) { auto it = gValues.find(c->id); return it != gValues.end() ? it->second->f : 0.f; }
void CtlSetValue(float v, Handle* c) { if (auto it = gValues.find(c->id); it != gValues.end()) it->second->f = v; }

Handle PanelToggle(const std::string& label, bool def) {
    const void* o = Owner();
    if (!o) return Handle{0};
    auto v = std::make_unique<Value>();
    v->i = def ? 1 : 0;
    v->owner = o;
    ui::AddToggle(label.c_str(), &v->i, o);  // restores the user's last choice into v->i
    int id = gNextToggleId--;
    gValues[id] = std::move(v);
    return Handle{id};
}

void OnDraw(asIScriptFunction* fn) {
    const void* o = Owner();
    if (Callback* c = Keep(fn, o)) ui::AddDraw(DrawTramp, c, o);
}
void OnTouch(asIScriptFunction* fn) {
    const void* o = Owner();
    if (Callback* c = Keep(fn, o)) ui::AddTouch(TouchTramp, c, o);
}
void DrawRect(float x, float y, float w, float h, float r, float g, float b, float a) { ui::DrawRect(x, y, w, h, r, g, b, a); }
void DrawText(const std::string& t, float x, float y, float scale, float r, float g, float b) {
    ui::DrawText(t.c_str(), x, y, scale, r, g, b);
}

// ------------------------------------------------------------------ Widget: a Widget Blueprint from a pak
// LoadWidget loads (and keeps) the class; the UUserWidget itself is created on first use through
// UWidgetBlueprintLibrary::Create, and created again when the world changed: a widget made for
// another world (the boot map, a previous map) still draws but gets no touches. What the script
// set (texts, visibility, enabled, click handlers) is remembered and applied to the new one.
// Shown at z-order 500 by default: above the game's own menus (they take touches below them),
// under the loader's windows and MODS panel (1000). Children are found by their editor names.
constexpr int32_t kRootSet = 1 << 30;  // EInternalObjectFlags::RootSet (umg::Init checks it)

struct Loaded {
    UObject* cls = nullptr;
    UObject* obj = nullptr;
    UObject* world = nullptr;
    const void* owner = nullptr;
    std::string path;
    std::map<std::string, Callback*> clicks;
    std::map<std::string, UObject*> bound;  // button the click is registered on (this obj)
    std::map<std::string, std::string> texts;
    std::map<std::string, bool> visible, enabled;
    bool shown = false;  // Show()n and not Hide()n: follows the player into each new world
    int z = 500;
};
std::map<int, Loaded> gWidgets;
int gNextWidget = 1;

void SetRooted(UObject* o, bool on) {
    int32_t& flags = engine::Objects()->ObjObjects.Objects[o->InternalIndex].Flags;
    flags = on ? (flags | kRootSet) : (flags & ~kRootSet);
}

Loaded* Rec(int id) {
    auto it = gWidgets.find(id);
    return it != gWidgets.end() ? &it->second : nullptr;
}

UObject* FindIn(UObject* w, const std::string& name, UObject* panelCls) {
    if (!w) return nullptr;
    if (engine::Name(w) == name) return w;
    if (!engine::IsA(w, panelCls)) return nullptr;
    for (int i = 0, n = umg::ChildCount(w); i < n; ++i)
        if (UObject* f = FindIn(umg::ChildAt(w, i), name, panelCls)) return f;
    return nullptr;
}

UObject* ChildOf(UObject* w, const std::string& name) {
    static int oTree = -1, oRoot = -1;
    if (oTree < 0) oTree = engine::PropertyOffset(w, "WidgetTree");
    UObject* tree = oTree >= 0 ? ue4::At<UObject*>(w, oTree) : nullptr;
    if (tree && oRoot < 0) oRoot = engine::PropertyOffset(tree, "RootWidget");
    UObject* root = tree && oRoot >= 0 ? ue4::At<UObject*>(tree, oRoot) : nullptr;
    return FindIn(root, name, umg::Class("PanelWidget"));
}

// A TextBlock's text; for a Button (any panel), the first text inside it.
UObject* TextOf(UObject* w) {
    if (!w || engine::IsA(w, umg::Class("TextBlock"))) return w;
    if (engine::IsA(w, umg::Class("PanelWidget")))
        for (int i = 0, n = umg::ChildCount(w); i < n; ++i)
            if (UObject* t = TextOf(umg::ChildAt(w, i))) return t;
    return nullptr;
}

void ApplyText(UObject* w, const std::string& name, const std::string& t) {
    if (UObject* x = TextOf(ChildOf(w, name))) umg::SetText(x, t.c_str());
}
void ApplyVisible(UObject* w, const std::string& name, bool v) {
    if (UObject* x = ChildOf(w, name)) umg::SetVisibility(x, v ? umg::Vis::Visible : umg::Vis::Collapsed);
}
void ApplyEnabled(UObject* w, const std::string& name, bool v) {
    if (UObject* x = ChildOf(w, name)) umg::Call1(x, "SetIsEnabled", v);
}
void ApplyClick(Loaded& r, const std::string& name) {
    auto old = r.bound.find(name);
    if (old != r.bound.end()) { ui::OnClick(old->second, nullptr, nullptr, r.owner); r.bound.erase(old); }
    Callback* c = r.clicks[name];
    UObject* b = r.obj ? ChildOf(r.obj, name) : nullptr;
    if (!b || !c) return;
    if (!engine::IsA(b, umg::Class("Button"))) { LOGE("ui: %s: '%s' is not a Button", r.path.c_str(), name.c_str()); return; }
    ui::OnClick(b, ClickTramp, c, r.owner);
    r.bound[name] = b;
}

void Release(Loaded& r) {
    for (auto& b : r.bound) ui::OnClick(b.second, nullptr, nullptr, r.owner);
    r.bound.clear();
    if (r.obj && engine::IsValid(r.obj)) {
        umg::CallN(r.obj, "RemoveFromParent", {});
        SetRooted(r.obj, false);
    }
    r.obj = nullptr;
}

// The widget for the current world, created (again) when needed. Null before a world exists.
UObject* Ensure(Loaded& r) {
    UObject* world = engine::World();
    if (r.obj && engine::IsValid(r.obj) && r.world == world) return r.obj;
    Release(r);
    static UObject* lib = engine::FindObject("/Script/UMG.Default__WidgetBlueprintLibrary");
    if (!world || !lib || !engine::IsValid(r.cls)) return nullptr;
    UObject* pc = engine::LocalPlayerController();
    UObject* w = nullptr;
    umg::CallN(lib, "Create", {umg::A(world), umg::A(r.cls), umg::A(pc)}, &w, sizeof w);
    if (!w) { LOGE("ui: could not create %s", r.path.c_str()); return nullptr; }
    SetRooted(w, true);
    r.obj = w;
    r.world = world;
    LOG("ui: %s created in %s (player %s)", engine::Name(w).c_str(), engine::Name(world).c_str(),
        pc ? engine::Name(pc).c_str() : "none");
    for (auto& t : r.texts) ApplyText(w, t.first, t.second);
    for (auto& v : r.visible) ApplyVisible(w, v.first, v.second);
    for (auto& e : r.enabled) ApplyEnabled(w, e.first, e.second);
    for (auto& c : r.clicks) ApplyClick(r, c.first);
    return w;
}

// "/Game/Mods/X/W_Menu" -> "/Game/Mods/X/W_Menu.W_Menu_C"
std::string ClassPath(const std::string& p) {
    size_t slash = p.rfind('/');
    if (p.find('.', slash == std::string::npos ? 0 : slash) != std::string::npos) return p;
    std::string base = p.substr(slash == std::string::npos ? 0 : slash + 1);
    return p + "." + base + "_C";
}

Handle LoadWidget(const std::string& path) {
    const void* o = Owner();
    if (!o) return Handle{0};
    std::string full = ClassPath(path);
    UObject* cls = engine::LoadObject(full.c_str());
    if (!cls) { LOGE("ui: LoadWidget: no class %s (is the pak in mod.json?)", full.c_str()); return Handle{0}; }
    SetRooted(cls, true);  // a class loaded in the main menu would be collected on the next map load
    int id = gNextWidget++;
    Loaded& r = gWidgets[id];
    r.cls = cls;
    r.owner = o;
    r.path = full;
    return Handle{id};
}

bool InViewport(UObject* w) {
    bool in = false;
    if (w && engine::IsValid(w)) umg::CallN(w, "IsInViewport", {}, &in, sizeof in);
    return in;
}
bool WgtVisible(Handle* h) {
    Loaded* r = Rec(h->id);
    return r && r->world == engine::World() && InViewport(r->obj);
}
void WgtShow(int z, Handle* h) {
    Loaded* r = Rec(h->id);
    if (!r) return;
    r->shown = true;
    r->z = z;
    UObject* w = Ensure(*r);
    if (w && !InViewport(w)) umg::Call1(w, "AddToViewport", int32_t(z));
}
void WgtHide(Handle* h) {
    Loaded* r = Rec(h->id);
    if (r) r->shown = false;
    if (r && r->obj && engine::IsValid(r->obj)) umg::CallN(r->obj, "RemoveFromParent", {});
}
void WgtToggle(Handle* h) { WgtVisible(h) ? WgtHide(h) : WgtShow(500, h); }
bool WgtValid(Handle* h) { Loaded* r = Rec(h->id); return r && engine::IsValid(r->cls); }
bool WgtHas(const std::string& name, Handle* h) {
    Loaded* r = Rec(h->id);
    UObject* w = r ? Ensure(*r) : nullptr;
    return w && ChildOf(w, name);
}
UObject* Named(Loaded* r, const std::string& name) {  // for reads; logs a wrong name
    UObject* w = r ? Ensure(*r) : nullptr;
    UObject* c = w ? ChildOf(w, name) : nullptr;
    if (w && !c) LOGE("ui: %s has no child '%s'", r->path.c_str(), name.c_str());
    return c;
}
void WgtOnClick(const std::string& name, asIScriptFunction* fn, Handle* h) {
    Loaded* r = Rec(h->id);
    Callback* c = Keep(fn, Owner());  // keeps the reference (released on unload) in any case
    if (!r) return;
    r->clicks[name] = c;
    if (Named(r, name)) ApplyClick(*r, name);
}
void WgtSetText(const std::string& name, const std::string& t, Handle* h) {
    Loaded* r = Rec(h->id);
    if (!r) return;
    r->texts[name] = t;
    if (Named(r, name)) ApplyText(r->obj, name, t);
}
std::string WgtGetText(const std::string& name, Handle* h) {
    UObject* t = TextOf(Named(Rec(h->id), name));
    return t ? umg::GetText(t, "GetText") : std::string();
}
void WgtSetVisible(const std::string& name, bool v, Handle* h) {
    Loaded* r = Rec(h->id);
    if (!r) return;
    r->visible[name] = v;
    if (Named(r, name)) ApplyVisible(r->obj, name, v);
}
void WgtSetEnabled(const std::string& name, bool v, Handle* h) {
    Loaded* r = Rec(h->id);
    if (!r) return;
    r->enabled[name] = v;
    if (Named(r, name)) ApplyEnabled(r->obj, name, v);
}
// Paths for ark::FindObject, to reach anything else of the widget through reflection.
std::string WgtPath(Handle* h) {
    Loaded* r = Rec(h->id);
    UObject* w = r ? Ensure(*r) : nullptr;
    return w ? engine::Path(w) : std::string();
}
std::string WgtChildPath(const std::string& name, Handle* h) {
    UObject* c = Named(Rec(h->id), name);
    return c ? engine::Path(c) : std::string();
}

void DropWidgets(const void* owner) {
    for (auto it = gWidgets.begin(); it != gWidgets.end();) {
        if (it->second.owner != owner) { ++it; continue; }
        Release(it->second);
        if (engine::IsValid(it->second.cls)) SetRooted(it->second.cls, false);
        it = gWidgets.erase(it);
    }
}

void R(int r, const char* what) {
    if (r < 0) LOGE("ui: script registration %s failed (%d)", what, r);
}

}  // namespace

void Tick() {
    UObject* world = engine::World();
    if (!world || !engine::LocalPlayerController()) return;  // still loading
    for (auto& it : gWidgets) {
        Loaded& r = it.second;
        if (!r.shown || (r.world == world && InViewport(r.obj))) continue;
        if (UObject* w = Ensure(r)) umg::Call1(w, "AddToViewport", int32_t(r.z));
    }
}

void RemoveOwner(const void* owner) {
    DropWidgets(owner);
    for (auto& c : gCallbacks)
        if (c->owner == owner && c->fn) {
            c->fn->Release();
            c->fn = nullptr;  // the record stays: the UI may still hold its address until RemoveOwner below
        }
    for (auto it = gValues.begin(); it != gValues.end();)
        it = it->second->owner == owner ? gValues.erase(it) : std::next(it);
}

void Register(asIScriptEngine* e) {
    E = e;
    R(e->SetDefaultNamespace("UI"), "namespace");
    R(e->RegisterFuncdef("void ClickFn()"), "ClickFn");
    R(e->RegisterFuncdef("void CheckFn(bool)"), "CheckFn");
    R(e->RegisterFuncdef("void NumberFn(float)"), "NumberFn");
    R(e->RegisterFuncdef("void DrawFn(float, float)"), "DrawFn");
    R(e->RegisterFuncdef("bool TouchFn(int, int, float, float)"), "TouchFn");
    R(e->RegisterFuncdef("void ChoiceFn(int)"), "ChoiceFn");
    R(e->RegisterFuncdef("void TextFn(const string &in)"), "TextFn");
    R(e->RegisterEnum("Anchor"), "Anchor");
    R(e->RegisterEnumValue("Anchor", "Center", 0), "Center");
    R(e->RegisterEnumValue("Anchor", "Left", 1), "Left");
    R(e->RegisterEnumValue("Anchor", "Right", 2), "Right");
    asQWORD pod = asOBJ_VALUE | asOBJ_POD | asOBJ_APP_CLASS_C | asOBJ_APP_CLASS_ALLINTS;
    R(e->RegisterObjectType("Control", sizeof(Handle), pod), "Control");
    R(e->RegisterObjectBehaviour("Control", asBEHAVE_CONSTRUCT, "void f()", asFUNCTION(HandleDefault), asCALL_CDECL_OBJLAST), "Control()");
    R(e->RegisterObjectMethod("Control", "void set_Text(const string &in) property", asFUNCTION(CtlSetText), asCALL_CDECL_OBJLAST), "Text");
    R(e->RegisterObjectMethod("Control", "bool get_On() const property", asFUNCTION(CtlGetOn), asCALL_CDECL_OBJLAST), "On");
    R(e->RegisterObjectMethod("Control", "void set_On(bool) property", asFUNCTION(CtlSetOn), asCALL_CDECL_OBJLAST), "On=");
    R(e->RegisterObjectMethod("Control", "string get_Text() const property", asFUNCTION(CtlGetText), asCALL_CDECL_OBJLAST), "Text get");
    R(e->RegisterObjectMethod("Control", "int get_Index() const property", asFUNCTION(CtlGetIndex), asCALL_CDECL_OBJLAST), "Index");
    R(e->RegisterObjectMethod("Control", "void set_Index(int) property", asFUNCTION(CtlSetIndex), asCALL_CDECL_OBJLAST), "Index=");
    R(e->RegisterObjectMethod("Control", "void set_Visible(bool) property", asFUNCTION(CtlSetVisible), asCALL_CDECL_OBJLAST), "Visible=");
    R(e->RegisterObjectMethod("Control", "void set_Enabled(bool) property", asFUNCTION(CtlSetEnabled), asCALL_CDECL_OBJLAST), "Enabled=");
    R(e->RegisterObjectMethod("Control", "void set_Options(const string &in) property", asFUNCTION(CtlSetOptions), asCALL_CDECL_OBJLAST), "Options=");
    R(e->RegisterObjectMethod("Control", "void Color(float, float, float, float = 1)", asFUNCTION(CtlColor), asCALL_CDECL_OBJLAST), "Color");
    R(e->RegisterObjectMethod("Control", "void ResetColor()", asFUNCTION(CtlResetColor), asCALL_CDECL_OBJLAST), "ResetColor");
    R(e->RegisterObjectMethod("Control", "void Remove()", asFUNCTION(CtlRemove), asCALL_CDECL_OBJLAST), "Remove");
    R(e->RegisterObjectMethod("Control", "float get_Value() const property", asFUNCTION(CtlGetValue), asCALL_CDECL_OBJLAST), "Value");
    R(e->RegisterObjectMethod("Control", "void set_Value(float) property", asFUNCTION(CtlSetValue), asCALL_CDECL_OBJLAST), "Value=");
    R(e->RegisterObjectType("Window", sizeof(Handle), pod), "Window");
    R(e->RegisterObjectBehaviour("Window", asBEHAVE_CONSTRUCT, "void f()", asFUNCTION(HandleDefault), asCALL_CDECL_OBJLAST), "Window()");
    R(e->RegisterObjectBehaviour("Window", asBEHAVE_CONSTRUCT, "void f(const string &in)", asFUNCTION(WindowCtor), asCALL_CDECL_OBJLAST), "Window(title)");
    R(e->RegisterObjectMethod("Window", "Control Label(const string &in)", asFUNCTION(WinLabel), asCALL_CDECL_OBJLAST), "Label");
    R(e->RegisterObjectMethod("Window", "Control Button(const string &in, ClickFn@ = null)", asFUNCTION(WinButton), asCALL_CDECL_OBJLAST), "Button");
    R(e->RegisterObjectMethod("Window", "Control Check(const string &in, bool = false, CheckFn@ = null)", asFUNCTION(WinCheck), asCALL_CDECL_OBJLAST), "Check");
    R(e->RegisterObjectMethod("Window", "Control Number(const string &in, float, float, float = 1, float = 0, NumberFn@ = null)", asFUNCTION(WinNumber), asCALL_CDECL_OBJLAST), "Number");
    R(e->RegisterObjectMethod("Window", "Control Header(const string &in)", asFUNCTION(WinHeader), asCALL_CDECL_OBJLAST), "Header");
    R(e->RegisterObjectMethod("Window", "Control Separator()", asFUNCTION(WinSeparator), asCALL_CDECL_OBJLAST), "Separator");
    R(e->RegisterObjectMethod("Window", "Control Spacer(float = 16)", asFUNCTION(WinSpacer), asCALL_CDECL_OBJLAST), "Spacer");
    R(e->RegisterObjectMethod("Window", "void BeginRow()", asFUNCTION(WinBeginRow), asCALL_CDECL_OBJLAST), "BeginRow");
    R(e->RegisterObjectMethod("Window", "void EndRow()", asFUNCTION(WinEndRow), asCALL_CDECL_OBJLAST), "EndRow");
    R(e->RegisterObjectMethod("Window", "Control Tab(const string &in)", asFUNCTION(WinTab), asCALL_CDECL_OBJLAST), "Tab");
    R(e->RegisterObjectMethod("Window", "Control Choice(const string &in, const string &in, int = 0, ChoiceFn@ = null)", asFUNCTION(WinChoice), asCALL_CDECL_OBJLAST), "Choice");
    R(e->RegisterObjectMethod("Window", "Control Slider(const string &in, float, float, float = 0, float = 0, NumberFn@ = null)", asFUNCTION(WinSlider), asCALL_CDECL_OBJLAST), "Slider");
    R(e->RegisterObjectMethod("Window", "Control Input(const string &in, const string &in = \"\", TextFn@ = null)", asFUNCTION(WinInput), asCALL_CDECL_OBJLAST), "Input");
    R(e->RegisterObjectMethod("Window", "Control Progress(const string &in = \"\", float = 0)", asFUNCTION(WinProgress), asCALL_CDECL_OBJLAST), "Progress");
    R(e->RegisterObjectMethod("Window", "Control Image(const string &in, float = 128, float = 128)", asFUNCTION(WinImage), asCALL_CDECL_OBJLAST), "Image");
    R(e->RegisterObjectMethod("Window", "void Clear()", asFUNCTION(WinClear), asCALL_CDECL_OBJLAST), "Clear");
    R(e->RegisterObjectMethod("Window", "void Layout(float, float = 0, Anchor = UI::Center, bool = false)", asFUNCTION(WinLayout), asCALL_CDECL_OBJLAST), "Layout");
    R(e->RegisterObjectMethod("Window", "int get_ActiveTab() const property", asFUNCTION(WinGetTab), asCALL_CDECL_OBJLAST), "ActiveTab");
    R(e->RegisterObjectMethod("Window", "void set_ActiveTab(int) property", asFUNCTION(WinSetTab), asCALL_CDECL_OBJLAST), "ActiveTab=");
    R(e->RegisterObjectMethod("Window", "void Show()", asFUNCTION(WinShow), asCALL_CDECL_OBJLAST), "Show");
    R(e->RegisterObjectMethod("Window", "void Hide()", asFUNCTION(WinHide), asCALL_CDECL_OBJLAST), "Hide");
    R(e->RegisterObjectMethod("Window", "void Toggle()", asFUNCTION(WinToggle), asCALL_CDECL_OBJLAST), "Toggle");
    R(e->RegisterObjectMethod("Window", "bool get_Visible() const property", asFUNCTION(WinVisible), asCALL_CDECL_OBJLAST), "Visible");
    R(e->RegisterObjectMethod("Window", "void set_Title(const string &in) property", asFUNCTION(WinSetTitle), asCALL_CDECL_OBJLAST), "Title");
    R(e->RegisterGlobalFunction("Control Toggle(const string &in, bool = false)", asFUNCTION(PanelToggle), asCALL_CDECL), "Toggle");
    R(e->RegisterGlobalFunction("void OnDraw(DrawFn@)", asFUNCTION(OnDraw), asCALL_CDECL), "OnDraw");
    R(e->RegisterGlobalFunction("void OnTouch(TouchFn@)", asFUNCTION(OnTouch), asCALL_CDECL), "OnTouch");
    R(e->RegisterGlobalFunction("void DrawRect(float, float, float, float, float = 0, float = 0, float = 0, float = 0.6f)", asFUNCTION(DrawRect), asCALL_CDECL), "DrawRect");
    R(e->RegisterGlobalFunction("void DrawText(const string &in, float, float, float = 1, float = 1, float = 1, float = 1)", asFUNCTION(DrawText), asCALL_CDECL), "DrawText");
    R(e->RegisterObjectType("Widget", sizeof(Handle), pod), "Widget");
    R(e->RegisterObjectBehaviour("Widget", asBEHAVE_CONSTRUCT, "void f()", asFUNCTION(HandleDefault), asCALL_CDECL_OBJLAST), "Widget()");
    R(e->RegisterGlobalFunction("Widget LoadWidget(const string &in)", asFUNCTION(LoadWidget), asCALL_CDECL), "LoadWidget");
    R(e->RegisterObjectMethod("Widget", "void Show(int = 500)", asFUNCTION(WgtShow), asCALL_CDECL_OBJLAST), "W.Show");
    R(e->RegisterObjectMethod("Widget", "void Hide()", asFUNCTION(WgtHide), asCALL_CDECL_OBJLAST), "W.Hide");
    R(e->RegisterObjectMethod("Widget", "void Toggle()", asFUNCTION(WgtToggle), asCALL_CDECL_OBJLAST), "W.Toggle");
    R(e->RegisterObjectMethod("Widget", "bool get_Visible() property", asFUNCTION(WgtVisible), asCALL_CDECL_OBJLAST), "W.Visible");
    R(e->RegisterObjectMethod("Widget", "bool get_Valid() property", asFUNCTION(WgtValid), asCALL_CDECL_OBJLAST), "W.Valid");
    R(e->RegisterObjectMethod("Widget", "bool Has(const string &in)", asFUNCTION(WgtHas), asCALL_CDECL_OBJLAST), "W.Has");
    R(e->RegisterObjectMethod("Widget", "void OnClick(const string &in, ClickFn@)", asFUNCTION(WgtOnClick), asCALL_CDECL_OBJLAST), "W.OnClick");
    R(e->RegisterObjectMethod("Widget", "void SetText(const string &in, const string &in)", asFUNCTION(WgtSetText), asCALL_CDECL_OBJLAST), "W.SetText");
    R(e->RegisterObjectMethod("Widget", "string GetText(const string &in)", asFUNCTION(WgtGetText), asCALL_CDECL_OBJLAST), "W.GetText");
    R(e->RegisterObjectMethod("Widget", "void SetVisible(const string &in, bool)", asFUNCTION(WgtSetVisible), asCALL_CDECL_OBJLAST), "W.SetVisible");
    R(e->RegisterObjectMethod("Widget", "void SetEnabled(const string &in, bool)", asFUNCTION(WgtSetEnabled), asCALL_CDECL_OBJLAST), "W.SetEnabled");
    R(e->RegisterObjectMethod("Widget", "string get_Path() property", asFUNCTION(WgtPath), asCALL_CDECL_OBJLAST), "W.Path");
    R(e->RegisterObjectMethod("Widget", "string PathOf(const string &in)", asFUNCTION(WgtChildPath), asCALL_CDECL_OBJLAST), "W.PathOf");
    R(e->SetDefaultNamespace(""), "namespace");
}

}  // namespace scriptui
