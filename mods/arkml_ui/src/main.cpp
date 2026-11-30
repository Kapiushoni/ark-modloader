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
    ui::Overlay, ui::Style, ui::OnClick, ui::Items, ui::OpenSettings, ui::SetModal, ui::AnyWindowOpen};

}  // namespace

extern "C" __attribute__((visibility("default"))) int ArkMod_Init(const ArkModAPI* api) {
    if (!shim::Init(api)) {
        api->log("arkml.ui needs ArkModLoader 1.0 or newer");
        return 1;
    }
    if (!engine::InitWithResolver(api->find_symbol)) return 2;
    i18n::Init(api->mods_dir);
    if (!ui::Init()) {
        LOGE("ui: init failed, no MODS panel");
        return 3;
    }
    api->provide_service("arkml.ui", &kService);
    if (void* e = api->script_engine()) scriptui::Register(static_cast<asIScriptEngine*>(e));
    return 0;
}
