// arkml.modmenu: the MODS screen, built on the arkml.ui library.
#include <arkmod.h>

#include "engine.h"
#include "i18n.h"
#include "menu.h"
#include "shim.h"
#include "umg.h"

extern "C" __attribute__((visibility("default"))) int ArkMod_Init(const ArkModAPI* api) {
    if (!shim::Init(api)) {
        api->log("arkml.modmenu needs ArkModLoader 1.0 or newer");
        return 1;
    }
    auto* ui = static_cast<const ArkUiService*>(api->get_service("arkml.ui"));
    if (!ui || ui->version < 2) {
        api->log("arkml.modmenu needs arkml.ui 1.1 or newer");
        return 2;
    }
    if (!engine::InitWithResolver(api->find_symbol)) return 3;
    i18n::Init(api->mods_dir);
    if (!umg::Init()) return 4;
    return menu::Start(ui) ? 0 : 5;
}

extern "C" __attribute__((visibility("default"))) void ArkMod_Shutdown() { menu::Stop(); }
