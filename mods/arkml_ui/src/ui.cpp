#include "ui.h"
#include "script_ui.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <cstring>
#include <memory>
#include <map>
#include <mutex>

#include "dispatch.h"
#include "engine.h"
#include "hook.h"
#include "i18n.h"
#include "log.h"
#include "shim.h"
#include "texture.h"
#include "umg.h"

namespace ui {
namespace {

using engine::UObject;
using ue4::At;

// ------------------------------------------------------------------ HUD drawing for mods (UFunctions)
UObject *gDrawRectFn, *gDrawTextFn;
int oRectColor, oRectX, oRectY, oRectW, oRectH;
int oTxt, oTxtColor, oTxtX, oTxtY, oTxtFont, oTxtScale, oTxtScalePos;
int oCanvas = -1, oSizeX = -1, oSizeY = -1;
UObject* gHud = nullptr;  // set while drawing
float gW = 0, gH = 0;

// ------------------------------------------------------------------ registrations
struct Draw { ArkDrawFn fn; void* user; const void* owner; };
struct Touch { ArkTouchFn fn; void* user; const void* owner; };
struct Toggle { std::string label; int* value; const void* owner; };
std::mutex gMu;
std::vector<Draw> gDraws;
std::vector<Touch> gTouches;
std::vector<Toggle> gToggles;

// ------------------------------------------------------------------ overlay (UMG widgets)
// Overlay tree on the game viewport (rooted, shown again after every map load):
//   gRoot CanvasPanel
//     mod windows: one Frame each, built on first show
//     gStyleBtn, gStyleText, gStyleScroll  hidden copies of the main menu's EXIT button, its label and the
//                patch-notes scroll box: the overlay reuses their look
// Only one frame is open at a time (the panel or one window).
UObject *gRoot, *gStyleBtn, *gStyleText, *gStyleScroll;
UObject* gShownWorld = nullptr;
bool gUmgReady = false;


struct Action {
    enum Kind { Nothing, CloseWindow, Click, Flip, Step, Choose, Tab, External } kind = Nothing;
    ArkUiFn fn = nullptr;  // External: a button of another mod (on_click)
    void* user = nullptr;
    const void* owner = nullptr;
    int id = 0;     // window / control id
    float dir = 0;  // Step / Choose: -1 / +1; Tab: its index
};
std::map<UObject*, Action> gActions;  // button -> what a tap on it does
std::vector<Action> gPending;         // taps, applied on the next tick (never inside Slate's click)

constexpr float kPanelWidth = 820;
const float kOn[4] = {0.45f, 1.f, 0.45f, 1}, kOff[4] = {1.f, 0.45f, 0.45f, 1};
const float kAccent[4] = {0.55f, 0.85f, 1.f, 1}, kDim[4] = {0.62f, 0.66f, 0.7f, 1};

// ------------------------------------------------------------------ theme (arkml.ui SETTINGS)
struct Theme {
    float opacity = 0.92f;   // window background
    float textScale = 1.f;   // every font size
    bool operator!=(const Theme& o) const { return opacity != o.opacity || textScale != o.textScale; }
} gTheme;

Theme ReadTheme() {
    Theme t;
    t.opacity = std::min(1.f, std::max(0.2f, shim::api->config_float("window_opacity", 0.92f)));
    t.textScale = std::min(1.6f, std::max(0.6f, shim::api->config_float("text_scale", 1.f)));
    return t;
}
int FS(int size) { return std::max(8, int(float(size) * gTheme.textScale + 0.5f)); }

UObject* NewText(const char* text, int size) {
    UObject* t = umg::New(umg::Class("TextBlock"), gStyleText);
    umg::SetVisibility(t, umg::Vis::HitTestInvisible);  // the style copy is hidden; taps go to the button
    umg::SetFontSize(t, FS(size));
    umg::SetText(t, text);
    return t;
}

UObject* NewButton() {
    UObject* b = umg::New(umg::Class("Button"), gStyleBtn);
    umg::SetVisibility(b, umg::Vis::Visible);  // the style copy is hidden
    umg::SetPreciseTap(b);
    return b;
}

UObject* SizeBox(UObject* child, float w, float h) {  // fixed width and/or height (0 = free)
    UObject* box = umg::New(umg::Class("SizeBox"));
    if (w > 0) umg::Call1(box, "SetWidthOverride", w);
    if (h > 0) umg::Call1(box, "SetHeightOverride", h);
    if (child) umg::AddChild(box, child);
    return box;
}

UObject* Panel(float alpha) {  // dark background for rows that are not buttons (slider, input, bar)
    UObject* b = umg::New(umg::Class("Border"));
    umg::SetBorderColor(b, 0.06f, 0.11f, 0.15f, alpha);
    umg::SetBorderPadding(b, 24, 8, 24, 10);
    return b;
}

// A window: invisible Button (swallows taps between rows) -> Border -> VerticalBox
// [ header: title + X ] [ tab strip ] [ scroll box -> list ]. Added to gRoot hidden.
struct Frame {
    UObject *host = nullptr, *scroll = nullptr, *title = nullptr, *close = nullptr, *tabs = nullptr;
    float listWidth = kPanelWidth - 2 * 24 - 12;  // minus border padding and scroll bar
};

Frame BuildFrame(const char* title, float width, float height, int anchor) {
    using namespace umg;
    Frame f;
    f.host = New(Class("Button"));
    SetButtonColor(f.host, 0, 0, 0, 0);
    UObject* border = New(Class("Border"));
    SetBorderColor(border, 0.01f, 0.03f, 0.05f, gTheme.opacity);
    SetBorderPadding(border, 24, 16, 24, 24);
    UObject* box = New(Class("VerticalBox"));

    UObject* header = New(Class("HorizontalBox"));
    f.title = NewText(title, 40);
    UObject* s = AddChild(header, f.title);
    SetFill(s, 1);
    SetAlign(s, HLeft, VCenter);
    f.close = NewButton();
    AddChild(f.close, NewText("  X  ", 34));
    if (!gStyleBtn) SetButtonColor(f.close, 0.35f, 0.1f, 0.1f, 1);
    SetAlign(AddChild(header, f.close), HRight, VCenter);
    SetPadding(AddChild(box, header), 0, 0, 0, 12);

    f.tabs = New(Class("HorizontalBox"));
    SetPadding(AddChild(box, f.tabs), 0, 0, 0, 10);
    SetVisibility(f.tabs, Vis::Collapsed);

    // UMG's ScrollBox lays its content out with no width in this build; ARK's ScrollBoxAutoSize works.
    f.scroll = gStyleScroll ? New(reinterpret_cast<UObject*>(gStyleScroll->ClassPrivate), gStyleScroll)
                            : New(Class("ScrollBox"));
    SetVisibility(f.scroll, Vis::Visible);
    SetFill(AddChild(box, f.scroll), 1);
    AddChild(border, box);
    s = AddChild(f.host, border);
    SetPadding(s, 0, 0, 0, 0);
    SetAlign(s, HFill, VFill);

    float w = width > 0 ? width : kPanelWidth;
    f.listWidth = w - 2 * 24 - 12;
    float ax = anchor == 1 ? 0.f : anchor == 2 ? 1.f : 0.5f;
    float x = anchor == 1 ? 20.f : anchor == 2 ? -20.f : 0.f;
    s = AddChild(gRoot, f.host);
    if (height > 0) SetCanvasLayout(s, ax, 0.5f, ax, 0.5f, x, 0, w, height, ax, 0.5f);  // centred vertically
    else SetCanvasLayout(s, ax, 0, ax, 1, x, 40, w, 40, ax, 0);                        // full height
    SetVisibility(f.host, Vis::Collapsed);
    return f;
}

// Puts a fully built list into a frame. Lists are always built first and attached last: widgets
// added to a scroll box's content after it is on screen get no width in this engine build.
void SetList(const Frame& f, UObject* list) {
    umg::ClearChildren(f.scroll);
    UObject* width = umg::New(umg::Class("SizeBox"));  // the scroll box sizes content to its own width
    // Exactly the list width: long texts are wrapped / clipped instead of widening the list.
    umg::Call1(width, "SetWidthOverride", f.listWidth);
    umg::AddChild(width, list);
    umg::AddChild(f.scroll, width);
}

// One tappable row: [ name (+ note) ........ STATE ]
struct Row { UObject *button = nullptr, *state = nullptr, *name = nullptr; std::string shown; };

void SetState(Row& r, const char* state, const float* color) {
    if (r.shown == state) return;
    umg::SetText(r.state, state);
    umg::SetTextColor(r.state, color[0], color[1], color[2], color[3]);
    r.shown = state;
}
void SetOnOff(Row& r, bool on) {
    SetState(r, i18n::Tr(on ? "ON" : "OFF").c_str(), on ? kOn : kOff);
    if (!gStyleBtn) umg::SetButtonColor(r.button, on ? 0.15f : 0.2f, on ? 0.45f : 0.2f, on ? 0.25f : 0.22f, 1);
}

Row MakeRow(const std::string& name, const std::string& note, bool big, float stateWidth = 240) {
    Row r;
    r.button = NewButton();
    UObject* line = umg::New(umg::Class("HorizontalBox"));
    UObject* texts = umg::New(umg::Class("VerticalBox"));
    r.name = NewText(name.c_str(), big ? 30 : 24);
    umg::AddChild(texts, r.name);
    if (!note.empty()) {
        UObject* n = NewText(note.c_str(), 16);
        umg::SetTextColor(n, 1, 0.8f, 0.3f);
        umg::AddChild(texts, n);
    }
    UObject* s = umg::AddChild(line, texts);
    umg::SetFill(s, 1);
    umg::SetAlign(s, umg::HLeft, umg::VCenter);
    // Fixed-width state column, text left-aligned in it: Cyrillic is drawn with a fallback font that
    // is wider than the engine measures, so right-aligned text would run past the row's edge.
    r.state = NewText("", big ? 30 : 24);
    UObject* cell = SizeBox(nullptr, stateWidth, 0);
    umg::SetAlign(umg::AddChild(cell, r.state), umg::HLeft, umg::VCenter);
    s = umg::AddChild(line, cell);
    umg::SetAlign(s, umg::HRight, umg::VCenter);
    umg::SetPadding(s, 24, 0, 0, 0);
    s = umg::AddChild(r.button, line);
    umg::SetAlign(s, umg::HFill, umg::VCenter);
    umg::SetPadding(s, 24, 10, 24, 10);
    return r;
}

// ------------------------------------------------------------------ Android text dialog
// UE4 on Android edits text in a system dialog and copies every keystroke into the widget; the
// dialog's OK / Cancel reaches the engine through this JNI entry point.
std::atomic<uint32_t> gKeyboardCommits{0};
bool gKeyboardHooked = false;
void (*gOrigKeyboardResult)(void*, void*, uint8_t, void*) = nullptr;
void HookedKeyboardResult(void* env, void* thiz, uint8_t update, void* contents) {
    gOrigKeyboardResult(env, thiz, update, contents);
    ++gKeyboardCommits;
}

// ------------------------------------------------------------------ mod windows (model)
struct Control {
    enum Kind { Label, Button, Check, Number, Header, Separator, Spacer, RowBegin, RowEnd, Tab, Choice, Slider,
                Input, Progress, Image } kind = Label;
    int window = 0;
    std::string text;              // label / title
    ArkUiFn click = nullptr;
    ArkUiChangedFn changed = nullptr;
    ArkUiTextFn textChanged = nullptr;
    void* user = nullptr;
    int* check = nullptr;          // Check: 0/1; Choice: index
    float* number = nullptr;       // Number / Slider
    const float* progress = nullptr;
    char* buf = nullptr;           // Input
    int bufSize = 0;
    float min = 0, max = 0, step = 1;
    std::vector<std::string> options;
    std::string path;              // Image (relative to the mod folder, or absolute)
    float w = 0, h = 0;            // Image size / Spacer height
    bool visible = true, enabled = true;
    float color[4] = {1, 1, 1, -1};  // text color; color[3] < 0: the default one
    // widgets (game thread)
    UObject* root = nullptr;       // what visibility / enabled apply to
    umg::Vis rootVis = umg::Vis::Visible;
    UObject* textW = nullptr;      // the text a color applies to
    UObject* valueW = nullptr;     // value text (number, choice, slider, progress percent)
    UObject* widget = nullptr;     // slider / editable text / progress bar
    std::string shownText, shownValue;
    float shownNum = NAN;
    float shownNorm = NAN;         // Slider: the widget's 0..1 value as last seen / set
    uint32_t seenCommit = 0;       // Input: keyboard dialogs closed when its text was last in sync
    bool shownVisible = true, shownEnabled = true;
    float shownColor[4] = {1, 1, 1, -1};
    Row row;
};
struct Window {
    std::string title;
    const void* owner = nullptr;
    std::vector<int> controls;
    int version = 0;  // bumped when controls are added / removed
    bool open = false;
    bool listed = true;  // shown as "OPEN >" under its mod (not the loader's SETTINGS windows)
    float width = 0, height = 0;
    int anchor = 0;
    bool floating = false;
    int layout = 0;   // bumped by window_layout: the frame is built again
    int tab = 0;      // active tab
    // widgets (game thread)
    Frame frame;
    int builtVersion = -1, builtTab = -1, builtLayout = -1;
    bool shown = false;
    std::string shownTitle;
    std::vector<UObject*> buttons;  // with an entry in gActions (dropped on rebuild)
};
std::map<int, Window> gWindows;   // under gMu
std::map<int, Control> gControls; // under gMu
int gNextId = 1;
std::vector<UObject*> gDeadFrames;  // frames of removed windows, taken off screen on the next tick
bool gClosePanel = false;           // a window was opened (maybe off the game thread): close the panel

// ------------------------------------------------------------------ modal menus (arkml.modmenu ...)
bool gModal = false;  // a menu mod has its screen open: windows stay closed, mod touch handlers wait

bool AnyOpen() {  // a window that takes the screen (floating ones do not)
    if (gModal) return true;
    std::lock_guard<std::mutex> l(gMu);
    for (auto& w : gWindows) if (w.second.open && !w.second.floating) return true;
    return false;
}

void CloseWindows() {
    std::lock_guard<std::mutex> l(gMu);
    for (auto& w : gWindows) w.second.open = false;
}

// ------------------------------------------------------------------ mod windows (widgets)
std::string FormatNumber(float v, float step) {
    int decimals = 0;
    for (float s = step; s > 0 && s < 0.999f && decimals < 4; s *= 10) ++decimals;
    char buf[32];
    snprintf(buf, sizeof buf, "%.*f", decimals, v);
    return buf;
}

std::vector<std::string> SplitOptions(const char* s) {
    std::vector<std::string> out;
    std::string cur;
    for (const char* p = s ? s : ""; *p; ++p) {
        if (*p == '|') { out.push_back(cur); cur.clear(); }
        else cur += *p;
    }
    if (!cur.empty() || !out.empty()) out.push_back(cur);
    return out;
}

// A mod's window text in the current language (its own lang/<language>.txt first).
std::string WT(const std::string& text, const Window& w) { return i18n::Tr(text, w.owner); }

std::string ModDir(const void* owner) {
    ArkModInfo infos[256];
    int n = std::min(shim::loader->mods(infos, 256), 256);
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < infos[i].owner_count; ++k)
            if (infos[i].owners[k] == owner) return infos[i].dir ? infos[i].dir : "";
    return "";
}

UObject* SmallButton(Window& w, const char* text, Action a) {
    UObject* b = NewButton();
    UObject* s = umg::AddChild(b, NewText(text, 30));
    umg::SetAlign(s, umg::HCenter, umg::VCenter);
    umg::SetPadding(s, 22, 6, 22, 6);
    gActions[b] = a;
    w.buttons.push_back(b);
    return b;
}

std::string ChoiceText(const Control& c, const Window& w) {
    if (c.options.empty() || !c.check) return "-";
    int i = std::min(std::max(*c.check, 0), int(c.options.size()) - 1);
    return WT(c.options[i], w);
}

std::string Percent(float v) {
    char b[16];
    snprintf(b, sizeof b, "%d%%", int(std::min(std::max(v, 0.f), 1.f) * 100 + 0.5f));
    return b;
}

// [ label ...... < value > ] / [ label ...... - value + ] on a row-styled background
UObject* StepperRow(Window& w, Control& c, int cid, const std::string& label, const std::string& value,
                    Action::Kind kind, const char* less, const char* more, float cell) {
    UObject* bg = NewButton();
    UObject* line = umg::New(umg::Class("HorizontalBox"));
    c.textW = NewText(label.c_str(), 24);
    UObject* s = umg::AddChild(line, c.textW);
    umg::SetFill(s, 1);
    umg::SetAlign(s, umg::HLeft, umg::VCenter);
    Action a{kind};
    a.id = cid;
    a.dir = -1;
    umg::SetAlign(umg::AddChild(line, SmallButton(w, less, a)), umg::HRight, umg::VCenter);
    c.valueW = NewText(value.c_str(), 26);
    c.shownValue = value;
    UObject* box = SizeBox(nullptr, cell, 0);  // fixed width: the buttons line up row to row
    umg::SetAlign(umg::AddChild(box, c.valueW), umg::HCenter, umg::VCenter);
    umg::SetAlign(umg::AddChild(line, box), umg::HCenter, umg::VCenter);
    a.dir = 1;
    umg::SetAlign(umg::AddChild(line, SmallButton(w, more, a)), umg::HRight, umg::VCenter);
    s = umg::AddChild(bg, line);
    umg::SetAlign(s, umg::HFill, umg::VCenter);
    umg::SetPadding(s, 24, 4, 8, 4);
    return bg;  // a tap on the background itself does nothing
}

// [ label ............ value ] above a widget (slider, bar), on a dark panel
UObject* LabeledPanel(Control& c, const std::string& label, const std::string& value, UObject* widget, float h) {
    UObject* panel = Panel(0.85f);
    UObject* box = umg::New(umg::Class("VerticalBox"));
    if (!label.empty() || !value.empty()) {
        UObject* line = umg::New(umg::Class("HorizontalBox"));
        c.textW = NewText(label.c_str(), 24);
        UObject* s = umg::AddChild(line, c.textW);
        umg::SetFill(s, 1);
        umg::SetAlign(s, umg::HLeft, umg::VCenter);
        c.valueW = NewText(value.c_str(), 24);
        c.shownValue = value;
        UObject* cell = SizeBox(nullptr, 150, 0);
        umg::SetAlign(umg::AddChild(cell, c.valueW), umg::HRight, umg::VCenter);
        umg::SetAlign(umg::AddChild(line, cell), umg::HRight, umg::VCenter);
        umg::AddChild(box, line);
    }
    umg::SetPadding(umg::AddChild(box, SizeBox(widget, 0, h)), 0, 4, 0, 0);
    umg::AddChild(panel, box);
    return panel;
}

// Builds one control's widgets; returns its root (nullptr for layout markers).
UObject* BuildControl(Window& w, Control& c, int cid) {
    Action a;
    a.id = cid;
    const std::string text = WT(c.text, w);
    c.shownText = text;
    c.row = Row{};
    c.textW = c.valueW = c.widget = nullptr;
    c.rootVis = umg::Vis::Visible;
    c.shownNum = c.shownNorm = NAN;
    c.shownVisible = c.shownEnabled = true;
    c.shownColor[3] = -1;
    switch (c.kind) {
        case Control::Label:
            c.textW = NewText(text.c_str(), 24);
            umg::SetProp(c.textW, "AutoWrapText", true);
            c.rootVis = umg::Vis::HitTestInvisible;
            return c.textW;
        case Control::Header:
            c.textW = NewText(text.c_str(), 30);
            umg::SetTextColor(c.textW, kAccent[0], kAccent[1], kAccent[2], kAccent[3]);
            c.rootVis = umg::Vis::HitTestInvisible;
            return c.textW;
        case Control::Separator: {
            UObject* line = umg::New(umg::Class("Border"));
            umg::SetBorderColor(line, 1, 1, 1, 0.18f);
            return SizeBox(line, 0, 2);
        }
        case Control::Spacer: return SizeBox(nullptr, 0, c.h > 0 ? c.h : 16);
        case Control::Button: {
            UObject* b = NewButton();
            c.textW = NewText(text.c_str(), 28);
            UObject* s = umg::AddChild(b, c.textW);
            // short captions centred; long ones (lists of things) from the left, clipped at the right
            umg::SetAlign(s, text.size() > 28 ? umg::HLeft : umg::HCenter, umg::VCenter);
            umg::SetPadding(s, 24, 10, 24, 10);
            a.kind = Action::Click;
            gActions[b] = a;
            w.buttons.push_back(b);
            return b;
        }
        case Control::Check:
            c.row = MakeRow(text, "", false);
            c.textW = c.row.name;
            SetOnOff(c.row, c.check && *c.check);
            a.kind = Action::Flip;
            gActions[c.row.button] = a;
            w.buttons.push_back(c.row.button);
            return c.row.button;
        case Control::Number:
            c.shownNum = c.number ? *c.number : 0;
            return StepperRow(w, c, cid, text, FormatNumber(c.shownNum, c.step), Action::Step, "-", "+", 150);
        case Control::Choice:
            c.shownNum = c.check ? float(*c.check) : 0;
            return StepperRow(w, c, cid, text, ChoiceText(c, w), Action::Choose, "<", ">", 240);
        case Control::Slider: {
            c.widget = umg::New(umg::Class("Slider"));
            float v = c.number ? *c.number : c.min;
            float span = c.max - c.min;
            umg::Call1(c.widget, "SetStepSize", span > 0 ? c.step / span : 0.01f);
            c.shownNorm = span > 0 ? (v - c.min) / span : 0.f;
            umg::Call1(c.widget, "SetValue", c.shownNorm);
            float bar[4] = {0.35f, 0.42f, 0.5f, 1}, handle[4] = {kAccent[0], kAccent[1], kAccent[2], 1};
            umg::Call1(c.widget, "SetSliderBarColor", bar);
            umg::Call1(c.widget, "SetSliderHandleColor", handle);
            float thumb[2] = {30, 30};  // the engine's default thumb is too small for a finger
            umg::SetProp(c.widget, "WidgetStyle.NormalThumbImage.ImageSize", thumb);
            umg::SetProp(c.widget, "WidgetStyle.DisabledThumbImage.ImageSize", thumb);
            umg::SetProp(c.widget, "WidgetStyle.BarThickness", 6.f);
            c.shownNum = v;
            return LabeledPanel(c, text, FormatNumber(v, c.step), c.widget, 44);
        }
        case Control::Progress: {
            c.widget = umg::New(umg::Class("ProgressBar"));
            float v = c.progress ? *c.progress : 0;
            umg::CallN(c.widget, "SetPercent", {umg::A(v), umg::A(int32_t(0))});
            float fill[4] = {kAccent[0] * 0.8f, kAccent[1] * 0.8f, kAccent[2], 1};
            umg::Call1(c.widget, "SetFillColorAndOpacity", fill);
            c.shownNum = v;
            UObject* p = LabeledPanel(c, text, text.empty() ? "" : Percent(v), c.widget, 18);
            c.rootVis = umg::Vis::HitTestInvisible;
            return p;
        }
        case Control::Input: {
            c.widget = umg::New(umg::Class("EditableTextBox"));
            umg::CopyFont(c.widget, "Font", gStyleText, FS(24));
            umg::CopyFont(c.widget, "WidgetStyle", gStyleText, FS(24), true);
            float fg[4] = {1, 1, 1, 1}, bg[4] = {0.16f, 0.22f, 0.28f, 1};
            umg::SetProp(c.widget, "ForegroundColor", fg);
            umg::SetProp(c.widget, "BackgroundColor", bg);
            // 4.17 draws with the style's colors (SlateColor: SpecifiedColor + ColorUseRule 0)
            umg::SetProp(c.widget, "WidgetStyle.BackgroundColor.SpecifiedColor", bg);
            umg::SetProp(c.widget, "WidgetStyle.ForegroundColor.SpecifiedColor", fg);
            umg::SetProp(c.widget, "WidgetStyle.BackgroundColor.ColorUseRule", uint8_t(0));
            umg::SetProp(c.widget, "WidgetStyle.ForegroundColor.ColorUseRule", uint8_t(0));
            umg::SetProp(c.widget, "MinimumDesiredWidth", 200.f);
            umg::SetProp(c.widget, "SelectAllTextWhenFocused", false);
            umg::SetProp(c.widget, "ClearKeyboardFocusOnCommit", true);  // focus gone = committed
            c.shownValue = c.buf ? c.buf : "";
            umg::SetTextProp(c.widget, "SetText", c.shownValue.c_str());
            UObject* panel = Panel(0.85f);
            UObject* line = umg::New(umg::Class("HorizontalBox"));
            if (!text.empty()) {
                c.textW = NewText(text.c_str(), 24);
                UObject* s = umg::AddChild(line, c.textW);
                umg::SetAlign(s, umg::HLeft, umg::VCenter);
                umg::SetPadding(s, 0, 0, 20, 0);
            }
            UObject* s = umg::AddChild(line, c.widget);
            umg::SetFill(s, 1);
            umg::SetAlign(s, umg::HFill, umg::VCenter);
            umg::AddChild(panel, line);
            return panel;
        }
        case Control::Image: {
            std::string path = c.path;
            if (!path.empty() && path[0] != '/') path = ModDir(w.owner) + "/" + path;
            UObject* tex = texture::Load(path);
            if (!tex) {
                c.textW = NewText(("(" + c.path + "?)").c_str(), 20);
                return c.textW;
            }
            UObject* img = umg::New(umg::Class("Image"));
            umg::SetImageTexture(img, tex);
            UObject* box = SizeBox(img, c.w > 0 ? c.w : 128, c.h > 0 ? c.h : 128);
            c.rootVis = umg::Vis::HitTestInvisible;
            return box;
        }
        case Control::RowBegin:
        case Control::RowEnd:
        case Control::Tab: return nullptr;
    }
    return nullptr;
}

// Tabs of a window and the controls of the active one (those before the first tab show on all).
std::vector<int> TabsOf(const Window& w) {
    std::vector<int> tabs;
    for (int cid : w.controls) {
        auto it = gControls.find(cid);
        if (it != gControls.end() && it->second.kind == Control::Tab) tabs.push_back(cid);
    }
    return tabs;
}

std::vector<int> PageOf(const Window& w, int tab) {
    std::vector<int> out;
    int current = -1;  // -1: before the first tab
    for (int cid : w.controls) {
        auto it = gControls.find(cid);
        if (it == gControls.end()) continue;
        if (it->second.kind == Control::Tab) { ++current; continue; }
        if (current == -1 || current == tab) out.push_back(cid);
    }
    return out;
}

void BuildTabStrip(int id, Window& w, const std::vector<int>& tabs) {
    umg::ClearChildren(w.frame.tabs);
    umg::SetVisibility(w.frame.tabs, tabs.empty() ? umg::Vis::Collapsed : umg::Vis::SelfHitTestInvisible);
    for (size_t i = 0; i < tabs.size(); ++i) {
        const Control& t = gControls[tabs[i]];
        bool active = int(i) == w.tab;
        UObject* b = NewButton();
        UObject* txt = NewText(WT(t.text, w).c_str(), 24);
        const float* col = active ? kAccent : kDim;
        umg::SetTextColor(txt, col[0], col[1], col[2], col[3]);
        UObject* s = umg::AddChild(b, txt);
        umg::SetAlign(s, umg::HCenter, umg::VCenter);
        umg::SetPadding(s, 18, 6, 18, 6);
        if (!gStyleBtn) umg::SetButtonColor(b, active ? 0.15f : 0.1f, active ? 0.3f : 0.12f, active ? 0.4f : 0.15f, 1);
        s = umg::AddChild(w.frame.tabs, b);
        umg::SetFill(s, 1);
        umg::SetPadding(s, i ? 6 : 0, 0, 0, 0);
        Action a{Action::Tab};
        a.id = id;
        a.dir = float(i);
        gActions[b] = a;
        w.buttons.push_back(b);
    }
}

void BuildWindowList(int id, Window& w) {  // gMu held
    for (UObject* b : w.buttons) gActions.erase(b);
    w.buttons.clear();
    std::vector<int> tabs = TabsOf(w);
    if (w.tab >= int(tabs.size())) w.tab = tabs.empty() ? 0 : int(tabs.size()) - 1;
    if (w.tab < 0) w.tab = 0;
    BuildTabStrip(id, w, tabs);

    UObject* list = umg::New(umg::Class("VerticalBox"));
    UObject* row = nullptr;  // between RowBegin and RowEnd
    int inRow = 0;
    int count = 0;
    for (int cid : PageOf(w, w.tab)) {
        Control& c = gControls[cid];
        c.root = nullptr;
        if (c.kind == Control::RowBegin) {
            row = umg::New(umg::Class("HorizontalBox"));
            umg::SetPadding(umg::AddChild(list, row), 0, 10, 8, 0);
            c.root = row;
            c.rootVis = umg::Vis::SelfHitTestInvisible;
            inRow = 0;
            continue;
        }
        if (c.kind == Control::RowEnd) { row = nullptr; continue; }
        UObject* root = BuildControl(w, c, cid);
        if (!root) continue;
        c.root = root;
        ++count;
        if (row) {
            UObject* s = umg::AddChild(row, root);
            umg::SetFill(s, 1);
            umg::SetAlign(s, umg::HFill, umg::VCenter);
            umg::SetPadding(s, inRow++ ? 8 : 0, 0, 0, 0);
            continue;
        }
        UObject* s = umg::AddChild(list, root);
        switch (c.kind) {
            case Control::Label: umg::SetPadding(s, 8, 10, 8, 2); break;
            case Control::Header: umg::SetPadding(s, 4, 18, 8, 2); break;
            case Control::Separator: umg::SetPadding(s, 0, 10, 8, 6); break;
            case Control::Spacer: break;
            case Control::Image: umg::SetAlign(s, umg::HCenter, umg::VCenter); umg::SetPadding(s, 0, 10, 8, 0); break;
            case Control::Button: umg::SetPadding(s, 0, 10, 8, 0); break;
            default: umg::SetPadding(s, 0, 4, 8, 0); break;
        }
    }
    if (!count) umg::AddChild(list, NewText(i18n::Tr("(empty)").c_str(), 24));
    SetList(w.frame, list);
    w.builtVersion = w.version;
    w.builtTab = w.tab;
}

struct Fire {  // a mod callback, called after gMu is released
    ArkUiChangedFn changed = nullptr;
    ArkUiTextFn text = nullptr;
    void* user = nullptr;
    float value = 0;
    std::string str;
};

// Values the mod changed -> widgets; what the user did on sliders and inputs -> the mod.
void RefreshWindowValues(Window& w, bool all, std::vector<Fire>& fire) {  // gMu held
    if (all) {
        std::string title = WT(w.title, w);
        if (w.shownTitle != title) { umg::SetText(w.frame.title, title.c_str()); w.shownTitle = title; }
    }
    for (int cid : PageOf(w, w.tab)) {
        auto it = gControls.find(cid);
        if (it == gControls.end() || !it->second.root) continue;
        Control& c = it->second;
        // user input, every frame
        if (c.kind == Control::Slider && c.widget && c.number) {
            float span = c.max - c.min;
            float raw = umg::GetFloat(c.widget, "GetValue");  // 0..1
            // Moved by the user (not just a value of the mod's that is off the step grid)?
            if (std::isnan(c.shownNorm) || std::fabs(raw - c.shownNorm) > 1e-4f) {
                float v = c.min + raw * span;
                if (c.step > 0) v = c.min + std::round((v - c.min) / c.step) * c.step;
                v = std::min(std::max(v, c.min), c.max);
                c.shownNorm = raw;
                if (std::fabs(v - c.shownNum) > c.step * 0.01f) {  // dragged
                    *c.number = c.shownNum = v;
                    fire.push_back(Fire{c.changed, nullptr, c.user, v, {}});
                }
            }
            if (*c.number != c.shownNum) {  // set by the mod
                c.shownNum = *c.number;
                c.shownNorm = span > 0 ? (c.shownNum - c.min) / span : 0.f;
                umg::Call1(c.widget, "SetValue", c.shownNorm);
            }
            std::string t = FormatNumber(c.shownNum, c.step);
            if (c.valueW && t != c.shownValue) { umg::SetText(c.valueW, t.c_str()); c.shownValue = t; }
        }
        if (c.kind == Control::Input && c.widget && c.buf) {
            std::string typed = umg::GetText(c.widget, "GetText");
            // On Android the text changes live while the system dialog is open: report it once the
            // dialog was closed (OK / Cancel), or right away where there is no such dialog.
            bool editing = gKeyboardHooked && c.seenCommit == gKeyboardCommits.load();
            if (typed == c.shownValue) c.seenCommit = gKeyboardCommits.load();
            if (editing && typed != c.shownValue) {
            } else if (typed != c.shownValue) {  // typed
                c.shownValue = typed;
                c.seenCommit = gKeyboardCommits.load();
                snprintf(c.buf, size_t(c.bufSize), "%s", typed.c_str());
                fire.push_back(Fire{nullptr, c.textChanged, c.user, 0, typed});
            } else if (c.shownValue != c.buf) {  // set by the mod
                c.shownValue = c.buf;
                umg::SetTextProp(c.widget, "SetText", c.buf);
            }
        }
        if (!all) continue;
        if (c.visible != c.shownVisible) {
            umg::SetVisibility(c.root, c.visible ? c.rootVis : umg::Vis::Collapsed);
            c.shownVisible = c.visible;
        }
        if (c.enabled != c.shownEnabled) {
            umg::Call1(c.root, "SetIsEnabled", c.enabled);
            c.shownEnabled = c.enabled;
        }
        if (c.textW && std::memcmp(c.color, c.shownColor, sizeof c.color) != 0) {
            if (c.color[3] >= 0) umg::SetTextColor(c.textW, c.color[0], c.color[1], c.color[2], c.color[3]);
            else if (c.kind == Control::Header) umg::SetTextColor(c.textW, kAccent[0], kAccent[1], kAccent[2], kAccent[3]);
            else umg::SetTextColor(c.textW, 1, 1, 1, 1);
            std::memcpy(c.shownColor, c.color, sizeof c.color);
        }
        if (c.textW && c.kind != Control::Image) {
            std::string text = WT(c.text, w);
            if (c.shownText != text) { umg::SetText(c.textW, text.c_str()); c.shownText = text; }
        }
        if (c.kind == Control::Check && c.row.button) SetOnOff(c.row, c.check && *c.check);
        std::string v;
        if (c.kind == Control::Number && c.number) v = FormatNumber(*c.number, c.step);
        if (c.kind == Control::Choice) v = ChoiceText(c, w);
        if (c.kind == Control::Progress && c.progress && c.widget) {
            float p = *c.progress;
            if (p != c.shownNum) {
                umg::CallN(c.widget, "SetPercent", {umg::A(p), umg::A(int32_t(0))});
                c.shownNum = p;
            }
            if (!c.text.empty()) v = Percent(p);
        }
        if (c.valueW && !v.empty() && v != c.shownValue) { umg::SetText(c.valueW, v.c_str()); c.shownValue = v; }
    }
}

void DropFrame(Window& w) {  // gMu held: off screen on the next tick, built again when shown
    if (w.frame.host) gDeadFrames.push_back(w.frame.host);
    for (UObject* b : w.buttons) gActions.erase(b);
    gActions.erase(w.frame.close);
    w.buttons.clear();
    w.frame = Frame{};
    w.builtVersion = w.builtTab = w.builtLayout = -1;
    w.shown = false;
    for (int cid : w.controls)
        if (auto it = gControls.find(cid); it != gControls.end()) it->second.root = nullptr;
}

void UpdateWindows(bool refreshValues) {
    std::vector<UObject*> dead;
    std::vector<Fire> fire;
    {
        std::lock_guard<std::mutex> l(gMu);
        static uint32_t langRevision = i18n::Revision();
        if (langRevision != i18n::Revision()) {  // another language / translation file: build the texts again
            langRevision = i18n::Revision();
            for (auto& e : gWindows) e.second.builtVersion = -1;
        }
        if (refreshValues) {  // the theme changed in SETTINGS: new frames
            Theme t = ReadTheme();
            if (t != gTheme) {
                gTheme = t;
                for (auto& e : gWindows) DropFrame(e.second);
            }
        }
        dead.swap(gDeadFrames);
        for (UObject* host : dead) {
            if (!engine::IsValid(host)) continue;
            umg::SetVisibility(host, umg::Vis::Collapsed);
            umg::Call1(host, "RemoveFromParent", uint8_t(0));
        }
        for (auto& e : gWindows) {
            Window& w = e.second;
            if (w.frame.host && w.builtLayout != w.layout) DropFrame(w);
            bool visible = w.open && !(w.floating && gModal);
            if (visible && !w.frame.host) {
                w.shownTitle = WT(w.title, w);
                w.frame = BuildFrame(w.shownTitle.c_str(), w.width, w.height, w.anchor);
                w.builtLayout = w.layout;
                Action close{Action::CloseWindow};
                close.id = e.first;
                gActions[w.frame.close] = close;
            }
            if (visible && (w.builtVersion != w.version || w.builtTab != w.tab)) BuildWindowList(e.first, w);
            if (w.frame.host && visible != w.shown) {
                umg::SetVisibility(w.frame.host, visible ? umg::Vis::Visible : umg::Vis::Collapsed);
                w.shown = visible;
            }
            if (visible) RefreshWindowValues(w, refreshValues, fire);
        }
    }
    for (const Fire& f : fire) {
        if (f.changed) f.changed(f.user, f.value);
        if (f.text) f.text(f.user, f.str.c_str());
    }
}
void BuildOverlay() {
    using namespace umg;
    gRoot = New(Class("CanvasPanel"), nullptr, nullptr, /*root=*/true);
    if (!gRoot) return;
    SetVisibility(gRoot, Vis::SelfHitTestInvisible);  // empty space passes touches to the game

    for (UObject* style : {gStyleBtn, gStyleText, gStyleScroll}) {
        if (!style) continue;
        AddChild(gRoot, style);  // keeps the copies (and the textures they use) alive
        SetVisibility(style, Vis::Collapsed);
    }
    {
        std::lock_guard<std::mutex> l(gMu);  // windows get rebuilt in the new tree when shown
        for (auto& w : gWindows) {
            Window& x = w.second;
            x.frame = Frame{};
            x.buttons.clear();
            x.builtVersion = x.builtTab = x.builtLayout = -1;
            x.shown = false;
        }
    }
    gModal = false;
}

// ---- main menu: a MODS entry right under EXIT, copied from it
// A widget of the live main menu (not the menu class's template tree, which uses the same names).
UObject* FindMenuWidget(const char* cls, const char* name) {
    static UObject* classClass = engine::FindObject("/Script/CoreUObject.Class");
    UObject* wanted = cls ? umg::Class(cls) : nullptr;  // nullptr: any class
    ue4::FFixedUObjectArray& arr = engine::Objects()->ObjObjects;
    for (int i = 0; i < arr.NumElements; ++i) {
        UObject* o = engine::LiveObject(arr.Objects[i]);
        if (!o || (wanted && reinterpret_cast<UObject*>(o->ClassPrivate) != wanted) || engine::Name(o) != name) continue;
        bool archetype = false;
        for (UObject* out = o->OuterPrivate; out && !archetype; out = out->OuterPrivate)
            archetype = engine::IsA(out, classClass) || engine::IsCDO(out);
        if (!archetype && engine::Path(o).find("MainMenuUI_C") != std::string::npos) return o;
    }
    return nullptr;
}

UObject* FirstChild(UObject* panel) { return umg::ChildCount(panel) > 0 ? umg::ChildAt(panel, 0) : nullptr; }

void CaptureStyles() {
    if (gStyleBtn) return;
    UObject* exitBtn = FindMenuWidget("Button", "ExitButton");
    UObject* scale = exitBtn ? FirstChild(exitBtn) : nullptr;
    UObject* text = scale ? FirstChild(scale) : nullptr;
    if (!text) return;
    gStyleBtn = umg::New(umg::Class("Button"), exitBtn);
    gStyleText = umg::New(umg::Class("TextBlock"), text);
    if (UObject* sb = FindMenuWidget(nullptr, "ScrollBoxAutoSize_0"))  // the patch notes list
        gStyleScroll = umg::New(reinterpret_cast<UObject*>(sb->ClassPrivate), sb);
    LOG("ui: game styles taken from the main menu (scroll box %s)",
        gStyleScroll ? engine::Name(reinterpret_cast<UObject*>(gStyleScroll->ClassPrivate)).c_str() : "none");
    if (gRoot) {  // rebuild the overlay with that look (the old tree just stays hidden)
        umg::HideFromViewport(gRoot);
        for (auto it = gActions.begin(); it != gActions.end();)  // buttons of other mods stay bound
            it = it->second.kind == Action::External ? std::next(it) : gActions.erase(it);
        gRoot = nullptr;
        gShownWorld = nullptr;
    }
}

// A control action: change the value under the lock, call the mod outside it.
void ApplyControl(const Action& a) {
    ArkUiFn click = nullptr;
    ArkUiChangedFn changed = nullptr;
    void* user = nullptr;
    float value = 0;
    {
        std::lock_guard<std::mutex> l(gMu);
        if (a.kind == Action::Tab) {
            auto w = gWindows.find(a.id);
            if (w != gWindows.end()) w->second.tab = int(a.dir);
            return;
        }
        auto it = gControls.find(a.id);
        if (it == gControls.end()) return;  // its mod was unloaded meanwhile
        Control& c = it->second;
        if (!c.enabled) return;
        user = c.user;
        if (a.kind == Action::Click) click = c.click;
        if (a.kind == Action::Flip && c.check) {
            *c.check = !*c.check;
            value = float(*c.check);
            changed = c.changed;
            SetOnOff(c.row, *c.check);
        }
        if (a.kind == Action::Step && c.number) {
            float v = *c.number + a.dir * c.step;
            v = std::min(std::max(v, c.min), c.max);
            if (v == *c.number) return;
            *c.number = value = v;
            changed = c.changed;
        }
        if (a.kind == Action::Choose && c.check && !c.options.empty()) {
            int n = int(c.options.size());
            int i = ((*c.check + int(a.dir)) % n + n) % n;
            *c.check = i;
            value = float(i);
            changed = c.changed;
        }
    }
    if (click) click(user);
    if (changed) changed(user, value);
}

// ------------------------------------------------------------------ SETTINGS windows
// Built by the loader from a mod's ini each time they are opened; every change is written back
// at once (mods read their settings live).
struct SettingEntry {
    const void* owner = nullptr;
    std::string key, onStr, offStr;
    bool isBool = false;
    int on = 0;
    float value = 0, step = 1;
};
std::map<int, std::vector<std::unique_ptr<SettingEntry>>> gSettingStore;  // window -> its entries (gMu)
std::map<const void*, int> gSettingsWin;                                // mod -> its SETTINGS window (gMu)

void DropWindowLocked(int id) {  // gMu held
    auto w = gWindows.find(id);
    if (w == gWindows.end()) return;
    if (w->second.frame.host) gDeadFrames.push_back(w->second.frame.host);
    for (int cid : w->second.controls) gControls.erase(cid);
    gWindows.erase(w);
    gSettingStore.erase(id);
    for (auto it = gSettingsWin.begin(); it != gSettingsWin.end();)
        it = it->second == id ? gSettingsWin.erase(it) : std::next(it);
}

void SettingChanged(void* user, float v) {
    auto* e = static_cast<SettingEntry*>(user);
    mods::SaveSetting(e->owner, e->key, e->isBool ? (v != 0 ? e->onStr : e->offStr) : FormatNumber(v, e->step));
}

std::string Pretty(std::string key) {
    for (char& c : key) c = (c == '_' || c == '.') ? ' ' : char(toupper(static_cast<unsigned char>(c)));
    return key;
}

float GuessStep(const std::string& text, float v) {
    size_t dot = text.find('.');
    int decimals = 0;
    if (dot != std::string::npos)
        while (dot + 1 + decimals < text.size() && isdigit(static_cast<unsigned char>(text[dot + 1 + decimals]))) ++decimals;
    float a = std::fabs(v);
    if (a >= 100) return std::pow(10.f, std::floor(std::log10(a)) - 1);
    if (a >= 10) return 1;
    return decimals ? std::pow(10.f, -float(std::min(decimals, 2))) : 1;
}

void OpenSettingsWindow(const void* owner, const std::string& modName) {
    {
        std::lock_guard<std::mutex> l(gMu);
        auto it = gSettingsWin.find(owner);
        if (it != gSettingsWin.end()) DropWindowLocked(it->second);  // rebuilt: the file may have changed
    }
    std::vector<Setting> settings = mods::Settings(owner);
    int id = NewWindow((modName + " " + i18n::Tr("SETTINGS")).c_str(), owner);
    std::vector<std::unique_ptr<SettingEntry>> entries;
    bool text = false;
    for (const Setting& s : settings) {
        auto e = std::make_unique<SettingEntry>();
        e->owner = owner;
        e->key = s.key;
        std::string lv = s.value;
        for (char& c : lv) c = char(tolower(static_cast<unsigned char>(c)));
        char* end = nullptr;
        float num = strtof(s.value.c_str(), &end);
        bool isNum = !s.value.empty() && end && *end == 0;
        if (lv == "true" || lv == "false" || lv == "on" || lv == "off" || lv == "yes" || lv == "no") {
            e->isBool = true;
            e->onStr = (lv == "true" || lv == "false") ? "true" : (lv == "on" || lv == "off") ? "on" : "yes";
            e->offStr = e->onStr == "true" ? "false" : e->onStr == "on" ? "off" : "no";
            e->on = (lv == "true" || lv == "on" || lv == "yes");
            AddCheck(id, Pretty(s.key).c_str(), &e->on, SettingChanged, e.get());
        } else if (isNum) {
            e->value = num;
            float mn = num < 0 ? -1e6f : 0, mx = 1e9f;
            e->step = GuessStep(s.value, num);
            if (s.ranged) { mn = s.min; mx = s.max; if (s.step > 0) e->step = s.step; }
            AddNumber(id, Pretty(s.key).c_str(), &e->value, mn, mx, e->step, SettingChanged, e.get());
        } else {
            AddLabel(id, (Pretty(s.key) + ":  " + s.value).c_str());
            text = true;
            continue;
        }
        entries.push_back(std::move(e));
    }
    if (settings.empty()) AddLabel(id, i18n::Tr("No settings").c_str());
    if (text) AddLabel(id, i18n::Tr("(text settings: edit the mod's .ini in ArkMods)").c_str());
    {
        std::lock_guard<std::mutex> l(gMu);
        if (gWindows.count(id)) gWindows[id].listed = false;
        gSettingStore[id] = std::move(entries);
        gSettingsWin[owner] = id;
    }
    ShowWindow(id, 1);
}

void ApplyActions() {
    std::vector<Action> todo;
    todo.swap(gPending);
    for (const Action& a : todo) {
        switch (a.kind) {
            case Action::CloseWindow: ShowWindow(a.id, 0); break;
            case Action::Click:
            case Action::Flip:
            case Action::Step:
            case Action::Choose:
            case Action::Tab: ApplyControl(a); break;
            case Action::External: if (a.fn) a.fn(a.user); break;
            case Action::Nothing: break;
        }
    }
}

int gFrame = 0;

void UiTick(void*) {
    ++gFrame;
    ApplyActions();
    if (gFrame % 10 == 0) scriptui::Tick();
    if (engine::IsMainMenu() && gFrame % 10 == 0) CaptureStyles();
    if (!gRoot) BuildOverlay();
    if (!gRoot) return;
    UObject* world = engine::World();
    if (world && world != gShownWorld && umg::ShowOnViewport(gRoot, 1000)) {  // map loads clear the viewport
        gShownWorld = world;
        CloseWindows();
        LOG("ui: overlay ready on the viewport (%s)", engine::Name(world).c_str());
    }
    { std::lock_guard<std::mutex> l(gMu); gClosePanel = false; }
    UpdateWindows(gFrame % 5 == 0);
}

// Every UButton click passes through here (Slate calls it on the game thread).
struct ReplyBlob {  // FReply, returned through x8 untouched
    alignas(16) uint8_t bytes[512];
    ~ReplyBlob() {}
};
ReplyBlob (*gOrigClicked)(UObject*) = nullptr;
ReplyBlob HookedClicked(UObject* button) {
    auto it = gActions.find(button);
    if (it != gActions.end()) gPending.push_back(it->second);
    return gOrigClicked(button);
}

// ------------------------------------------------------------------ HUD hook (mod drawings)
void (*gOrigDrawHUD)(UObject*) = nullptr;
bool gLogged = false;

void HookedDrawHUD(UObject* hud) {
    gOrigDrawHUD(hud);
    if (oCanvas < 0) oCanvas = engine::PropertyOffset(hud, "Canvas");
    UObject* canvas = oCanvas >= 0 ? At<UObject*>(hud, oCanvas) : nullptr;
    if (!canvas) return;
    if (oSizeX < 0) { oSizeX = engine::PropertyOffset(canvas, "SizeX"); oSizeY = engine::PropertyOffset(canvas, "SizeY"); }
    gW = float(At<int32_t>(canvas, oSizeX));
    gH = float(At<int32_t>(canvas, oSizeY));
    if (!gLogged) { gLogged = true; LOG("ui: drawing on %.0fx%.0f", gW, gH); }

    gHud = hud;
    std::vector<Draw> draws;
    { std::lock_guard<std::mutex> l(gMu); draws = gDraws; }
    for (const Draw& d : draws) {
        bool alive;  // an earlier callback may have caused this one's owner to unload
        { std::lock_guard<std::mutex> l(gMu);
          alive = std::any_of(gDraws.begin(), gDraws.end(), [&](const Draw& x) { return x.fn == d.fn && x.user == d.user; }); }
        if (alive) d.fn(d.user, gW, gH);
    }
    gHud = nullptr;
}

// ------------------------------------------------------------------ touch (for mods' on_touch)
struct Vec2 { float x, y; };
bool (*gOrigTouchStarted)(void*, const void*, const Vec2&, int, int);
bool (*gOrigTouchMoved)(void*, const Vec2&, int, int);
bool (*gOrigTouchEnded)(void*, const Vec2&, int, int);

constexpr int kMaxFinger = 16;
enum class FingerOwner { None, Swallowed, Mod };
struct Finger {
    FingerOwner who = FingerOwner::None;
    Touch handler{};
};
Finger gFingers[kMaxFinger];

bool HookedTouchStarted(void* app, const void* win, const Vec2& p, int idx, int ctrl) {
    if (gW > 0 && !engine::IsMainMenu() && !AnyOpen()) {  // an open panel/window gets every touch
        Finger scratch;
        Finger& f = idx >= 0 && idx < kMaxFinger ? gFingers[idx] : scratch;
        f = Finger{};
        std::vector<Touch> touches;
        { std::lock_guard<std::mutex> l(gMu); touches = gTouches; }
        for (const Touch& t : touches) {
            bool alive;
            { std::lock_guard<std::mutex> l(gMu);
              alive = std::any_of(gTouches.begin(), gTouches.end(), [&](const Touch& x) { return x.fn == t.fn && x.user == t.user; }); }
            if (alive && t.fn(t.user, 0, idx, p.x, p.y)) { f.who = FingerOwner::Mod; f.handler = t; return true; }
        }
    }
    return gOrigTouchStarted(app, win, p, idx, ctrl);
}

bool HookedTouchMoved(void* app, const Vec2& p, int idx, int ctrl) {
    if (idx >= 0 && idx < kMaxFinger && gFingers[idx].who != FingerOwner::None) {
        Finger& f = gFingers[idx];
        if (f.who == FingerOwner::Mod) f.handler.fn(f.handler.user, 1, idx, p.x, p.y);
        return true;
    }
    return gOrigTouchMoved(app, p, idx, ctrl);
}

bool HookedTouchEnded(void* app, const Vec2& p, int idx, int ctrl) {
    if (idx >= 0 && idx < kMaxFinger && gFingers[idx].who != FingerOwner::None) {
        Finger& f = gFingers[idx];
        if (f.who == FingerOwner::Mod) f.handler.fn(f.handler.user, 2, idx, p.x, p.y);
        f = Finger{};
        return true;
    }
    return gOrigTouchEnded(app, p, idx, ctrl);
}

template <typename T>
bool Hook(T& orig, const char* sym, void* repl) {
    const char* err = "symbol not found";
    void* target = engine::Sym(sym);
    orig = reinterpret_cast<T>(target ? hook::InlineHook(target, repl, &err) : nullptr);
    if (!orig) LOGE("ui: cannot hook %s: %s", sym, err);
    return orig != nullptr;
}

int Param(UObject* fn, const char* name, bool& ok) {
    int o = engine::PropertyOffset(fn, name);
    if (o < 0) { LOGE("ui: missing param %s", name); ok = false; }
    return o;
}

}  // namespace

bool Init() {
    UObject* hud = engine::FindObject("/Script/Engine.HUD");
    gDrawRectFn = hud ? engine::FindField(hud, "DrawRect") : nullptr;
    gDrawTextFn = hud ? engine::FindField(hud, "DrawText") : nullptr;
    if (!gDrawRectFn || !gDrawTextFn) { LOGE("ui: HUD.DrawRect/DrawText not found"); return false; }
    bool ok = true;
    oRectColor = Param(gDrawRectFn, "RectColor", ok); oRectX = Param(gDrawRectFn, "ScreenX", ok);
    oRectY = Param(gDrawRectFn, "ScreenY", ok); oRectW = Param(gDrawRectFn, "ScreenW", ok);
    oRectH = Param(gDrawRectFn, "ScreenH", ok);
    oTxt = Param(gDrawTextFn, "Text", ok); oTxtColor = Param(gDrawTextFn, "TextColor", ok);
    oTxtX = Param(gDrawTextFn, "ScreenX", ok); oTxtY = Param(gDrawTextFn, "ScreenY", ok);
    oTxtFont = Param(gDrawTextFn, "Font", ok); oTxtScale = Param(gDrawTextFn, "Scale", ok);
    oTxtScalePos = Param(gDrawTextFn, "bScalePosition", ok);
    if (!ok || engine::ParamsSize(gDrawRectFn) > 64 || engine::ParamsSize(gDrawTextFn) > 96) return false;

    ok &= Hook(gOrigDrawHUD, "_ZN11AShooterHUD7DrawHUDEv", reinterpret_cast<void*>(&HookedDrawHUD));
    ok &= Hook(gOrigTouchStarted,
               "_ZN17FSlateApplication14OnTouchStartedERK10TSharedPtrI14FGenericWindowL7ESPMode0EERK9FVector2Dii",
               reinterpret_cast<void*>(&HookedTouchStarted));
    ok &= Hook(gOrigTouchMoved, "_ZN17FSlateApplication12OnTouchMovedERK9FVector2Dii",
               reinterpret_cast<void*>(&HookedTouchMoved));
    ok &= Hook(gOrigTouchEnded, "_ZN17FSlateApplication12OnTouchEndedERK9FVector2Dii",
               reinterpret_cast<void*>(&HookedTouchEnded));
    if (!ok) return false;
    if (!umg::Init()) { LOGE("ui: UMG unavailable, no MODS panel"); return false; }
    if (!Hook(gOrigClicked, "_ZN7UButton18SlateHandleClickedEv", reinterpret_cast<void*>(&HookedClicked))) return false;
    gKeyboardHooked = Hook(gOrigKeyboardResult, "Java_com_epicgames_ue4_GameActivity_nativeVirtualKeyboardResult",
                           reinterpret_cast<void*>(&HookedKeyboardResult));
    gUmgReady = true;
    dispatch::AddTick(UiTick, nullptr, reinterpret_cast<const void*>(&Init));
    LOG("ui: MODS panel ready (UMG)");
    return true;
}

void DrawRect(float x, float y, float w, float h, float r, float g, float b, float a) {
    if (!gHud) return;
    char p[64] = {};
    float* c = reinterpret_cast<float*>(p + oRectColor);
    c[0] = r; c[1] = g; c[2] = b; c[3] = a;
    At<float>(p, oRectX) = x; At<float>(p, oRectY) = y; At<float>(p, oRectW) = w; At<float>(p, oRectH) = h;
    dispatch::CallOriginal(gHud, gDrawRectFn, p);
}

void DrawText(const char* s, float x, float y, float scale, float r, float g, float b) {
    if (!gHud || !s) return;
    std::wstring w = engine::FromUtf8(s);  // TCHAR is 4 bytes here, like wchar_t
    char p[96] = {};
    ue4::FString str;
    str.Data = w.data();
    str.Num = str.Max = int32_t(w.size() + 1);
    std::memcpy(p + oTxt, &str, sizeof str);
    float* c = reinterpret_cast<float*>(p + oTxtColor);
    c[0] = r; c[1] = g; c[2] = b; c[3] = 1;
    At<float>(p, oTxtX) = x; At<float>(p, oTxtY) = y;
    At<void*>(p, oTxtFont) = nullptr;  // engine medium font
    At<float>(p, oTxtScale) = scale;
    At<bool>(p, oTxtScalePos) = false;
    dispatch::CallOriginal(gHud, gDrawTextFn, p);
}

void AddDraw(ArkDrawFn fn, void* user, const void* owner) {
    std::lock_guard<std::mutex> l(gMu);
    gDraws.push_back({fn, user, owner});
}
void AddTouch(ArkTouchFn fn, void* user, const void* owner) {
    std::lock_guard<std::mutex> l(gMu);
    gTouches.push_back({fn, user, owner});
}
void AddToggle(const char* label, int* value, const void* owner) {
    mods::RestoreToggle(owner, label ? label : "?", value);  // last state the user chose
    std::lock_guard<std::mutex> l(gMu);
    gToggles.push_back({label ? label : "?", value, owner});
}

void RemoveOwner(const void* owner) {
    for (auto it = gActions.begin(); it != gActions.end();)
        it = it->second.kind == Action::External && it->second.owner == owner ? gActions.erase(it) : std::next(it);
    std::lock_guard<std::mutex> l(gMu);
    gDraws.erase(std::remove_if(gDraws.begin(), gDraws.end(), [&](const Draw& d) { return d.owner == owner; }), gDraws.end());
    gTouches.erase(std::remove_if(gTouches.begin(), gTouches.end(), [&](const Touch& t) { return t.owner == owner; }),
                   gTouches.end());
    gToggles.erase(std::remove_if(gToggles.begin(), gToggles.end(), [&](const Toggle& t) { return t.owner == owner; }),
                   gToggles.end());
    for (Finger& f : gFingers)
        if (f.who == FingerOwner::Mod && f.handler.owner == owner) f.who = FingerOwner::Swallowed;  // rest of the touch
    std::vector<int> drop;
    for (auto& w : gWindows) if (w.second.owner == owner) drop.push_back(w.first);
    for (int id : drop) DropWindowLocked(id);
}

// ------------------------------------------------------------------ for menu mods (service v2)
void* Overlay() { return gRoot; }
void* Style(int which) { return which == 0 ? gStyleBtn : which == 1 ? gStyleText : which == 2 ? gStyleScroll : nullptr; }

void OnClick(void* button, ArkUiFn fn, void* user, const void* owner) {
    auto* b = static_cast<UObject*>(button);
    if (!fn) { gActions.erase(b); return; }
    Action a{Action::External};
    a.fn = fn;
    a.user = user;
    a.owner = owner;
    gActions[b] = a;
}

int Items(const void* const* owners, int count, ArkUiItem* out, int max) {
    static std::vector<std::string> labels;
    labels.clear();
    std::vector<ArkUiItem> items;
    auto owned = [&](const void* o) { for (int i = 0; i < count; ++i) if (owners[i] == o) return true; return false; };
    std::lock_guard<std::mutex> l(gMu);
    labels.reserve(gToggles.size() + gWindows.size());
    for (const Toggle& t : gToggles)
        if (owned(t.owner)) { labels.push_back(t.label); items.push_back(ArkUiItem{0, nullptr, t.value, 0, t.owner}); }
    for (auto& w : gWindows)
        if (owned(w.second.owner) && w.second.listed) {
            labels.push_back(w.second.title);
            items.push_back(ArkUiItem{1, nullptr, nullptr, w.first, w.second.owner});
        }
    int n = int(items.size());
    for (int i = 0; i < n && i < max; ++i) { out[i] = items[i]; out[i].label = labels[i].c_str(); }
    return n;
}

void OpenSettings(const void* owner, const char* title) { OpenSettingsWindow(owner, title ? title : ""); }
void SetModal(int open) {
    gModal = open != 0;
    if (gModal) CloseWindows();
}
int AnyWindowOpen() {
    std::lock_guard<std::mutex> l(gMu);
    for (auto& w : gWindows) if (w.second.open && !w.second.floating) return 1;
    return 0;
}

// ------------------------------------------------------------------ mod windows (API)
int NewWindow(const char* title, const void* owner) {
    std::lock_guard<std::mutex> l(gMu);
    int id = gNextId++;
    Window& w = gWindows[id];
    w.title = title ? title : "";
    w.owner = owner;
    return id;
}

namespace {
int AddControl(int window, Control c) {
    std::lock_guard<std::mutex> l(gMu);
    auto w = gWindows.find(window);
    if (w == gWindows.end()) return 0;
    int id = gNextId++;
    c.window = window;
    gControls[id] = std::move(c);
    w->second.controls.push_back(id);
    ++w->second.version;
    return id;
}

Control Make(Control::Kind kind, const char* text) {
    Control c;
    c.kind = kind;
    c.text = text ? text : "";
    return c;
}

template <typename F>
void WithControl(int id, F f) {
    std::lock_guard<std::mutex> l(gMu);
    if (auto c = gControls.find(id); c != gControls.end()) f(c->second);
}
}  // namespace

int AddLabel(int window, const char* text) { return AddControl(window, Make(Control::Label, text)); }

int AddButton(int window, const char* text, ArkUiFn fn, void* user) {
    Control c = Make(Control::Button, text);
    c.click = fn;
    c.user = user;
    return AddControl(window, std::move(c));
}

int AddCheck(int window, const char* label, int* value, ArkUiChangedFn fn, void* user) {
    if (!value) return 0;
    Control c = Make(Control::Check, label);
    c.check = value;
    c.changed = fn;
    c.user = user;
    return AddControl(window, std::move(c));
}

int AddNumber(int window, const char* label, float* value, float min, float max, float step, ArkUiChangedFn fn, void* user) {
    if (!value || !(max >= min)) return 0;
    Control c = Make(Control::Number, label);
    c.number = value;
    c.min = min;
    c.max = max;
    c.step = step > 0 ? step : 1;
    c.changed = fn;
    c.user = user;
    return AddControl(window, std::move(c));
}

int AddHeader(int window, const char* text) { return AddControl(window, Make(Control::Header, text)); }
int AddSeparator(int window) { return AddControl(window, Make(Control::Separator, "")); }
int AddSpacer(int window, float height) {
    Control c = Make(Control::Spacer, "");
    c.h = height;
    return AddControl(window, std::move(c));
}
int BeginRow(int window) { return AddControl(window, Make(Control::RowBegin, "")); }
int EndRow(int window) { return AddControl(window, Make(Control::RowEnd, "")); }
int AddTab(int window, const char* title) { return AddControl(window, Make(Control::Tab, title)); }

int AddChoice(int window, const char* label, const char* options, int* index, ArkUiChangedFn fn, void* user) {
    if (!index) return 0;
    Control c = Make(Control::Choice, label);
    c.options = SplitOptions(options);
    c.check = index;
    c.changed = fn;
    c.user = user;
    return AddControl(window, std::move(c));
}

int AddSlider(int window, const char* label, float* value, float min, float max, float step, ArkUiChangedFn fn, void* user) {
    if (!value || !(max > min)) return 0;
    Control c = Make(Control::Slider, label);
    c.number = value;
    c.min = min;
    c.max = max;
    c.step = step > 0 ? step : (max - min) / 100;
    c.changed = fn;
    c.user = user;
    return AddControl(window, std::move(c));
}

int AddInput(int window, const char* label, char* buf, int size, ArkUiTextFn fn, void* user) {
    if (!buf || size < 2) return 0;
    Control c = Make(Control::Input, label);
    c.buf = buf;
    c.bufSize = size;
    c.textChanged = fn;
    c.user = user;
    return AddControl(window, std::move(c));
}

int AddProgress(int window, const char* label, const float* value) {
    if (!value) return 0;
    Control c = Make(Control::Progress, label);
    c.progress = value;
    return AddControl(window, std::move(c));
}

int AddImage(int window, const char* path, float width, float height) {
    if (!path || !*path) return 0;
    Control c = Make(Control::Image, "");
    c.path = path;
    c.w = width;
    c.h = height;
    return AddControl(window, std::move(c));
}

void Remove(int id) {
    std::lock_guard<std::mutex> l(gMu);
    if (auto w = gWindows.find(id); w != gWindows.end()) {  // a window: all its controls
        for (int cid : w->second.controls) gControls.erase(cid);
        w->second.controls.clear();
        ++w->second.version;
        return;
    }
    auto c = gControls.find(id);
    if (c == gControls.end()) return;
    if (auto w = gWindows.find(c->second.window); w != gWindows.end()) {
        auto& v = w->second.controls;
        v.erase(std::remove(v.begin(), v.end(), id), v.end());
        ++w->second.version;
    }
    gControls.erase(c);
}

void SetVisible(int id, int visible) { WithControl(id, [&](Control& c) { c.visible = visible != 0; }); }
void SetEnabled(int id, int enabled) { WithControl(id, [&](Control& c) { c.enabled = enabled != 0; }); }
void SetColor(int id, float r, float g, float b, float a) {
    WithControl(id, [&](Control& c) { c.color[0] = r, c.color[1] = g, c.color[2] = b, c.color[3] = a; });
}
void SetOptions(int id, const char* options) {
    std::lock_guard<std::mutex> l(gMu);
    auto c = gControls.find(id);
    if (c == gControls.end() || c->second.kind != Control::Choice) return;
    c->second.options = SplitOptions(options);
    if (auto w = gWindows.find(c->second.window); w != gWindows.end()) ++w->second.version;
}

void WindowLayout(int window, float width, float height, int anchor, int floating) {
    std::lock_guard<std::mutex> l(gMu);
    auto it = gWindows.find(window);
    if (it == gWindows.end()) return;
    Window& w = it->second;
    w.width = std::max(0.f, width);
    w.height = std::max(0.f, height);
    w.anchor = anchor < 0 || anchor > 2 ? 0 : anchor;
    w.floating = floating != 0;
    ++w.layout;
}

void SetTab(int window, int tab) {
    std::lock_guard<std::mutex> l(gMu);
    if (auto w = gWindows.find(window); w != gWindows.end()) w->second.tab = std::max(0, tab);
}
int GetTab(int window) {
    std::lock_guard<std::mutex> l(gMu);
    auto w = gWindows.find(window);
    return w != gWindows.end() ? w->second.tab : 0;
}

void SetText(int id, const char* text) {
    std::lock_guard<std::mutex> l(gMu);
    if (auto c = gControls.find(id); c != gControls.end()) c->second.text = text ? text : "";
    else if (auto w = gWindows.find(id); w != gWindows.end()) w->second.title = text ? text : "";
}

void ShowWindow(int window, int mode) {
    std::lock_guard<std::mutex> l(gMu);
    auto w = gWindows.find(window);
    if (w == gWindows.end()) return;
    bool open = mode < 0 ? !w->second.open : mode != 0;
    if (open && !w->second.floating) {  // one full window at a time; floating ones stay
        for (auto& o : gWindows)
            if (!o.second.floating) o.second.open = false;
        gClosePanel = true;
    }
    w->second.open = open;
}

bool WindowVisible(int window) {
    std::lock_guard<std::mutex> l(gMu);
    auto w = gWindows.find(window);
    return w != gWindows.end() && w->second.open;
}

}  // namespace ui
