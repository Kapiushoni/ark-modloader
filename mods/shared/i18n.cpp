#include "i18n.h"

#include <dlfcn.h>

#include "arkml_services.h"
#include "shim.h"

namespace i18n {
namespace {

const ArkI18nService* Service() {
    // Looked up every time: the i18n mod may be loaded, reloaded or removed while we run.
    auto* s = static_cast<const ArkI18nService*>(shim::api ? shim::api->get_service("arkml.i18n") : nullptr);
    return s && s->version >= 1 ? s : nullptr;
}

const void* Self() {  // our library's base: the owner token the loader knows us by
    static const void* base = [] {
        Dl_info info{};
        return dladdr(reinterpret_cast<void*>(&Self), &info) ? info.dli_fbase : nullptr;
    }();
    return base;
}

}  // namespace

std::string Tr(const std::string& en, const void* owner) {
    const ArkI18nService* s = Service();
    return s ? std::string(s->tr(en.c_str(), owner)) : en;
}

std::string Tr(const std::string& en) { return Tr(en, Self()); }

std::string Lang() {
    const ArkI18nService* s = Service();
    return s ? s->lang() : "en";
}

uint32_t Revision() {
    const ArkI18nService* s = Service();
    return s ? s->revision() : 0;
}

}  // namespace i18n
