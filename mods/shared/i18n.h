// Translations for the mod libraries (arkml.ui, arkml.modmenu): a thin client of the
// "arkml.i18n" service. Without that mod everything stays English.
// Texts come from the library's own folder: lang/<language>.txt ("English = translation").
#pragma once
#include <cstdint>
#include <string>

namespace i18n {

std::string Tr(const std::string& en);                 // this library's translation first
std::string Tr(const std::string& en, const void* owner);  // a mod's own translation first (window texts)
std::string Lang();                                    // "en" without the i18n mod
uint32_t Revision();                                   // changes when texts must be built again

}  // namespace i18n
