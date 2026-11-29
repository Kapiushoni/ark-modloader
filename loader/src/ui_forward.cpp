#include "arkml_services.h"
#include "mods.h"
#include "ui.h"

namespace ui {
namespace {
const ArkUiService* Ui() { return static_cast<const ArkUiService*>(mods::Service("arkml.ui")); }
}  // namespace

void AddDraw(ArkDrawFn fn, void* user, const void* owner) { if (auto* u = Ui()) u->add_draw(fn, user, owner); }
void AddTouch(ArkTouchFn fn, void* user, const void* owner) { if (auto* u = Ui()) u->add_touch(fn, user, owner); }
void AddToggle(const char* label, int* value, const void* owner) { if (auto* u = Ui()) u->add_toggle(label, value, owner); }
void RemoveOwner(const void* owner) { if (auto* u = Ui()) u->remove_owner(owner); }
int NewWindow(const char* title, const void* owner) { auto* u = Ui(); return u ? u->new_window(title, owner) : 0; }
int AddLabel(int w, const char* text) { auto* u = Ui(); return u ? u->add_label(w, text) : 0; }
int AddButton(int w, const char* text, ArkUiFn fn, void* user) { auto* u = Ui(); return u ? u->add_button(w, text, fn, user) : 0; }
int AddCheck(int w, const char* label, int* v, ArkUiChangedFn fn, void* user) {
    auto* u = Ui();
    return u ? u->add_check(w, label, v, fn, user) : 0;
}
int AddNumber(int w, const char* label, float* v, float mn, float mx, float step, ArkUiChangedFn fn, void* user) {
    auto* u = Ui();
    return u ? u->add_number(w, label, v, mn, mx, step, fn, user) : 0;
}
void SetText(int id, const char* text) { if (auto* u = Ui()) u->set_text(id, text); }
void ShowWindow(int w, int mode) { if (auto* u = Ui()) u->show_window(w, mode); }
bool WindowVisible(int w) { auto* u = Ui(); return u && u->window_visible(w); }
void DrawRect(float x, float y, float w, float h, float r, float g, float b, float a) { if (auto* u = Ui()) u->draw_rect(x, y, w, h, r, g, b, a); }
void DrawText(const char* s, float x, float y, float sc, float r, float g, float b) { if (auto* u = Ui()) u->draw_text(s, x, y, sc, r, g, b); }

}  // namespace ui
