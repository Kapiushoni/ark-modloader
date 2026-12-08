// arkml.i18n: languages and translations for the loader and every mod, as a mod.
//
// Language (config.ini "language"): game (default) = the language ARK itself is showing, device =
// the phone's language, or a code (en, ru, de, pt-BR, zh-CN...). "game_language" can switch ARK
// itself to another of its 23 languages.
//
// Translations, first match wins:
//   1. the asking mod's own file   <mod folder>/lang/<language>.txt  ("English text = translation")
//   2. any other mod's file        (so a word translated once is shared)
//   3. the game's own localization ShooterGame.locres of that language, matched by the English
//                                  text of the same key: "Wood" -> "Дерево", "BACK" -> "НАЗАД"
// Provides the "arkml.i18n" service; the loader routes ark::Lang() / ark::Tr() for scripts to it.
#include <arkmod.h>
#include <arkml_services.h>
#include <sys/stat.h>
#include <sys/system_properties.h>
#include <time.h>

#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "engine.h"
#include "locres.h"
#include "log.h"
#include "shim.h"

namespace {

using engine::UObject;
using Dict = std::unordered_map<std::string, std::string>;

std::recursive_mutex gMu;
std::string gLang = "en";       // language of mod texts
std::string gGameLang = "en";   // what ARK shows
uint32_t gRevision = 1;
std::string gSignature;         // language + every translation file's path/mtime/size: reload when it changes

std::map<std::string, Dict> gModDicts;                // mod id -> its translations
std::unordered_map<const void*, std::string> gOwnerMod;  // owner token -> mod id
Dict gGameDict;                                       // English game text -> current language
Dict gGameUpper;                                      // the same keyed by ASCII-uppercased English
std::unordered_set<std::string> gIntern;              // returned strings live as long as the game

// ------------------------------------------------------------------ text helpers
std::string Trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}

std::string LowerAscii(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    return s;
}

std::string UpperAscii(std::string s) {
    for (char& c : s) if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
    return s;
}

// True for UI-style caps text: has letters, none of them lowercase ASCII.
bool IsCaps(const std::string& s) {
    bool letter = false;
    for (unsigned char c : s) {
        if (c >= 'a' && c <= 'z') return false;
        if (c >= 'A' && c <= 'Z') letter = true;
    }
    return letter;
}

// Uppercase for the scripts the game ships (Latin-1, Latin Extended-A, Greek, Cyrillic).
std::string UpperUnicode(const std::string& utf8) {
    std::wstring w = engine::FromUtf8(utf8.c_str());
    for (wchar_t& c : w) {
        uint32_t u = uint32_t(c);
        if (u >= 'a' && u <= 'z') u -= 32;
        else if (u >= 0xE0 && u <= 0xFE && u != 0xF7) u -= 32;
        else if (u >= 0x100 && u <= 0x17F && (u & 1)) u -= 1;
        else if (u >= 0x3B1 && u <= 0x3C9 && u != 0x3C2) u -= 32;
        else if (u >= 0x430 && u <= 0x44F) u -= 32;
        else if (u >= 0x450 && u <= 0x45F) u -= 80;
        c = wchar_t(u);
    }
    return engine::ToUtf8(w.c_str());
}

// "ru-RU" -> "ru", "pt-br" -> "pt-BR", "zh_cn" -> "zh-CN"; the game keeps the region only for
// Portuguese and Chinese.
std::string NormalizeLang(std::string s) {
    s = Trim(s);
    for (char& c : s) if (c == '_') c = '-';
    size_t dash = s.find('-');
    std::string base = LowerAscii(s.substr(0, dash));
    if (dash == std::string::npos) return base;
    std::string region = UpperAscii(s.substr(dash + 1));
    if (base == "pt" || base == "zh") return base + "-" + region;
    return base;
}

const char* Intern(const std::string& s) { return gIntern.insert(s).first->c_str(); }

// ------------------------------------------------------------------ the game's language
UObject* IntlLib() {
    static UObject* cdo = nullptr;
    if (!cdo || !engine::IsValid(cdo)) cdo = engine::FindObject("/Script/Engine.Default__KismetInternationalizationLibrary");
    return cdo;
}

void Call(UObject* obj, UObject* fn, void* params) {
    shim::api->process_event(reinterpret_cast<::UObject*>(obj), reinterpret_cast<::UObject*>(fn), params);
}

std::string GameLanguage() {
    UObject* cdo = IntlLib();
    UObject* fn = cdo ? engine::FindField(cdo, "GetCurrentLanguage") : nullptr;
    int ret = fn ? engine::PropertyOffset(fn, "ReturnValue") : -1;
    if (ret < 0 || engine::ParamsSize(fn) > 64) return "en";
    alignas(16) uint8_t params[64] = {};
    Call(cdo, fn, params);
    auto* s = reinterpret_cast<ue4::FString*>(params + ret);
    std::string lang = s->Data ? engine::ToUtf8(s->Data) : "en";
    if (s->Data) engine::Realloc(s->Data, 0);  // FMemory::Free
    return NormalizeLang(lang);
}

bool SetGameLanguage(const std::string& code) {
    UObject* cdo = IntlLib();
    UObject* fn = cdo ? engine::FindField(cdo, "SetCurrentLanguage") : nullptr;
    int culture = fn ? engine::PropertyOffset(fn, "Culture") : -1;
    int save = fn ? engine::PropertyOffset(fn, "SaveToConfig") : -1;
    int ret = fn ? engine::PropertyOffset(fn, "ReturnValue") : -1;
    if (culture < 0 || engine::ParamsSize(fn) > 64) { LOGE("i18n: SetCurrentLanguage not found"); return false; }
    std::wstring w = engine::FromUtf8(code.c_str());
    alignas(16) uint8_t params[64] = {};
    auto* s = reinterpret_cast<ue4::FString*>(params + culture);
    s->Data = w.data();
    s->Num = s->Max = int32_t(w.size() + 1);
    if (save >= 0) params[save] = 0;  // only for this run; the setting re-applies it at start
    Call(cdo, fn, params);
    return ret < 0 || params[ret] != 0;
}

std::string DeviceLanguage() {
    char v[PROP_VALUE_MAX] = {};
    for (const char* p : {"persist.sys.locale", "ro.product.locale", "persist.sys.language"}) {
        if (__system_property_get(p, v) > 0) return NormalizeLang(v);
    }
    return "en";
}

// ------------------------------------------------------------------ translation files
// "English = translation" per line; '#' comments; \n and \= escapes; first occurrence of a key wins.
void ParseLangFile(const std::string& path, Dict* out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return;
    std::string data;
    char buf[4096];
    for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) data.append(buf, n);
    fclose(f);
    if (data.compare(0, 3, "\xEF\xBB\xBF") == 0) data.erase(0, 3);  // BOM
    size_t pos = 0;
    while (pos < data.size()) {
        size_t end = data.find('\n', pos);
        std::string line = data.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
        pos = end == std::string::npos ? data.size() : end + 1;
        std::string t = Trim(line);
        if (t.empty() || t[0] == '#') continue;
        // separator: the first '=' that is not escaped
        size_t eq = std::string::npos;
        for (size_t i = 0; i < t.size(); ++i) {
            if (t[i] == '\\') { ++i; continue; }
            if (t[i] == '=') { eq = i; break; }
        }
        if (eq == std::string::npos) continue;
        auto unescape = [](const std::string& s) {
            std::string r;
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] == '\\' && i + 1 < s.size()) {
                    char c = s[++i];
                    r += c == 'n' ? '\n' : c == 't' ? '\t' : c;
                } else {
                    r += s[i];
                }
            }
            return r;
        };
        // "quoted" keeps leading / trailing spaces: "  spawned, level " = ", уровень "
        auto unquote = [](std::string s) {
            if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
            return s;
        };
        std::string key = unescape(unquote(Trim(t.substr(0, eq)))), val = unescape(unquote(Trim(t.substr(eq + 1))));
        if (!key.empty() && !val.empty()) out->emplace(key, val);
    }
}

// The files to read for `lang`: the exact code, then its base language ("pt-BR" -> "pt").
std::vector<std::string> LangFiles(const std::string& dir, const std::string& lang) {
    std::vector<std::string> files{dir + "/lang/" + lang + ".txt"};
    size_t dash = lang.find('-');
    if (dash != std::string::npos) files.push_back(dir + "/lang/" + lang.substr(0, dash) + ".txt");
    return files;
}

// ------------------------------------------------------------------ the game's localization
bool LoadLocres(const std::string& lang, locres::Table* out) {
    using LoadFn = bool (*)(ue4::TArray<uint8_t>&, const wchar_t*, uint32_t);
    static auto load = reinterpret_cast<LoadFn>(
        shim::api->find_symbol("_ZN11FFileHelper15LoadFileToArrayER6TArrayIh17FDefaultAllocatorEPKwj"));
    if (!load) return false;
    std::wstring path = engine::FromUtf8(("../../../ShooterGame/Content/Localization/Game/" + lang + "/ShooterGame.locres").c_str());
    ue4::TArray<uint8_t> data{};
    bool ok = load(data, path.c_str(), 0) && data.Data && data.Num > 0;
    if (ok) ok = locres::Parse(data.Data, size_t(data.Num), out);
    if (data.Data) engine::Realloc(data.Data, 0);
    return ok;
}

void BuildGameDict(const std::string& lang) {
    gGameDict.clear();
    gGameUpper.clear();
    if (lang == "en") return;
    locres::Table en, target;
    if (!LoadLocres("en", &en) || !LoadLocres(lang, &target)) {
        LOGE("i18n: the game has no '%s' localization", lang.c_str());
        return;
    }
    for (const auto& e : en) {
        auto t = target.find(e.first);
        if (t == target.end() || t->second.empty() || e.second.empty() || t->second == e.second) continue;
        gGameDict.emplace(e.second, t->second);
        gGameUpper.emplace(UpperAscii(e.second), t->second);
    }
    LOG("i18n: %zu game texts in '%s'", gGameDict.size(), lang.c_str());
}

// ------------------------------------------------------------------ reload
struct ModFiles { std::string id; std::vector<std::string> files; std::vector<const void*> owners; };

std::vector<ModFiles> ListMods(const std::string& lang) {
    std::vector<ModFiles> out;
    ArkModInfo info[256];
    int n = shim::loader->mods(info, 256);
    for (int i = 0; i < n && i < 256; ++i) {
        ModFiles m{info[i].id ? info[i].id : "", {}, {}};
        if (info[i].dir) m.files = LangFiles(info[i].dir, lang);
        for (int k = 0; k < info[i].owner_count; ++k) m.owners.push_back(info[i].owners[k]);
        out.push_back(std::move(m));
    }
    return out;
}

std::string Stat(const std::string& path) {
    struct stat st{};
    if (stat(path.c_str(), &st) != 0) return "-";
    return std::to_string(st.st_mtime) + "/" + std::to_string(st.st_size);
}

// Language from the setting; tables again when anything changed. Game thread.
void Refresh(bool force) {
    std::string setting = LowerAscii(Trim(shim::api->config_string("language", "game")));
    std::string game = GameLanguage();
    std::string lang = setting == "game" || setting.empty() ? game
                     : setting == "device" ? DeviceLanguage()
                     : NormalizeLang(setting);
    std::vector<ModFiles> mods = ListMods(lang);
    std::string sig = lang + "|" + game;
    for (const ModFiles& m : mods) {
        sig += "|" + m.id;
        for (const std::string& f : m.files) sig += ":" + Stat(f);
        for (const void* o : m.owners) sig += "@" + std::to_string(reinterpret_cast<uintptr_t>(o));
    }
    std::lock_guard<std::recursive_mutex> l(gMu);
    if (!force && sig == gSignature) return;
    bool langChanged = lang != gLang || game != gGameLang || gSignature.empty();
    gSignature = sig;
    gGameLang = game;
    gLang = lang;
    gModDicts.clear();
    gOwnerMod.clear();
    size_t texts = 0;
    for (const ModFiles& m : mods) {
        Dict& d = gModDicts[m.id];
        for (const std::string& f : m.files) ParseLangFile(f, &d);
        texts += d.size();
        for (const void* o : m.owners) gOwnerMod[o] = m.id;
    }
    if (langChanged) BuildGameDict(lang);
    ++gRevision;
    LOG("i18n: language '%s' (setting '%s', game '%s'), %zu mod texts", lang.c_str(), setting.c_str(),
        game.c_str(), texts);
}

// ------------------------------------------------------------------ service
const char* SvcLang() {
    std::lock_guard<std::recursive_mutex> l(gMu);
    return Intern(gLang);
}

const char* SvcGameLanguage() {
    std::lock_guard<std::recursive_mutex> l(gMu);
    return Intern(gGameLang);
}

uint32_t SvcRevision() { return gRevision; }

const char* Lookup(const Dict& d, const std::string& key) {
    auto it = d.find(key);
    return it == d.end() ? nullptr : it->second.c_str();
}

const char* SvcTr(const char* text, const void* owner) {
    if (!text || !*text) return text ? text : "";
    std::lock_guard<std::recursive_mutex> l(gMu);
    if (gLang == "en") return text;
    std::string key = text;
    if (owner) {  // the mod's own translation first
        auto m = gOwnerMod.find(owner);
        if (m != gOwnerMod.end())
            if (const char* r = Lookup(gModDicts[m->second], key)) return Intern(r);
    }
    for (const auto& d : gModDicts)
        if (const char* r = Lookup(d.second, key)) return Intern(r);
    if (const char* r = Lookup(gGameDict, key)) return Intern(r);
    if (IsCaps(key))  // menu-style caps: "BACK" from the game's "Back"
        if (const char* r = Lookup(gGameUpper, key)) return Intern(UpperUnicode(r));
    return text;
}

const ArkI18nService kService = {ARKML_I18N_SERVICE_VERSION, SvcLang, SvcTr, SvcRevision, SvcGameLanguage};

// ------------------------------------------------------------------ tick
std::string gAppliedGameLang;  // what "game_language" was last applied as
std::string gOriginalGameLang; // the game's language before we first switched it ("" = never switched)

// "game_language" set: switch ARK to it; cleared: give ARK back the language it had.
void ApplyGameLanguageSetting() {
    std::string want = NormalizeLang(shim::api->config_string("game_language", ""));
    if (want == gAppliedGameLang) return;
    gAppliedGameLang = want;
    std::string now = GameLanguage();
    if (want.empty()) {
        if (!gOriginalGameLang.empty() && gOriginalGameLang != now && SetGameLanguage(gOriginalGameLang))
            LOG("i18n: the game is back to '%s'", gOriginalGameLang.c_str());
        gOriginalGameLang.clear();
        return;
    }
    if (want == now) return;
    if (gOriginalGameLang.empty()) gOriginalGameLang = now;
    if (SetGameLanguage(want)) LOG("i18n: the game switched to '%s'", want.c_str());
}

double Now() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

void Tick(void*) {
    static double next = 0;
    double now = Now();
    if (now < next) return;
    next = now + 2.0;
    ApplyGameLanguageSetting();
    Refresh(false);
}

// ArkModLoader 1.1 kept the language in ArkMods/loader.ini; carry an explicit choice over once.
void MigrateLoaderIni() {
    std::string path = std::string(shim::api->mods_dir) + "/loader.ini";
    FILE* f = fopen(path.c_str(), "r");
    if (!f) return;
    std::string lang;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        std::string t = Trim(line);
        size_t eq = t.find('=');
        if (!t.empty() && t[0] != '#' && eq != std::string::npos && Trim(t.substr(0, eq)) == "language")
            lang = LowerAscii(Trim(t.substr(eq + 1)));
    }
    fclose(f);
    if (!lang.empty() && lang != "auto") {
        shim::api->config_set("language", lang.c_str());
        LOG("i18n: language '%s' from ArkMods/loader.ini kept", lang.c_str());
    }
    rename(path.c_str(), (path + ".old").c_str());  // the loader no longer reads it
}

}  // namespace

extern "C" __attribute__((visibility("default"))) int ArkMod_Init(const ArkModAPI* api) {
    if (!shim::Init(api)) {
        api->log("arkml.i18n needs ArkModLoader 1.0 or newer");
        return 1;
    }
    if (!engine::InitWithResolver(api->find_symbol)) return 2;
    MigrateLoaderIni();
    api->config_string("language", "game");     // listed in config.ini / SETTINGS
    api->config_string("game_language", "");
    ApplyGameLanguageSetting();
    Refresh(true);
    api->provide_service("arkml.i18n", &kService);
    api->on_tick(Tick, nullptr);
    return 0;
}

extern "C" __attribute__((visibility("default"))) void ArkMod_Shutdown() {
    // Switched off or reloaded: ARK gets its own language back (a reload switches it again).
    if (!gOriginalGameLang.empty() && gOriginalGameLang != GameLanguage()) SetGameLanguage(gOriginalGameLang);
    gOriginalGameLang.clear();
}
