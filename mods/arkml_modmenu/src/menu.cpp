// arkml.modmenu: the MODS screen (list of mods with icons, versions, authors, enable box, bin,
// VIEW page, BACK / REFRESH / DUMP SDK), the MODS entry in the main menu and the MODS button in
// game. Data comes from the loader ("loader" service); widgets go on the overlay of the UI
// library ("arkml.ui" service), which also routes the taps on our buttons back here.
#include "menu.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include <dlfcn.h>

#include "engine.h"
#include "i18n.h"
#include "log.h"
#include "shim.h"
#include "texture.h"
#include "umg.h"

namespace menu {
namespace {

using engine::UObject;
using ue4::At;
using ui::ModRow;

const ArkUiService* gUi = nullptr;
const ArkUiService* Ui() { return gUi; }

// Look of the game's own widgets (copies kept by the UI library; null until the main menu was seen).
UObject *gRoot, *gStyleBtn, *gStyleText, *gStyleScroll, *gGameBtn;
UObject* gShownRoot = nullptr;
UObject* gShownWorld = nullptr;
int gGameBtnShown = -1;
UObject* gMenuExit = nullptr;  // live main-menu EXIT button we copied
UObject* gMenuMods = nullptr;  // our MODS copy of it
std::vector<std::pair<UObject*, UObject*>> gMenuMirror;  // (copy, original): menu animations move the originals

struct Action {
    enum Kind { Nothing, TogglePanel, ClosePanel, EnableMod, FlipToggle, OpenWindow, OpenSettings, DumpSdk,
                SelectMod, TrashMod, ViewMod, Refresh, CloseDetail } kind = Nothing;
    std::string file;
    bool enable = false;
    int* value = nullptr;
    std::string label;
    const void* owner = nullptr;
    int id = 0;
};
std::map<UObject*, Action> gActions;  // our buttons -> what a tap does
std::vector<Action> gPending;
int gFrame = 0;

void Tapped(void* button) {
    auto it = gActions.find(static_cast<UObject*>(button));
    if (it != gActions.end()) gPending.push_back(it->second);
}
const void* Self() {  // our library: the UI drops our click handlers when it unloads
    Dl_info info{};
    return dladdr(reinterpret_cast<void*>(&Tapped), &info) ? info.dli_fbase : nullptr;
}
void Bind(UObject* b, Action a) {
    gActions[b] = a;
    gUi->on_click(b, Tapped, b, Self());
}
void Unbind(UObject* b) {
    if (!b || !gActions.erase(b)) return;
    gUi->on_click(b, nullptr, nullptr, nullptr);
}

// A mod's toggles and listed windows, from the UI library.
struct Toggle { std::string label; int* value; const void* owner; };
struct Window { std::string title; const void* owner; bool listed = true; };
std::vector<Window> gWinStore;
void Items(const ModRow& m, std::vector<Toggle>* toggles, std::vector<std::pair<int, Window*>>* windows) {
    ArkUiItem items[128];
    int n = std::min(gUi->items(m.owners.data(), int(m.owners.size()), items, 128), 128);
    gWinStore.clear();
    gWinStore.reserve(n);
    for (int i = 0; i < n; ++i) {
        if (items[i].kind == 0) toggles->push_back(Toggle{items[i].label, items[i].value, items[i].owner});
        else {
            gWinStore.push_back(Window{items[i].label, items[i].owner, true});
            windows->push_back({items[i].window, &gWinStore.back()});
        }
    }
}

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
    // the first character, not byte: a translated name may start with a two-byte letter ("Языки")
    size_t len = m.name.empty() ? 0 : 1;
    while (len < m.name.size() && (static_cast<unsigned char>(m.name[len]) & 0xC0) == 0x80) ++len;
    std::string initial = len ? m.name.substr(0, len) : "?";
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

    // The menu and the library it runs on cannot be switched off or removed from the menu itself
    // (there would be no way back in game).
    const bool required = m.id == "arkml.ui" || m.id == "arkml.modmenu";
    if (required) {
        UObject* req = NewText(i18n::Tr("REQUIRED").c_str(), 20);
        umg::SetTextColor(req, kTextDim.r, kTextDim.g, kTextDim.b);
        s = umg::AddChild(line, req);
        umg::SetAlign(s, umg::HRight, umg::VCenter);
        umg::SetPadding(s, 0, 0, 24, 0);
    } else {
        s = umg::AddChild(line, IconButton(UiIcon(m.enabled ? "check_on" : "check_off"), 58, &r.check, &r.checkImg));
        umg::SetAlign(s, umg::HRight, umg::VCenter);
        s = umg::AddChild(line, IconButton(UiIcon("trash"), 50, &r.trash, &r.trashImg));
        umg::SetAlign(s, umg::HRight, umg::VCenter);
        umg::SetPadding(s, 10, 0, 10, 0);
    }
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

    Bind(r.bg, Action{Action::SelectMod, m.id});
    if (r.check) Bind(r.check, Action{Action::EnableMod, m.id, !m.enabled});
    if (r.trash) Bind(r.trash, Action{Action::TrashMod, m.id});
    Bind(r.view, Action{Action::ViewMod, m.id});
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
        Bind(btn, Action{b.kind});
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
    for (ModRow& m : gModInfo) {  // a mod's lang/<language>.txt may translate its name and description
        m.name = i18n::Tr(m.name, m.Owner());
        if (!m.description.empty()) m.description = i18n::Tr(m.description, m.Owner());
    }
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
            for (UObject* b : {r.bg, r.check, r.trash, r.view}) Unbind(b);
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
    Items(*m, &toggles, &windows);
    std::string key = m->name + m->version + m->authors + m->description + m->note + char('0' + m->loaded);
    for (const Toggle& t : toggles) if (m->Owns(t.owner)) key += "|t" + t.label;
    for (auto& w : windows) if (m->Owns(w.second->owner) && w.second->listed) key += "|w" + std::to_string(w.first) + w.second->title;
    key += m->hasSettings ? "|s" : "";
    if (key != gDetailKey) {
        gDetailKey = key;
        for (const Row& r : gDetailRows) Unbind(r.button);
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
                Row tr = AddRow(list, i18n::Tr(t.label, t.owner), "", false, 0);  // the action keeps the English key
                SetOnOff(tr, t.value && *t.value);
                Bind(tr.button, Action{Action::FlipToggle, "", false, t.value, t.label, t.owner});
                gDetailRows.push_back(tr);
                gDetailValues.push_back(t.value);
            }
            for (auto& w : windows) {
                if (!m->Owns(w.second->owner) || !w.second->listed) continue;
                Row wr = AddRow(list, i18n::Tr(w.second->title, w.second->owner), "", false, 0);
                SetState(wr, i18n::Tr("OPEN >").c_str(), kLink);
                Action a{Action::OpenWindow};
                a.id = w.first;
                Bind(wr.button, a);
                gDetailRows.push_back(wr);
                gDetailValues.push_back(nullptr);
            }
            if (m->hasSettings) {
                Row sr = AddRow(list, i18n::Tr("SETTINGS"), "", false, 0);
                SetState(sr, i18n::Tr("OPEN >").c_str(), kLink);
                Bind(sr.button, Action{Action::OpenSettings, "", false, nullptr, m->name, m->Owner()});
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

UObject* MenuButtons() {  // the main menu's VerticalBox ButtonPanel (PLAY / OPTIONS / EXIT / MODS)
    if (!gMenuExit || !engine::IsValid(gMenuExit)) return nullptr;
    UObject* exitPanel = umg::ParentOf(gMenuExit);
    return exitPanel ? umg::ParentOf(exitPanel) : nullptr;
}

void SetOpen(bool open) {
    gOpen = open;
    Ui()->set_modal(open ? 1 : 0);
    CloseDetail();
    if (UObject* buttons = engine::IsMainMenu() ? MenuButtons() : nullptr)
        umg::SetVisibility(buttons, open ? umg::Vis::Collapsed : umg::Vis::SelfHitTestInvisible);
    gArmed.clear();
    if (!gMods.host) return;
    umg::SetVisibility(gMods.host, open ? umg::Vis::Visible : umg::Vis::Collapsed);
    if (open) RefreshPanel();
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
    Unbind(gMenuMods);
    Bind(b, Action{Action::TogglePanel});
    gMenuMods = b;
    gMenuMirror = {{p, exitPanel}, {b, exitBtn}, {sb, scale}, {tb, text}};

    LOG("modmenu: MODS entry added under EXIT in the main menu");
}

void ApplyEnable(void* p) {
    if (mods::Busy()) { shim::api->run_on_game_thread(ApplyEnable, p); return; }  // not while a script runs
    auto* q = static_cast<std::pair<std::string, bool>*>(p);
    mods::SetEnabled(q->first, q->second);
    delete q;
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
                shim::api->run_on_game_thread(ApplyEnable, new std::pair<std::string, bool>(a.file, a.enable));
                break;
            case Action::FlipToggle: {
                bool alive = false;  // its mod may have been unloaded meanwhile
                for (const ModRow& m : gModInfo) {
                    if (!m.Owns(a.owner)) continue;
                    std::vector<Toggle> t;
                    std::vector<std::pair<int, Window*>> w;
                    Items(m, &t, &w);
                    for (const Toggle& x : t) alive |= x.value == a.value;
                }
                if (!alive) break;
                *a.value = !*a.value;
                mods::SaveToggle(a.owner, a.label, *a.value);  // remembered across restarts
                gDetailKey.clear();
                break;
            }
            case Action::OpenWindow: SetOpen(false); gUi->show_window(a.id, 1); break;
            case Action::OpenSettings: SetOpen(false); gUi->open_settings(a.owner, a.label.c_str()); break;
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
            case Action::Nothing: break;
        }
    }
}

// Builds our widgets on the UI library's overlay (again when it makes a new one).
void BuildOnOverlay() {
    using namespace umg;
    gShownRoot = gRoot;
    gActions.clear();
    gGameBtn = NewButton();
    AddChild(gGameBtn, NewText(i18n::Tr("MODS").c_str(), 34));
    if (!gStyleBtn) SetButtonColor(gGameBtn, 0.02f, 0.25f, 0.35f, 0.9f);
    // top centre: the right edge holds ARK's notices
    SetCanvasLayout(AddChild(gRoot, gGameBtn), 0.5f, 0, 0.5f, 0, 0, 12, 220, 84, 0.5f, 0);
    Bind(gGameBtn, Action{Action::TogglePanel});
    BuildModsPanel();
    gDetailId.clear();
    gOpen = false;
    gGameBtnShown = -1;
    if (gMenuMods) Bind(gMenuMods, Action{Action::TogglePanel});
}

// Another language or translation file: every text of ours is built again.
void Relocalize() {
    const bool wasOpen = gOpen;
    if (gOpen) SetOpen(false);
    for (UObject* w : {gMods.host, gGameBtn})
        if (w && engine::IsValid(w)) umg::Call1(w, "RemoveFromParent", uint8_t(0));
    BuildOnOverlay();
    if (gMenuMirror.size() == 4 && engine::IsValid(gMenuMirror[3].first))  // the MODS entry under EXIT
        umg::SetText(gMenuMirror[3].first, i18n::Tr("MODS").c_str());
    if (wasOpen) SetOpen(true);
}

void Tick(void*) {
    ++gFrame;
    gRoot = static_cast<UObject*>(gUi->overlay());
    gStyleBtn = static_cast<UObject*>(gUi->style(0));
    gStyleText = static_cast<UObject*>(gUi->style(1));
    gStyleScroll = static_cast<UObject*>(gUi->style(2));
    ApplyActions();
    const bool inMenu = engine::IsMainMenu();
    if (inMenu && gStyleBtn && gFrame % 10 == 0) AddMenuEntry();
    if (inMenu) for (auto& m : gMenuMirror) umg::Mirror(m.first, m.second);
    if (!gRoot || !gStyleBtn) return;  // the overlay takes the game's look from the main menu first
    static uint32_t langRevision = i18n::Revision();
    if (gRoot != gShownRoot) {
        BuildOnOverlay();
        langRevision = i18n::Revision();
    } else if (langRevision != i18n::Revision()) {
        langRevision = i18n::Revision();
        Relocalize();
    }
    UObject* world = engine::World();
    if (world != gShownWorld) {  // a map load: start closed
        gShownWorld = world;
        if (gOpen) SetOpen(false);
    }
    if (gOpen && gUi->any_window_open()) SetOpen(false);  // a mod window was opened: one frame at a time
    if (gOpen && gFrame % 10 == 0) RefreshPanel();
    // Hidden in the main menu (it has its own entry), while open, while a mod window is open, and
    // while the player has no character (death / respawn screens: it would cover the game's UI).
    static bool hasPawn = false;
    if (gFrame % 30 == 0) {
        static int pawnOff = engine::PropertyOffset(engine::FindObject("/Script/Engine.Controller"), "Pawn");
        UObject* pc = inMenu ? nullptr : engine::LocalPlayerController();
        hasPawn = pc && pawnOff >= 0 && At<UObject*>(pc, pawnOff);
    }
    const int show = !inMenu && !gOpen && !gUi->any_window_open() && hasPawn;
    if (show != gGameBtnShown) {
        umg::SetVisibility(gGameBtn, show ? umg::Vis::Visible : umg::Vis::Collapsed);
        gGameBtnShown = show;
    }
}

}  // namespace

bool Start(const ArkUiService* ui) {
    gUi = ui;
    shim::api->on_tick(Tick, nullptr);
    return true;
}

void Stop() {
    if (gOpen) SetOpen(false);
    for (UObject* w : {gMods.host, gGameBtn})
        if (w && engine::IsValid(w)) umg::Call1(w, "RemoveFromParent", uint8_t(0));
    if (gMenuMods && engine::IsValid(gMenuMods)) {  // our copy of EXIT in the main menu
        UObject* p = umg::ParentOf(gMenuMods);
        UObject* list = p ? umg::ParentOf(p) : nullptr;
        if (p && engine::IsValid(p)) umg::Call1(p, "RemoveFromParent", uint8_t(0));
        int n = list ? umg::ChildCount(list) : 0;  // give the menu its height back (AddMenuEntry grew it)
        if (n > 0) umg::ScaleCanvasHeight(umg::SlotOf(list), float(n) / float(n + 1));
        if (list) umg::SetVisibility(list, umg::Vis::SelfHitTestInvisible);
    }
}

}  // namespace menu
