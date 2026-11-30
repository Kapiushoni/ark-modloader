#include "shim.h"

#include <sys/syscall.h>
#include <unistd.h>

#include <cstdarg>
#include <cstdio>

#include "dispatch.h"
#include "engine.h"
#include "hook.h"
#include "log.h"

namespace shim {
const ArkModAPI* api = nullptr;
const ArkLoaderService* loader = nullptr;

bool Init(const ArkModAPI* a) {
    api = a;
    if (a->version < 4) return false;
    loader = static_cast<const ArkLoaderService*>(a->get_service("loader"));
    return loader && loader->version >= ARKML_LOADER_SERVICE_VERSION;
}
}  // namespace shim

using shim::api;
using shim::loader;

// ------------------------------------------------------------------ loader internals -> API
namespace dispatch {
void CallOriginal(ue4::UObject* obj, ue4::UObject* func, void* params) {
    api->process_event(reinterpret_cast<UObject*>(obj), reinterpret_cast<UObject*>(func), params);
}
void Post(ArkTask task, void* user, const void*) { api->run_on_game_thread(task, user); }
void AddTick(ArkTask task, void* user, const void*) { api->on_tick(task, user); }
bool OnGameThread() { return uint32_t(syscall(SYS_gettid)) == engine::GameThreadId(); }
}  // namespace dispatch

namespace hook {
void* InlineHook(void* target, void* replacement, const char** err) {
    void* orig = api->inline_hook(target, replacement);
    if (!orig && err) *err = "inline hook failed (see loader.log)";
    return orig;
}
}  // namespace hook

namespace logx {
void OpenFile(const char*) {}
void WriteV(int, const char*, const char* fmt, va_list ap) {
    char buf[1024];
    vsnprintf(buf, sizeof buf, fmt, ap);
    api->log("%s", buf);
}
void Write(int prio, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    WriteV(prio, nullptr, fmt, ap);
    va_end(ap);
}
}  // namespace logx

// ------------------------------------------------------------------ loader service
namespace mods {

std::vector<ui::ModRow> PanelRows() {
    std::vector<ui::ModRow> rows;
    ArkModInfo info[128];
    int n = loader->mods(info, 128);
    for (int i = 0; i < n && i < 128; ++i) {
        const ArkModInfo& m = info[i];
        ui::ModRow r{m.id, m.name, m.enabled != 0, m.loaded != 0, m.note, {}, m.has_settings != 0};
        r.owners.assign(m.owners, m.owners + m.owner_count);
        if (shim::loader->version >= 2) {
            r.version = m.version ? m.version : "";
            r.description = m.description ? m.description : "";
            r.authors = m.authors ? m.authors : "";
            r.icon = m.icon ? m.icon : "";
        }
        rows.push_back(std::move(r));
    }
    return rows;
}

void SetEnabled(const std::string& id, bool enabled) { loader->set_enabled(id.c_str(), enabled); }

std::vector<ui::Setting> Settings(const void* owner) {
    std::vector<ui::Setting> out;
    ArkSettingInfo info[128];
    int n = loader->settings(owner, info, 128);
    for (int i = 0; i < n && i < 128; ++i)
        out.push_back(ui::Setting{info[i].key, info[i].value, info[i].ranged != 0, info[i].min, info[i].max, info[i].step});
    return out;
}

void SaveSetting(const void* owner, const std::string& key, const std::string& value) {
    loader->save_setting(owner, key.c_str(), value.c_str());
}
void RestoreToggle(const void* owner, const std::string& label, int* value) { loader->restore_toggle(owner, label.c_str(), value); }
void SaveToggle(const void* owner, const std::string& label, int value) { loader->save_toggle(owner, label.c_str(), value); }
bool Busy() { return loader->busy() != 0; }
bool DumpSdk() { return loader->dump_sdk("") != 0; }
void Rescan() { if (loader->version >= 2) loader->rescan(); }
bool RemoveMod(const std::string& id) { return loader->version >= 2 && loader->remove_mod(id.c_str()) != 0; }
std::string IconsDir() { return std::string(api->mod_dir()) + "/icons"; }

}  // namespace mods
