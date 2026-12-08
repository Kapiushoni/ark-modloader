// arkml.ui: the UI library as a mod: mod windows, panel toggles, SETTINGS, HUD drawing and touches.
// The MODS screen itself is another mod (arkml.modmenu) built on this one.
// Provides the "arkml.ui" service (the loader forwards the ui_* entries of ArkModAPI to it) and
// the UI:: namespace for scripts.
#include <arkmod.h>

#include "engine.h"
#include "i18n.h"
#include "log.h"
#include "script_ui.h"
#include "shim.h"
#include "ui.h"

namespace {

void RemoveOwner(const void* owner) {
    scriptui::RemoveOwner(owner);  // script records first: they point at controls of the owner
    ui::RemoveOwner(owner);
}
int WindowVisible(int w) { return ui::WindowVisible(w) ? 1 : 0; }

const ArkUiService kService = {
    ARKML_UI_SERVICE_VERSION, ui::AddToggle, ui::AddDraw, ui::AddTouch, RemoveOwner, ui::DrawRect, ui::DrawText,
    ui::NewWindow, ui::AddLabel, ui::AddButton, ui::AddCheck, ui::AddNumber, ui::SetText, ui::ShowWindow, WindowVisible,
    ui::Overlay, ui::Style, ui::OnClick, ui::Items, ui::OpenSettings, ui::SetModal, ui::AnyWindowOpen,
    ui::AddHeader, ui::AddSeparator, ui::AddSpacer, ui::BeginRow, ui::EndRow, ui::AddTab, ui::AddChoice, ui::AddSlider,
    ui::AddInput, ui::AddProgress, ui::AddImage, ui::Remove, ui::SetVisible, ui::SetEnabled, ui::SetColor,
    ui::SetOptions, ui::WindowLayout, ui::SetTab, ui::GetTab};

}  // namespace

extern "C" __attribute__((visibility("default"))) int ArkMod_Init(const ArkModAPI* api) {
    if (!shim::Init(api)) {
        api->log("arkml.ui needs ArkModLoader 1.0 or newer");
        return 1;
    }
    if (!engine::InitWithResolver(api->find_symbol)) return 2;
    if (!ui::Init()) {
        LOGE("ui: init failed, no MODS panel");
        return 3;
    }
    // Look of the windows (MODS -> ArkModLoader UI -> SETTINGS).
    api->config_string("window_opacity", "0.92");
    api->config_range("window_opacity", 0.2f, 1.f, 0.05f);
    api->config_string("text_scale", "1");
    api->config_range("text_scale", 0.6f, 1.6f, 0.05f);
    api->provide_service("arkml.ui", &kService);
    if (void* e = api->script_engine()) scriptui::Register(static_cast<asIScriptEngine*>(e));
    return 0;
}
