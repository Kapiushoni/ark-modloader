#include "ui.h"

#include <algorithm>
#include <cmath>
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
//     gGameBtn  "MODS" button, top centre, in game only (in the main menu a copy of EXIT does it)
//     gMods     the MODS panel (list of mods + BACK / REFRESH / DUMP SDK); a mod's page is a Frame
//     mod windows: one Frame each, built on first show
//     gStyleBtn, gStyleText, gStyleScroll  hidden copies of the main menu's EXIT button, its label and the
//                patch-notes scroll box: the overlay reuses their look
// Only one frame is open at a time (the panel or one window).
UObject *gRoot, *gGameBtn, *gStyleBtn, *gStyleText, *gStyleScroll;
UObject* gShownWorld = nullptr;
bool gUmgReady = false;
int gGameBtnShown = -1;  // last visibility given to gGameBtn

UObject* gMenuExit = nullptr;  // live main-menu EXIT button we copied
UObject* gMenuMods = nullptr;  // our MODS copy of it
std::vector<std::pair<UObject*, UObject*>> gMenuMirror;  // (copy, original): menu animations move the originals

struct Action {
    enum Kind { Nothing, TogglePanel, ClosePanel, EnableMod, FlipToggle, OpenWindow, CloseWindow,
                Click, Flip, Step, OpenSettings, DumpSdk, SelectMod, TrashMod, ViewMod, Refresh,
                CloseDetail } kind = Nothing;
    std::string file;
    bool enable = false;
    int* value = nullptr;
    std::string label;
    const void* owner = nullptr;
    int id = 0;     // window / control id
    float dir = 0;  // Step: -1 / +1
};
std::map<UObject*, Action> gActions;  // button -> what a tap on it does
int gFrame = 0;
std::vector<Action> gPending;         // taps, applied on the next tick (never inside Slate's click)

constexpr float kPanelWidth = 820, kListWidth = kPanelWidth - 2 * 24 - 12;  // minus border padding and scroll bar
const float kOn[4] = {0.45f, 1.f, 0.45f, 1}, kOff[4] = {1.f, 0.45f, 0.45f, 1}, kLink[4] = {0.55f, 0.85f, 1.f, 1};

UObject* NewText(const char* text, int size) {
    UObject* t = umg::New(umg::Class("TextBlock"), gStyleText);
    umg::SetVisibility(t, umg::Vis::HitTestInvisible);  // the style copy is hidden; taps go to the button
    umg::SetFontSize(t, size);
    umg::SetText(t, text);
    return t;
}

UObject* NewButton() {
    UObject* b = umg::New(umg::Class("Button"), gStyleBtn);
    umg::SetVisibility(b, umg::Vis::Visible);  // the style copy is hidden
    umg::SetPreciseTap(b);
    return b;
}

// A centred, closable window: invisible Button (swallows taps between rows) -> Border ->
// VerticalBox [ header: title + X ] [ scroll box -> list ]. Added to gRoot hidden.
struct Frame { UObject *host = nullptr, *scroll = nullptr, *title = nullptr, *close = nullptr; };

Frame BuildFrame(const char* title) {
    using namespace umg;
    Frame f;
    f.host = New(Class("Button"));
    SetButtonColor(f.host, 0, 0, 0, 0);
    UObject* border = New(Class("Border"));
    SetBorderColor(border, 0.01f, 0.03f, 0.05f, 0.92f);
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

    // UMG's ScrollBox lays its content out with no width in this build; ARK's ScrollBoxAutoSize works.
    f.scroll = gStyleScroll ? New(reinterpret_cast<UObject*>(gStyleScroll->ClassPrivate), gStyleScroll)
                            : New(Class("ScrollBox"));
    SetVisibility(f.scroll, Vis::Visible);
    SetFill(AddChild(box, f.scroll), 1);
    AddChild(border, box);
    s = AddChild(f.host, border);
    SetPadding(s, 0, 0, 0, 0);
    SetAlign(s, HFill, VFill);
    SetCanvasLayout(AddChild(gRoot, f.host), 0.5f, 0, 0.5f, 1, 0, 40, kPanelWidth, 40, 0.5f, 0);
    SetVisibility(f.host, Vis::Collapsed);
    return f;
}

// Puts a fully built list into a frame. Lists are always built first and attached last: widgets
// added to a scroll box's content after it is on screen get no width in this engine build.
void SetList(const Frame& f, UObject* list) {
    umg::ClearChildren(f.scroll);
    UObject* width = umg::New(umg::Class("SizeBox"));  // the scroll box sizes content to its own width
    umg::Call1(width, "SetMinDesiredWidth", kListWidth);
    umg::AddChild(width, list);
    umg::AddChild(f.scroll, width);
}

// One tappable row: [ name (+ note) ........ STATE ]
struct Row { UObject *button = nullptr, *state = nullptr; std::string shown; };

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

Row AddRow(UObject* list, const std::string& name, const std::string& note, bool big, float indent) {
    Row r;
    r.button = NewButton();
    UObject* line = umg::New(umg::Class("HorizontalBox"));
    UObject* texts = umg::New(umg::Class("VerticalBox"));
    umg::AddChild(texts, NewText(name.c_str(), big ? 30 : 24));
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
    UObject* cell = umg::New(umg::Class("SizeBox"));
    umg::Call1(cell, "SetWidthOverride", 240.f);
    umg::SetAlign(umg::AddChild(cell, r.state), umg::HLeft, umg::VCenter);
    s = umg::AddChild(line, cell);
    umg::SetAlign(s, umg::HRight, umg::VCenter);
    umg::SetPadding(s, 24, 0, 0, 0);
    s = umg::AddChild(r.button, line);
    umg::SetAlign(s, umg::HFill, umg::VCenter);
    umg::SetPadding(s, 24, 10, 24, 10);
    s = umg::AddChild(list, r.button);
    umg::SetPadding(s, indent, big ? 10 : 4, 8, 0);
    return r;
}

// ------------------------------------------------------------------ mod windows (model)
struct Control {
    enum Kind { Label, Button, Check, Number } kind = Label;
    int window = 0;
    std::string text;
    ArkUiFn click = nullptr;
    ArkUiChangedFn changed = nullptr;
    void* user = nullptr;
    int* check = nullptr;
    float* number = nullptr;
    float min = 0, max = 0, step = 1;
    // widgets (game thread)
    UObject* textW = nullptr;
    std::string shownText;
    Row row;
};
struct Window {
    std::string title;
    const void* owner = nullptr;
    std::vector<int> controls;
    int version = 0;  // bumped when controls are added
    bool open = false;
    bool listed = true;  // shown as "OPEN >" under its mod (not the loader's SETTINGS windows)
    // widgets (game thread)
    Frame frame;
    int builtVersion = -1;
    bool shown = false;
    std::string shownTitle;
};
std::map<int, Window> gWindows;   // under gMu
std::map<int, Control> gControls; // under gMu
int gNextId = 1;
std::vector<UObject*> gDeadFrames;  // frames of removed windows, taken off screen on the next tick
bool gClosePanel = false;           // a window was opened (maybe off the game thread): close the panel

// ------------------------------------------------------------------ MODS panel
// Two columns over the game, like the game's own menus:
//   [ MODS                                          ]   [ BACK     ]
//   [ [icon] Name [v1.2.0]          [x] [bin] [VIEW] ]   [ REFRESH  ]
//   [        by Author                               ]   [ DUMP SDK ]
//   [ ...                                            ]
//   [ (i) description of the selected mod            ]
// A row selects the mod (its description goes to the info bar), the box switches it on / off,
// the bin moves it to ArkMods/.trash (second tap confirms), VIEW opens its page: details, toggles,
// windows and SETTINGS.
struct ModRowW {
    std::string id, name;
    UObject *outline = nullptr, *bg = nullptr, *check = nullptr, *checkImg = nullptr, *trash = nullptr,
            *trashImg = nullptr, *view = nullptr, *nameW = nullptr, *byW = nullptr, *icon = nullptr;
    bool enabled = false, selected = false, armed = false;
};
struct ModsPanel {
    UObject *host = nullptr, *scroll = nullptr, *info = nullptr, *back = nullptr, *refresh = nullptr, *sdk = nullptr,
            *title = nullptr;
} gMods;
std::vector<ModRowW> gModRows;
std::vector<ModRow> gModInfo;   // last data the rows were built from
std::string gRowsKey;
std::string gSelected;          // mod id
std::string gArmed;             // mod id whose bin was tapped once
int gArmedFrame = 0;
std::string gInfoOverride;      // a message for the info bar (DUMP SDK done, ...)
int gInfoFrame = 0;
std::string gShownInfo;
bool gOpen = false;             // the MODS panel (or a mod's page) is open

// A mod's page (VIEW): a Frame like the mod windows.
Frame gDetail;
std::string gDetailId, gDetailKey;
std::vector<Row> gDetailRows;
std::vector<int*> gDetailValues;  // toggle values in row order (nullptr: not a toggle)

// Colours of the reference design, in sRGB 0..255; UMG takes linear colours (Lin()).
struct Rgb { float r, g, b, a; };
float LinC(float c) { c /= 255.f; return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
Rgb Lin(float r, float g, float b, float a = 1) { return Rgb{LinC(r), LinC(g), LinC(b), a}; }
const Rgb kOutline = Lin(52, 120, 145, 0.6f), kOutlineSel = Lin(110, 210, 240, 1);
const Rgb kRowBg = Lin(14, 34, 44, 0.9f), kRowBgSel = Lin(17, 50, 64, 0.95f);
const Rgb kPanelBg = Lin(9, 24, 32, 0.93f), kBarBg = Lin(6, 18, 25, 0.95f), kBadge = Lin(18, 66, 88, 1);
const Rgb kViewBg = Lin(12, 38, 50, 1), kTextDim = Lin(150, 175, 188), kVersion = Lin(130, 215, 245);

bool AnyOpen() {
    if (gOpen) return true;
    std::lock_guard<std::mutex> l(gMu);
    for (auto& w : gWindows) if (w.second.open) return true;
    return false;
}

UObject* Icon(const std::string& file) { return texture::Load(file.empty() ? "" : file); }
UObject* UiIcon(const char* name) { return texture::Load(mods::IconsDir() + "/" + name + ".png"); }

UObject* NewImage(UObject* tex, float size) {
    UObject* box = umg::New(umg::Class("SizeBox"));
    umg::Call1(box, "SetWidthOverride", size);
    umg::Call1(box, "SetHeightOverride", size);
    UObject* img = umg::New(umg::Class("Image"));
    umg::SetVisibility(img, umg::Vis::HitTestInvisible);
    if (tex) umg::SetImageTexture(img, tex);
    umg::AddChild(box, img);
    return box;
}
UObject* ImageOf(UObject* sizeBox) { return umg::ChildCount(sizeBox) ? umg::ChildAt(sizeBox, 0) : nullptr; }

// A flat button (not the game's textured style) with a thin outline around it.
UObject* Outlined(UObject* content, const Rgb& outline, const Rgb& bg, UObject** button, float padX, float padY) {
    UObject* border = umg::New(umg::Class("Border"));
    umg::SetBorderColor(border, outline.r, outline.g, outline.b, outline.a);
    umg::SetBorderPadding(border, 2, 2, 2, 2);
    UObject* b = umg::New(umg::Class("Button"));
    umg::SetPreciseTap(b);
    umg::SetButtonColor(b, bg.r, bg.g, bg.b, bg.a);
    UObject* s = umg::AddChild(b, content);
    umg::SetPadding(s, padX, padY, padX, padY);
    umg::SetAlign(s, umg::HFill, umg::VCenter);
    umg::SetAlign(umg::AddChild(border, b), umg::HFill, umg::VFill);
    if (button) *button = b;
    return border;
}

UObject* IconButton(UObject* tex, float size, UObject** button, UObject** image) {
    UObject* b = umg::New(umg::Class("Button"));
    umg::SetPreciseTap(b);
    umg::SetButtonColor(b, 0, 0, 0, 0);
    UObject* img = NewImage(tex, size);
    UObject* s = umg::AddChild(b, img);
    umg::SetPadding(s, 6, 6, 6, 6);
    *button = b;
    *image = ImageOf(img);
    return b;
}

// Icon from the mod's picture, or a coloured tile with its initial.
UObject* ModIcon(const ModRow& m, UObject** image) {
    *image = nullptr;
    if (UObject* tex = Icon(m.icon)) {
        UObject* box = NewImage(tex, 88);
        *image = ImageOf(box);
        return box;
    }
    unsigned h = 2166136261u;
    for (char c : m.id) h = (h ^ uint8_t(c)) * 16777619u;
    float hue = float(h % 360) / 60.f, r = 0, g = 0, b = 0, x = 1 - std::fabs(std::fmod(hue, 2.f) - 1);
    switch (int(hue)) { case 0: r = 1, g = x; break; case 1: r = x, g = 1; break; case 2: g = 1, b = x; break;
                        case 3: g = x, b = 1; break; case 4: r = x, b = 1; break; default: r = 1, b = x; }
    UObject* box = umg::New(umg::Class("SizeBox"));
    umg::Call1(box, "SetWidthOverride", 88.f);
    umg::Call1(box, "SetHeightOverride", 88.f);
    UObject* overlay = umg::New(umg::Class("Overlay"));
    UObject* tile = umg::New(umg::Class("Border"));
    umg::SetBorderColor(tile, 0.08f + r * 0.3f, 0.08f + g * 0.3f, 0.1f + b * 0.3f, 1);
    umg::SetAlign(umg::AddChild(overlay, tile), umg::HFill, umg::VFill);
    std::string initial = m.name.empty() ? "?" : m.name.substr(0, 1);
    umg::SetAlign(umg::AddChild(overlay, NewText(initial.c_str(), 44)), umg::HCenter, umg::VCenter);
    umg::AddChild(box, overlay);
    return box;
}

// UTF-8 aware: splits `text` into lines of at most `width` characters at spaces.
std::vector<std::string> Wrap(const std::string& text, size_t width) {
    std::vector<std::string> lines;
    std::string line, word;
    size_t lineLen = 0, wordLen = 0;
    auto flushWord = [&] {
        if (wordLen == 0) return;
        if (lineLen && lineLen + 1 + wordLen > width) { lines.push_back(line); line.clear(); lineLen = 0; }
        if (lineLen) { line += ' '; ++lineLen; }
        line += word;
        lineLen += wordLen;
        word.clear();
        wordLen = 0;
    };
    for (char c : text) {
        if (c == ' ' || c == '\n') { flushWord(); if (c == '\n') { lines.push_back(line); line.clear(); lineLen = 0; } continue; }
        word += c;
        if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) ++wordLen;
    }
    flushWord();
    if (lineLen) lines.push_back(line);
    return lines;
}

std::string OneLine(const std::string& text, size_t width) {
    std::vector<std::string> l = Wrap(text, width);
    if (l.empty()) return "";
    return l.size() == 1 ? l[0] : l[0] + " ...";
}

std::string ByLine(const ModRow& m) {
    return m.authors.empty() ? m.id : i18n::Tr("by") + " " + m.authors;
}

void StyleRow(ModRowW& r) {
    const Rgb& o = r.selected ? kOutlineSel : kOutline;
    const Rgb& bg = r.selected ? kRowBgSel : kRowBg;
    umg::SetBorderColor(r.outline, o.r, o.g, o.b, o.a);
    umg::SetButtonColor(r.bg, bg.r, bg.g, bg.b, bg.a);
    Rgb name = r.enabled ? Lin(240, 246, 250) : Lin(120, 130, 136), by = r.enabled ? kTextDim : Lin(90, 100, 106);
    umg::SetTextColor(r.nameW, name.r, name.g, name.b, 1);
    umg::SetTextColor(r.byW, by.r, by.g, by.b, 1);
    if (r.icon) umg::SetImageTint(r.icon, 1, 1, 1, r.enabled ? 1.f : 0.45f);
    if (r.checkImg) umg::SetImageTexture(r.checkImg, UiIcon(r.enabled ? "check_on" : "check_off"));
    if (r.trashImg) {
        if (r.armed) umg::SetImageTint(r.trashImg, 1, 0.35f, 0.3f, 1);
        else umg::SetImageTint(r.trashImg, 1, 1, 1, r.enabled ? 0.95f : 0.45f);
    }
}

void BuildRow(UObject* list, const ModRow& m) {
    ModRowW r;
    r.id = m.id;
    r.name = m.name;
    r.enabled = m.enabled;
    UObject* line = umg::New(umg::Class("HorizontalBox"));
    UObject* s = umg::AddChild(line, ModIcon(m, &r.icon));
    umg::SetAlign(s, umg::HLeft, umg::VCenter);
    umg::SetPadding(s, 0, 0, 22, 0);

    UObject* texts = umg::New(umg::Class("VerticalBox"));
    UObject* top = umg::New(umg::Class("HorizontalBox"));
    r.nameW = NewText(m.name.c_str(), 32);
    umg::SetAlign(umg::AddChild(top, r.nameW), umg::HLeft, umg::VCenter);
    if (!m.version.empty()) {
        UObject* badge = umg::New(umg::Class("Border"));
        umg::SetBorderColor(badge, kBadge.r, kBadge.g, kBadge.b, kBadge.a);
        umg::SetBorderPadding(badge, 10, 2, 10, 2);
        UObject* v = NewText(("v" + m.version).c_str(), 20);
        umg::SetTextColor(v, kVersion.r, kVersion.g, kVersion.b);
        umg::AddChild(badge, v);
        s = umg::AddChild(top, badge);
        umg::SetAlign(s, umg::HLeft, umg::VCenter);
        umg::SetPadding(s, 18, 0, 0, 0);
    }
    umg::AddChild(texts, top);
    r.byW = NewText(ByLine(m).c_str(), 20);
    umg::SetPadding(umg::AddChild(texts, r.byW), 0, 2, 0, 0);
    if (!m.note.empty()) {
        UObject* n = NewText(i18n::Tr(m.note).c_str(), 18);
        umg::SetTextColor(n, 1, 0.72f, 0.3f);
        umg::AddChild(texts, n);
    }
    s = umg::AddChild(line, texts);
    umg::SetFill(s, 1);
    umg::SetAlign(s, umg::HLeft, umg::VCenter);

    s = umg::AddChild(line, IconButton(UiIcon(m.enabled ? "check_on" : "check_off"), 58, &r.check, &r.checkImg));
    umg::SetAlign(s, umg::HRight, umg::VCenter);
    s = umg::AddChild(line, IconButton(UiIcon("trash"), 50, &r.trash, &r.trashImg));
    umg::SetAlign(s, umg::HRight, umg::VCenter);
    umg::SetPadding(s, 10, 0, 10, 0);
    UObject* viewText = NewText(i18n::Tr("VIEW").c_str(), 26);
    UObject* view = Outlined(viewText, kOutlineSel, kViewBg, &r.view, 26, 8);
    s = umg::AddChild(line, view);
    umg::SetAlign(s, umg::HRight, umg::VCenter);

    UObject* outline = umg::New(umg::Class("Border"));
    umg::SetBorderPadding(outline, 2, 2, 2, 2);
    r.bg = umg::New(umg::Class("Button"));
    umg::SetPreciseTap(r.bg);
    s = umg::AddChild(r.bg, line);
    umg::SetPadding(s, 14, 8, 14, 8);
    umg::SetAlign(s, umg::HFill, umg::VCenter);
    umg::SetAlign(umg::AddChild(outline, r.bg), umg::HFill, umg::VFill);
    r.outline = outline;
    umg::SetPadding(umg::AddChild(list, outline), 0, 0, 8, 8);

    gActions[r.bg] = Action{Action::SelectMod, m.id};
    gActions[r.check] = Action{Action::EnableMod, m.id, !m.enabled};
    gActions[r.trash] = Action{Action::TrashMod, m.id};
    gActions[r.view] = Action{Action::ViewMod, m.id};
    r.selected = m.id == gSelected;
    r.armed = m.id == gArmed;
    StyleRow(r);
    gModRows.push_back(r);
}

void BuildModsPanel() {
    using namespace umg;
    gMods = ModsPanel{};
    // A transparent full-screen button: taps between the panel's parts don't reach the game.
    gMods.host = New(Class("Button"));
    SetButtonColor(gMods.host, 0, 0, 0, 0.35f);
    UObject* canvas = New(Class("CanvasPanel"));
    UObject* s = AddChild(gMods.host, canvas);
    SetAlign(s, HFill, VFill);
    SetPadding(s, 0, 0, 0, 0);

    // Left: the list.
    UObject* box = New(Class("VerticalBox"));
    gMods.info = nullptr;
    UObject* title = NewText(i18n::Tr("MODS").c_str(), 64);
    gMods.title = title;
    SetPadding(AddChild(box, title), 6, 0, 0, 10);
    gMods.scroll = gStyleScroll ? New(reinterpret_cast<UObject*>(gStyleScroll->ClassPrivate), gStyleScroll)
                                : New(Class("ScrollBox"));
    SetVisibility(gMods.scroll, Vis::Visible);
    // ARK's scroll box lays children out on a grid (WidgetSize / WidgetPadding / alignment); the
    // copied patch-notes list has an offset there: one plain column from the left edge instead.
    {
        UObject* cls = reinterpret_cast<UObject*>(gMods.scroll->ClassPrivate);
        int pad = engine::PropertyOffset(cls, "WidgetPadding"), align = engine::PropertyOffset(cls, "WidgetHorizontalAlignment");
        LOG("ui: list scroll box WidgetPadding@%d WidgetHorizontalAlignment@%d", pad, align);
        if (pad >= 0) { ue4::At<float>(gMods.scroll, pad) = 0; ue4::At<float>(gMods.scroll, pad + 4) = 0; }
        if (align >= 0) ue4::At<uint8_t>(gMods.scroll, align) = HLeft;
    }
    SetFill(AddChild(box, gMods.scroll), 1);
    UObject* bar = New(Class("HorizontalBox"));
    s = AddChild(bar, NewImage(UiIcon("info"), 40));
    SetAlign(s, HLeft, VCenter);
    SetPadding(s, 4, 0, 18, 0);
    gMods.info = NewText(i18n::Tr("Select a mod to view more information.").c_str(), 22);
    SetTextColor(gMods.info, kTextDim.r, kTextDim.g, kTextDim.b);
    s = AddChild(bar, gMods.info);
    SetFill(s, 1);
    SetAlign(s, HLeft, VCenter);
    UObject* barBorder = New(Class("Border"));
    SetBorderColor(barBorder, kOutline.r, kOutline.g, kOutline.b, kOutline.a);
    SetBorderPadding(barBorder, 2, 2, 2, 2);
    UObject* barBg = New(Class("Border"));
    SetBorderColor(barBg, kBarBg.r, kBarBg.g, kBarBg.b, kBarBg.a);
    SetBorderPadding(barBg, 14, 10, 14, 10);
    AddChild(barBg, bar);
    AddChild(barBorder, barBg);
    SetPadding(AddChild(box, barBorder), 0, 14, 8, 0);

    UObject* outline = New(Class("Border"));
    SetBorderColor(outline, kOutlineSel.r, kOutlineSel.g, kOutlineSel.b, 0.75f);
    SetBorderPadding(outline, 3, 3, 3, 3);
    UObject* bg = New(Class("Border"));
    SetBorderColor(bg, kPanelBg.r, kPanelBg.g, kPanelBg.b, kPanelBg.a);
    SetBorderPadding(bg, 26, 16, 18, 20);
    AddChild(bg, box);
    AddChild(outline, bg);
    // Point anchor at the screen centre: 16:9 layout of the reference, wider screens get margins.
    SetCanvasLayout(AddChild(canvas, outline), 0.5f, 0.5f, 0.5f, 0.5f, -885, -470, 1185, 940, 0, 0);

    // Right: BACK / REFRESH / DUMP SDK in the game's button style.
    UObject* col = New(Class("VerticalBox"));
    struct B { const char* text; UObject** w; Action::Kind kind; };
    for (const B& b : {B{"BACK", &gMods.back, Action::ClosePanel}, B{"REFRESH", &gMods.refresh, Action::Refresh},
                       B{"DUMP SDK", &gMods.sdk, Action::DumpSdk}}) {
        UObject* btn = NewButton();
        if (!gStyleBtn) SetButtonColor(btn, 0.05f, 0.28f, 0.36f, 0.92f);
        UObject* t = NewText(i18n::Tr(b.text).c_str(), 46);
        UObject* ts = AddChild(btn, t);
        SetAlign(ts, HLeft, VCenter);
        SetPadding(ts, 40, 10, 20, 10);
        UObject* size = New(Class("SizeBox"));
        Call1(size, "SetHeightOverride", 96.f);
        AddChild(size, btn);
        SetPadding(AddChild(col, size), 0, 0, 0, 10);
        gActions[btn] = Action{b.kind};
        *b.w = btn;
    }
    SetCanvasLayout(AddChild(canvas, col), 0.5f, 0.5f, 0.5f, 0.5f, 335, -465, 500, 340, 0, 0);

    SetCanvasLayout(AddChild(gRoot, gMods.host), 0, 0, 1, 1, 0, 0, 0, 0, 0, 0);
    SetVisibility(gMods.host, Vis::Collapsed);
    gRowsKey = "\x01";
    gModRows.clear();
}

void SetPanelList(UObject* list) {
    umg::ClearChildren(gMods.scroll);
    UObject* width = umg::New(umg::Class("SizeBox"));
    umg::Call1(width, "SetWidthOverride", 1100.f);
    umg::AddChild(width, list);
    umg::AddChild(gMods.scroll, width);
}

void RefreshDetail();

std::string InfoText() {
    if (!gInfoOverride.empty() && gFrame - gInfoFrame < 150) return gInfoOverride;
    for (const ModRow& m : gModInfo) {
        if (!gArmed.empty() && m.id == gArmed)
            return i18n::Tr("Tap the bin again to move it to ArkMods/.trash:") + " " + m.name;
        if (m.id != gSelected) continue;
        std::string t = m.name;
        if (!m.version.empty()) t += "  v" + m.version;
        t += " — " + (m.description.empty() ? i18n::Tr("no description") : m.description);
        if (!m.note.empty()) t += "  [" + i18n::Tr(m.note) + "]";
        return t;
    }
    return i18n::Tr("Select a mod to view more information.");
}

void RefreshPanel() {
    if (!gMods.host) return;
    if (!gArmed.empty() && gFrame - gArmedFrame > 120) gArmed.clear();  // ~4 s to confirm
    gModInfo = mods::PanelRows();
    if (!gDetailId.empty()) {  // a mod's page is shown in the panel instead of the list
        RefreshDetail();
        std::string info = InfoText();
        if (info != gShownInfo) { umg::SetText(gMods.info, OneLine(info, 88).c_str()); gShownInfo = info; }
        return;
    }
    std::string key;
    for (const ModRow& m : gModInfo)
        key += m.id + '|' + m.name + '|' + m.version + '|' + m.authors + '|' + m.note + '|' + m.icon + '|' +
               char('0' + m.enabled) + char('0' + m.loaded) + '\n';
    if (key != gRowsKey) {
        gRowsKey = key;
        for (const ModRowW& r : gModRows)
            for (UObject* b : {r.bg, r.check, r.trash, r.view}) gActions.erase(b);
        gModRows.clear();
        UObject* list = umg::New(umg::Class("VerticalBox"));
        for (const ModRow& m : gModInfo) BuildRow(list, m);
        if (gModInfo.empty()) umg::AddChild(list, NewText(i18n::Tr("No mods in the ArkMods folder").c_str(), 26));
        SetPanelList(list);
    } else {
        for (ModRowW& r : gModRows) {
            bool sel = r.id == gSelected, armed = r.id == gArmed;
            if (sel != r.selected || armed != r.armed) {
                r.selected = sel;
                r.armed = armed;
                StyleRow(r);
            }
        }
    }
    std::string info = InfoText();
    if (info != gShownInfo) {
        umg::SetText(gMods.info, OneLine(info, 88).c_str());
        gShownInfo = info;
    }
}

// ---- a mod's page (VIEW)
void CloseDetail() {
    if (gDetailId.empty()) return;
    gDetailId.clear();
    gRowsKey.clear();  // the list is built again
    if (gMods.title) umg::SetText(gMods.title, i18n::Tr("MODS").c_str());
}

void RefreshDetail() {
    if (gDetailId.empty() || !gMods.host) return;
    const ModRow* m = nullptr;
    for (const ModRow& x : gModInfo) if (x.id == gDetailId) m = &x;
    if (!m) { CloseDetail(); return; }
    std::vector<Toggle> toggles;
    std::vector<std::pair<int, Window*>> windows;
    std::lock_guard<std::mutex> l(gMu);
    toggles = gToggles;
    for (auto& w : gWindows) windows.push_back({w.first, &w.second});
    std::string key = m->name + m->version + m->authors + m->description + m->note + char('0' + m->loaded);
    for (const Toggle& t : toggles) if (m->Owns(t.owner)) key += "|t" + t.label;
    for (auto& w : windows) if (m->Owns(w.second->owner) && w.second->listed) key += "|w" + std::to_string(w.first) + w.second->title;
    key += m->hasSettings ? "|s" : "";
    if (key != gDetailKey) {
        gDetailKey = key;
        for (const Row& r : gDetailRows) gActions.erase(r.button);
        gDetailRows.clear();
        gDetailValues.clear();
        umg::SetText(gMods.title, m->name.c_str());
        UObject* list = umg::New(umg::Class("VerticalBox"));
        std::string head = (m->version.empty() ? "" : "v" + m->version + "   ") + ByLine(*m);
        UObject* h = NewText(head.c_str(), 24);
        umg::SetTextColor(h, kVersion.r, kVersion.g, kVersion.b);
        umg::SetPadding(umg::AddChild(list, h), 8, 0, 8, 6);
        for (const std::string& line : Wrap(m->description.empty() ? i18n::Tr("no description") : m->description, 80))
            umg::SetPadding(umg::AddChild(list, NewText(line.c_str(), 22)), 8, 0, 8, 2);
        if (!m->note.empty()) {
            UObject* n = NewText(i18n::Tr(m->note).c_str(), 20);
            umg::SetTextColor(n, 1, 0.72f, 0.3f);
            umg::SetPadding(umg::AddChild(list, n), 8, 0, 8, 6);
        }
        if (m->loaded) {
            for (const Toggle& t : toggles) {
                if (!m->Owns(t.owner)) continue;
                Row tr = AddRow(list, t.label, "", false, 0);
                SetOnOff(tr, t.value && *t.value);
                gActions[tr.button] = Action{Action::FlipToggle, "", false, t.value, t.label, t.owner};
                gDetailRows.push_back(tr);
                gDetailValues.push_back(t.value);
            }
            for (auto& w : windows) {
                if (!m->Owns(w.second->owner) || !w.second->listed) continue;
                Row wr = AddRow(list, w.second->title, "", false, 0);
                SetState(wr, i18n::Tr("OPEN >").c_str(), kLink);
                Action a{Action::OpenWindow};
                a.id = w.first;
                gActions[wr.button] = a;
                gDetailRows.push_back(wr);
                gDetailValues.push_back(nullptr);
            }
            if (m->hasSettings) {
                Row sr = AddRow(list, i18n::Tr("SETTINGS"), "", false, 0);
                SetState(sr, i18n::Tr("OPEN >").c_str(), kLink);
                gActions[sr.button] = Action{Action::OpenSettings, "", false, nullptr, m->name, m->Owner()};
                gDetailRows.push_back(sr);
                gDetailValues.push_back(nullptr);
            }
        }
        SetPanelList(list);
    } else {
        for (size_t i = 0; i < gDetailRows.size(); ++i)
            if (gDetailValues[i]) SetOnOff(gDetailRows[i], *gDetailValues[i] != 0);
    }
}

void OpenDetail(const std::string& id) {
    gDetailId = id;
    gDetailKey.clear();
    RefreshPanel();
}

void CloseWindows() {
    std::lock_guard<std::mutex> l(gMu);
    for (auto& w : gWindows) w.second.open = false;
}

UObject* MenuButtons() {  // the main menu's VerticalBox ButtonPanel (PLAY / OPTIONS / EXIT / MODS)
    if (!gMenuExit || !engine::IsValid(gMenuExit)) return nullptr;
    UObject* exitPanel = umg::ParentOf(gMenuExit);
    return exitPanel ? umg::ParentOf(exitPanel) : nullptr;
}

void SetOpen(bool open) {
    if (open) CloseWindows();
    gOpen = open;
    CloseDetail();
    if (UObject* buttons = engine::IsMainMenu() ? MenuButtons() : nullptr)
        umg::SetVisibility(buttons, open ? umg::Vis::Collapsed : umg::Vis::SelfHitTestInvisible);
    gArmed.clear();
    if (!gMods.host) return;
    umg::SetVisibility(gMods.host, open ? umg::Vis::Visible : umg::Vis::Collapsed);
    if (open) RefreshPanel();
}

// ------------------------------------------------------------------ mod windows (widgets)
std::string FormatNumber(float v, float step) {
    int decimals = 0;
    for (float s = step; s > 0 && s < 0.999f && decimals < 4; s *= 10) ++decimals;
    char buf[32];
    snprintf(buf, sizeof buf, "%.*f", decimals, v);
    return buf;
}

UObject* SmallButton(const char* text, Action a) {
    UObject* b = NewButton();
    UObject* s = umg::AddChild(b, NewText(text, 30));
    umg::SetAlign(s, umg::HCenter, umg::VCenter);
    umg::SetPadding(s, 22, 6, 22, 6);
    gActions[b] = a;
    return b;
}

void BuildWindowList(int id, Window& w) {  // gMu held
    UObject* list = umg::New(umg::Class("VerticalBox"));
    for (int cid : w.controls) {
        auto it = gControls.find(cid);
        if (it == gControls.end()) continue;
        Control& c = it->second;
        Action a;
        a.id = cid;
        c.shownText = c.text;
        c.row = Row{};
        switch (c.kind) {
            case Control::Label: {
                c.textW = NewText(c.text.c_str(), 24);
                umg::SetPadding(umg::AddChild(list, c.textW), 8, 10, 8, 2);
                break;
            }
            case Control::Button: {
                UObject* b = NewButton();
                c.textW = NewText(c.text.c_str(), 28);
                UObject* s = umg::AddChild(b, c.textW);
                umg::SetAlign(s, umg::HCenter, umg::VCenter);
                umg::SetPadding(s, 24, 10, 24, 10);
                umg::SetPadding(umg::AddChild(list, b), 0, 10, 8, 0);
                a.kind = Action::Click;
                gActions[b] = a;
                break;
            }
            case Control::Check: {
                c.row = AddRow(list, c.text, "", false, 0);
                SetOnOff(c.row, c.check && *c.check);
                a.kind = Action::Flip;
                gActions[c.row.button] = a;
                break;
            }
            case Control::Number: {  // [ label ......  -  value  + ] on a row-styled background
                UObject* bg = NewButton();
                UObject* line = umg::New(umg::Class("HorizontalBox"));
                c.textW = NewText(c.text.c_str(), 24);
                UObject* s = umg::AddChild(line, c.textW);
                umg::SetFill(s, 1);
                umg::SetAlign(s, umg::HLeft, umg::VCenter);
                a.kind = Action::Step;
                a.dir = -1;
                umg::SetAlign(umg::AddChild(line, SmallButton("-", a)), umg::HRight, umg::VCenter);
                c.row.state = NewText(FormatNumber(c.number ? *c.number : 0, c.step).c_str(), 26);
                c.row.shown = "";
                UObject* cell = umg::New(umg::Class("SizeBox"));  // fixed width: the -/+ line up row to row
                umg::Call1(cell, "SetWidthOverride", 150.f);
                umg::SetAlign(umg::AddChild(cell, c.row.state), umg::HCenter, umg::VCenter);
                s = umg::AddChild(line, cell);
                umg::SetAlign(s, umg::HCenter, umg::VCenter);
                a.dir = 1;
                umg::SetAlign(umg::AddChild(line, SmallButton("+", a)), umg::HRight, umg::VCenter);
                s = umg::AddChild(bg, line);
                umg::SetAlign(s, umg::HFill, umg::VCenter);
                umg::SetPadding(s, 24, 4, 8, 4);
                umg::SetPadding(umg::AddChild(list, bg), 0, 4, 8, 0);
                c.row.button = bg;  // a tap on the background itself does nothing
                break;
            }
        }
    }
    if (w.controls.empty()) umg::AddChild(list, NewText(i18n::Tr("(empty)").c_str(), 24));
    SetList(w.frame, list);
    w.builtVersion = w.version;
    (void)id;
}

void RefreshWindowValues(Window& w) {  // gMu held
    if (w.shownTitle != w.title) { umg::SetText(w.frame.title, w.title.c_str()); w.shownTitle = w.title; }
    for (int cid : w.controls) {
        auto it = gControls.find(cid);
        if (it == gControls.end()) continue;
        Control& c = it->second;
        if (c.textW && c.shownText != c.text) { umg::SetText(c.textW, c.text.c_str()); c.shownText = c.text; }
        if (c.kind == Control::Check && c.row.button) SetOnOff(c.row, c.check && *c.check);
        if (c.kind == Control::Number && c.row.state) {
            std::string v = FormatNumber(c.number ? *c.number : 0, c.step);
            if (v != c.row.shown) { umg::SetText(c.row.state, v.c_str()); c.row.shown = v; }
        }
    }
}

void UpdateWindows(bool refreshValues) {
    std::vector<UObject*> dead;
    std::lock_guard<std::mutex> l(gMu);
    dead.swap(gDeadFrames);
    for (UObject* host : dead) {
        if (!engine::IsValid(host)) continue;
        umg::SetVisibility(host, umg::Vis::Collapsed);
        umg::Call1(host, "RemoveFromParent", uint8_t(0));
    }
    for (auto& e : gWindows) {
        Window& w = e.second;
        if (w.open && !w.frame.host) {
            w.frame = BuildFrame(w.title.c_str());
            w.shownTitle = w.title;
            Action close{Action::CloseWindow};
            close.id = e.first;
            gActions[w.frame.close] = close;
        }
        if (w.open && w.builtVersion != w.version) BuildWindowList(e.first, w);
        if (w.frame.host && w.open != w.shown) {
            umg::SetVisibility(w.frame.host, w.open ? umg::Vis::Visible : umg::Vis::Collapsed);
            w.shown = w.open;
        }
        if (w.open && refreshValues) RefreshWindowValues(w);
    }
}

void BuildOverlay() {
    using namespace umg;
    gRoot = New(Class("CanvasPanel"), nullptr, nullptr, /*root=*/true);
    if (!gRoot) return;
    SetVisibility(gRoot, Vis::SelfHitTestInvisible);  // empty space passes touches to the game

    gGameBtn = NewButton();
    AddChild(gGameBtn, NewText(i18n::Tr("MODS").c_str(), 34));
    if (!gStyleBtn) SetButtonColor(gGameBtn, 0.02f, 0.25f, 0.35f, 0.9f);
    // top centre: the right edge holds ARK's notices
    SetCanvasLayout(AddChild(gRoot, gGameBtn), 0.5f, 0, 0.5f, 0, 0, 12, 220, 84, 0.5f, 0);
    gActions[gGameBtn] = Action{Action::TogglePanel};

    BuildModsPanel();
    gDetail = Frame{};
    gDetailId.clear();
    for (UObject* style : {gStyleBtn, gStyleText, gStyleScroll}) {
        if (!style) continue;
        AddChild(gRoot, style);  // keeps the copies (and the textures they use) alive
        SetVisibility(style, Vis::Collapsed);
    }
    {
        std::lock_guard<std::mutex> l(gMu);  // windows get rebuilt in the new tree when shown
        for (auto& w : gWindows) { w.second.frame = Frame{}; w.second.builtVersion = -1; w.second.shown = false; }
    }
    gOpen = false;
    gGameBtnShown = -1;
}

// ---- main menu: a MODS entry right under EXIT, copied from it
// A widget of the live main menu (not the menu class's template tree, which uses the same names).
UObject* FindMenuWidget(const char* cls, const char* name) {
    static UObject* classClass = engine::FindObject("/Script/CoreUObject.Class");
    UObject* wanted = cls ? umg::Class(cls) : nullptr;  // nullptr: any class
    ue4::FFixedUObjectArray& arr = engine::Objects()->ObjObjects;
    for (int i = 0; i < arr.NumElements; ++i) {
        UObject* o = arr.Objects[i].Object;
        if (!o || (wanted && reinterpret_cast<UObject*>(o->ClassPrivate) != wanted) || engine::Name(o) != name) continue;
        bool archetype = false;
        for (UObject* out = o->OuterPrivate; out && !archetype; out = out->OuterPrivate)
            archetype = engine::IsA(out, classClass) || engine::IsCDO(out);
        if (!archetype && engine::Path(o).find("MainMenuUI_C") != std::string::npos) return o;
    }
    return nullptr;
}

UObject* FirstChild(UObject* panel) { return umg::ChildCount(panel) > 0 ? umg::ChildAt(panel, 0) : nullptr; }

void AddMenuEntry() {
    UObject* exitBtn = FindMenuWidget("Button", "ExitButton");
    if (!exitBtn) return;
    if (exitBtn == gMenuExit && engine::IsValid(gMenuMods) && umg::ParentOf(gMenuMods)) return;  // already there
    gMenuExit = exitBtn;
    UObject* exitPanel = umg::ParentOf(exitBtn);  // CanvasPanel ExitPanel
    UObject* list = umg::ParentOf(exitPanel);     // VerticalBox ButtonPanel
    UObject* scale = FirstChild(exitBtn);         // ScaleBox
    UObject* text = scale ? FirstChild(scale) : nullptr;
    if (!exitPanel || !list || !scale || !text) { LOGE("ui: main menu layout not as expected"); return; }

    UObject* tree = exitBtn->OuterPrivate;  // the menu's WidgetTree
    UObject* p = umg::New(umg::Class("CanvasPanel"), exitPanel, tree);
    UObject* b = umg::New(umg::Class("Button"), exitBtn, tree);
    UObject* sb = umg::New(umg::Class("ScaleBox"), scale, tree);
    UObject* tb = umg::New(umg::Class("TextBlock"), text, tree);
    if (!p || !b || !sb || !tb) { LOGE("ui: cannot copy the EXIT button"); return; }
    umg::SetText(tb, i18n::Tr("MODS").c_str());
    umg::CopySlot(umg::AddChild(sb, tb), umg::SlotOf(text));
    umg::CopySlot(umg::AddChild(b, sb), umg::SlotOf(scale));
    umg::CopySlot(umg::AddChild(p, b), umg::SlotOf(exitBtn));
    umg::CopySlot(umg::AddChild(list, p), umg::SlotOf(exitPanel));
    int n = umg::ChildCount(list);  // the list has a fixed height: make room for one more row
    if (n > 1) umg::ScaleCanvasHeight(umg::SlotOf(list), float(n) / float(n - 1));
    gActions.erase(gMenuMods);
    gActions[b] = Action{Action::TogglePanel};
    gMenuMods = b;
    gMenuMirror = {{p, exitPanel}, {b, exitBtn}, {sb, scale}, {tb, text}};

    if (!gStyleBtn) {  // first sight of the menu: remember its look for the overlay
        gStyleBtn = umg::New(umg::Class("Button"), exitBtn);
        gStyleText = umg::New(umg::Class("TextBlock"), text);
        if (UObject* sb = FindMenuWidget(nullptr, "ScrollBoxAutoSize_0"))  // the patch notes list
            gStyleScroll = umg::New(reinterpret_cast<UObject*>(sb->ClassPrivate), sb);
        LOG("ui: scroll box class %s", gStyleScroll ? engine::Name(reinterpret_cast<UObject*>(gStyleScroll->ClassPrivate)).c_str() : "none");
        if (gRoot) {  // rebuild the overlay with that look (the old tree just stays hidden)
            umg::HideFromViewport(gRoot);
            gActions.clear();
            gActions[b] = Action{Action::TogglePanel};
            gRoot = nullptr;
            gShownWorld = nullptr;
        }
    }
    LOG("ui: MODS entry added under EXIT in the main menu");
}

void ApplyEnable(void* p) {
    if (mods::Busy()) { dispatch::Post(ApplyEnable, p, nullptr); return; }  // not while a script runs
    auto* q = static_cast<std::pair<std::string, bool>*>(p);
    mods::SetEnabled(q->first, q->second);
    delete q;
}

// A control action: change the value under the lock, call the mod outside it.
void ApplyControl(const Action& a) {
    ArkUiFn click = nullptr;
    ArkUiChangedFn changed = nullptr;
    void* user = nullptr;
    float value = 0;
    {
        std::lock_guard<std::mutex> l(gMu);
        auto it = gControls.find(a.id);
        if (it == gControls.end()) return;  // its mod was unloaded meanwhile
        Control& c = it->second;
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
            case Action::TogglePanel: SetOpen(!gOpen); break;
            case Action::ClosePanel:  // BACK: from a mod's page to the list, from the list out
                if (!gDetailId.empty()) { CloseDetail(); RefreshPanel(); }
                else SetOpen(false);
                break;
            case Action::EnableMod:  // loading/unloading never happens in the middle of input handling
                dispatch::Post(ApplyEnable, new std::pair<std::string, bool>(a.file, a.enable), nullptr);
                break;
            case Action::FlipToggle: {
                bool alive;
                { std::lock_guard<std::mutex> l(gMu);
                  alive = std::any_of(gToggles.begin(), gToggles.end(),
                                      [&](const Toggle& t) { return t.value == a.value && t.owner == a.owner; }); }
                if (!alive) break;  // its mod was unloaded meanwhile
                *a.value = !*a.value;
                mods::SaveToggle(a.owner, a.label, *a.value);  // remembered across restarts
                break;
            }
            case Action::OpenWindow: ShowWindow(a.id, 1); break;
            case Action::OpenSettings: OpenSettingsWindow(a.owner, a.label); break;
            case Action::DumpSdk: {  // a few seconds on the game thread: the game pauses meanwhile
                bool ok = mods::DumpSdk();
                gInfoOverride = i18n::Tr(ok ? "SDK written to ArkMods/sdk/sdk.txt" : "SDK dump failed - see loader.log");
                gInfoFrame = gFrame;
                break;
            }
            case Action::SelectMod: gSelected = a.file; gArmed.clear(); break;
            case Action::TrashMod:
                gSelected = a.file;
                if (gArmed == a.file && gFrame - gArmedFrame <= 120) {
                    gArmed.clear();
                    bool ok = mods::RemoveMod(a.file);
                    gInfoOverride = i18n::Tr(ok ? "Moved to ArkMods/.trash" : "Could not remove it - see loader.log");
                    gInfoFrame = gFrame;
                } else {
                    gArmed = a.file;
                    gArmedFrame = gFrame;
                }
                break;
            case Action::ViewMod: gSelected = a.file; OpenDetail(a.file); break;
            case Action::CloseDetail: CloseDetail(); RefreshPanel(); break;
            case Action::Refresh:
                mods::Rescan();
                gRowsKey.clear();
                gInfoOverride = i18n::Tr("Mods folder checked");
                gInfoFrame = gFrame;
                break;
            case Action::CloseWindow: ShowWindow(a.id, 0); break;
            case Action::Click:
            case Action::Flip:
            case Action::Step: ApplyControl(a); break;
            case Action::Nothing: break;
        }
    }
}

void UiTick(void*) {
    ++gFrame;
    ApplyActions();
    const bool menu = engine::IsMainMenu();
    if (menu && gFrame % 10 == 0) AddMenuEntry();
    if (menu) for (auto& m : gMenuMirror) umg::Mirror(m.first, m.second);
    if (!gRoot) BuildOverlay();
    if (!gRoot) return;
    UObject* world = engine::World();
    if (world && world != gShownWorld && umg::ShowOnViewport(gRoot, 1000)) {  // map loads clear the viewport
        gShownWorld = world;
        SetOpen(false);
        CloseWindows();
        LOG("ui: MODS panel ready on the viewport (%s)", engine::Name(world).c_str());
    }
    bool closePanel;
    { std::lock_guard<std::mutex> l(gMu); closePanel = gClosePanel; gClosePanel = false; }
    if (closePanel && gOpen) SetOpen(false);
    UpdateWindows(gFrame % 10 == 0);
    if (gOpen && gFrame % 10 == 0) {
        RefreshPanel();
        RefreshDetail();
    }
    // Hidden in the main menu (it has its own entry), under an open frame, and while the player has
    // no character (death / respawn screens: the button would cover the game's own UI there).
    static bool hasPawn = false;
    if (gFrame % 30 == 0) {
        static int pawnOff = engine::PropertyOffset(engine::FindObject("/Script/Engine.Controller"), "Pawn");
        UObject* pc = menu ? nullptr : engine::LocalPlayerController();
        hasPawn = pc && pawnOff >= 0 && At<UObject*>(pc, pawnOff);
    }
    const int showGameBtn = !menu && !AnyOpen() && hasPawn;
    if (showGameBtn != gGameBtnShown) {
        umg::SetVisibility(gGameBtn, showGameBtn ? umg::Vis::Visible : umg::Vis::Collapsed);
        gGameBtnShown = showGameBtn;
    }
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
    wchar_t w[128];
    int n = 0;
    for (; s[n] && n < 127; ++n) w[n] = wchar_t(static_cast<unsigned char>(s[n]));
    w[n] = 0;
    char p[96] = {};
    ue4::FString str;
    str.Data = w; str.Num = str.Max = n + 1;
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
}  // namespace

int AddLabel(int window, const char* text) {
    Control c;
    c.kind = Control::Label;
    c.text = text ? text : "";
    return AddControl(window, std::move(c));
}

int AddButton(int window, const char* text, ArkUiFn fn, void* user) {
    Control c;
    c.kind = Control::Button;
    c.text = text ? text : "";
    c.click = fn;
    c.user = user;
    return AddControl(window, std::move(c));
}

int AddCheck(int window, const char* label, int* value, ArkUiChangedFn fn, void* user) {
    if (!value) return 0;
    Control c;
    c.kind = Control::Check;
    c.text = label ? label : "";
    c.check = value;
    c.changed = fn;
    c.user = user;
    return AddControl(window, std::move(c));
}

int AddNumber(int window, const char* label, float* value, float min, float max, float step, ArkUiChangedFn fn, void* user) {
    if (!value || !(max >= min)) return 0;
    Control c;
    c.kind = Control::Number;
    c.text = label ? label : "";
    c.number = value;
    c.min = min;
    c.max = max;
    c.step = step > 0 ? step : 1;
    c.changed = fn;
    c.user = user;
    return AddControl(window, std::move(c));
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
    if (open) {  // one frame at a time
        for (auto& o : gWindows) o.second.open = false;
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
