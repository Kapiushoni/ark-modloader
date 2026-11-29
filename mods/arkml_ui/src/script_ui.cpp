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
// Windows and controls are small values holding an id: copying them is fine; when the mod
// unloads, everything it created goes away and stale ids are ignored.
#include "script_ui.h"

#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "log.h"
#include "shim.h"
#include "ui.h"

namespace scriptui {
namespace {

asIScriptEngine* E = nullptr;

struct Callback {
    asIScriptFunction* fn;
    const void* owner;
};
struct Value {           // storage behind a check / number / toggle
    int i = 0;
    float f = 0;
    const void* owner;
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
void WinShow(Handle* w) { ui::ShowWindow(w->id, 1); }
void WinHide(Handle* w) { ui::ShowWindow(w->id, 0); }
void WinToggle(Handle* w) { ui::ShowWindow(w->id, -1); }
bool WinVisible(Handle* w) { return ui::WindowVisible(w->id); }
void WinSetTitle(const std::string& t, Handle* w) { ui::SetText(w->id, t.c_str()); }

void CtlSetText(const std::string& t, Handle* c) { if (c->id > 0) ui::SetText(c->id, t.c_str()); }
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

void R(int r, const char* what) {
    if (r < 0) LOGE("ui: script registration %s failed (%d)", what, r);
}

}  // namespace

void RemoveOwner(const void* owner) {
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
    asQWORD pod = asOBJ_VALUE | asOBJ_POD | asOBJ_APP_CLASS_C | asOBJ_APP_CLASS_ALLINTS;
    R(e->RegisterObjectType("Control", sizeof(Handle), pod), "Control");
    R(e->RegisterObjectBehaviour("Control", asBEHAVE_CONSTRUCT, "void f()", asFUNCTION(HandleDefault), asCALL_CDECL_OBJLAST), "Control()");
    R(e->RegisterObjectMethod("Control", "void set_Text(const string &in) property", asFUNCTION(CtlSetText), asCALL_CDECL_OBJLAST), "Text");
    R(e->RegisterObjectMethod("Control", "bool get_On() const property", asFUNCTION(CtlGetOn), asCALL_CDECL_OBJLAST), "On");
    R(e->RegisterObjectMethod("Control", "void set_On(bool) property", asFUNCTION(CtlSetOn), asCALL_CDECL_OBJLAST), "On=");
    R(e->RegisterObjectMethod("Control", "float get_Value() const property", asFUNCTION(CtlGetValue), asCALL_CDECL_OBJLAST), "Value");
    R(e->RegisterObjectMethod("Control", "void set_Value(float) property", asFUNCTION(CtlSetValue), asCALL_CDECL_OBJLAST), "Value=");
    R(e->RegisterObjectType("Window", sizeof(Handle), pod), "Window");
    R(e->RegisterObjectBehaviour("Window", asBEHAVE_CONSTRUCT, "void f()", asFUNCTION(HandleDefault), asCALL_CDECL_OBJLAST), "Window()");
    R(e->RegisterObjectBehaviour("Window", asBEHAVE_CONSTRUCT, "void f(const string &in)", asFUNCTION(WindowCtor), asCALL_CDECL_OBJLAST), "Window(title)");
    R(e->RegisterObjectMethod("Window", "Control Label(const string &in)", asFUNCTION(WinLabel), asCALL_CDECL_OBJLAST), "Label");
    R(e->RegisterObjectMethod("Window", "Control Button(const string &in, ClickFn@ = null)", asFUNCTION(WinButton), asCALL_CDECL_OBJLAST), "Button");
    R(e->RegisterObjectMethod("Window", "Control Check(const string &in, bool = false, CheckFn@ = null)", asFUNCTION(WinCheck), asCALL_CDECL_OBJLAST), "Check");
    R(e->RegisterObjectMethod("Window", "Control Number(const string &in, float, float, float = 1, float = 0, NumberFn@ = null)", asFUNCTION(WinNumber), asCALL_CDECL_OBJLAST), "Number");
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
    R(e->SetDefaultNamespace(""), "namespace");
}

}  // namespace scriptui
