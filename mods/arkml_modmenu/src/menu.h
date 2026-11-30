// The MODS screen as a mod (see menu.cpp).
#pragma once
#include "arkml_services.h"

namespace menu {
bool Start(const ArkUiService* ui);  // game thread, from ArkMod_Init
void Stop();                         // ArkMod_Shutdown: our widgets leave the screen
}  // namespace menu
