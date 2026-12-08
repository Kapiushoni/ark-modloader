// Loader services for scripts (namespace ark), kept small on purpose: everything about the game
// itself is reached through the game's own types (ue.cpp).
//
//   ark::Log / print, ark::ModId / ModDir / Lang / Time
//   ark::Config(key, default) / SaveConfig / ConfigRange    -> <mod>/config.ini
//   ark::Delay / Every / Cancel                              -> timers (game frames)
//   ark::Hook(path, pre, post)                               -> ProcessEvent hooks
//   ark::OnNewObject(class, fn)                              -> creation events
//   ark::FindObject / LoadObject / LoadClass / GetAllObjects / SpawnActor / GetWorld /
//   ark::GetPlayerController / GetPlayerPawn / ExecCommand / DumpSdk
//   mem::Read* / Write* / Symbol / ToObject                  -> raw memory and engine symbols
#include <algorithm>
#include <cstring>

#include "../dispatch.h"
#include "../engine.h"
#include "../events.h"
#include "../mods.h"
#include "arkml_services.h"
#include "../log.h"
#include "../sdk.h"
#include "../ui.h"
#include "internal.h"
#include "scriptarray/scriptarray.h"

namespace script {
namespace {

using UObj = ue4::UObject;

asIScriptEngine* E = nullptr;

Script* Cur() {
    Script* s = Current();
    if (!s) Throw("only available while a mod's script runs");
    return s;
}

// ------------------------------------------------------------------ log, info
void Print(const std::string& msg) {
    Script* s = Current();
    LOG("[%s] %s", s ? s->host.modId.c_str() : "script", msg.c_str());
}
std::string ModId() { Script* s = Current(); return s ? s->host.modId : ""; }
std::string ModDir() { Script* s = Current(); return s ? s->host.modDir : ""; }
// Languages live in the "arkml.i18n" mod; without it scripts get English.
const ArkI18nService* I18n() {
    auto* s = static_cast<const ArkI18nService*>(mods::Service("arkml.i18n"));
    return s && s->version >= 1 ? s : nullptr;
}
std::string Lang() {
    const ArkI18nService* s = I18n();
    return s ? s->lang() : "en";
}
// The text in the current language: the script's own lang/<language>.txt first, then other mods'
// files, then the game's localization.
std::string Tr(const std::string& text) {
    const ArkI18nService* s = I18n();
    return s ? s->tr(text.c_str(), Current()) : text;
}
double TimeNow() { return Now(); }

// ------------------------------------------------------------------ config
std::string ConfigStr(const std::string& key, const std::string& def) {
    Script* s = Cur();
    return s ? s->host.config(key, def) : def;
}
int ConfigInt(const std::string& key, int def) {
    std::string v = ConfigStr(key, std::to_string(def));
    char* end;
    long r = strtol(v.c_str(), &end, 10);
    return end != v.c_str() ? int(r) : def;
}
float ConfigFloat(const std::string& key, float def) {
    char buf[32];
    snprintf(buf, sizeof buf, "%g", def);
    std::string v = ConfigStr(key, buf);
    char* end;
    float r = strtof(v.c_str(), &end);
    return end != v.c_str() ? r : def;
}
bool ConfigBool(const std::string& key, bool def) {
    std::string v = ConfigStr(key, def ? "true" : "false");
    return v == "1" || v == "true" || v == "on" || v == "yes";
}
void SaveStr(const std::string& key, const std::string& v) { if (Script* s = Cur()) s->host.save(key, v); }
void SaveInt(const std::string& key, int v) { SaveStr(key, std::to_string(v)); }
void SaveFloat(const std::string& key, float v) {
    char buf[32];
    snprintf(buf, sizeof buf, "%g", v);
    SaveStr(key, buf);
}
void SaveBool(const std::string& key, bool v) { SaveStr(key, v ? "true" : "false"); }
void Range(const std::string& key, float mn, float mx, float step) { if (Script* s = Cur()) s->host.range(key, mn, mx, step); }

// ------------------------------------------------------------------ timers
int AddTimer(float sec, asIScriptFunction* fn, bool repeat) {
    Script* s = Cur();
    if (!s || !fn) return 0;
    Callback* cb = Keep(s, fn);
    fn->Release();  // handle argument: Keep took its own reference
    double iv = sec < 0 ? 0 : sec;
    s->timers.push_back(Timer{s->nextTimer, Now() + iv, repeat ? (iv > 0 ? iv : 1e-6) : 0, cb});
    return s->nextTimer++;
}
int Delay(float sec, asIScriptFunction* fn) { return AddTimer(sec, fn, false); }
int Every(float sec, asIScriptFunction* fn) { return AddTimer(sec, fn, true); }
void Cancel(int id) {
    if (Script* s = Cur())
        for (Timer& t : s->timers)
            if (t.id == id) t.cb = nullptr;
}

// ------------------------------------------------------------------ hooks
struct HookRec {
    Script* s;
    Callback* pre;
    Callback* post;
};
std::vector<std::unique_ptr<HookRec>> gHookRecs;

// Parameters of the hooked call, valid during the callback.
struct Params {
    UObj* func;
    uint8_t* data;
};

UObj* ParamProp(Params* p, const std::string& name, const char* want = nullptr) {
    UObj* f = engine::FindField(p->func, name.c_str());
    if (!f || !engine::IsProperty(f)) { Throw("the function has no parameter '" + name + "'"); return nullptr; }
    if (want && engine::TypeOf(f) != want) { Throw("parameter '" + name + "' is a " + engine::TypeOf(f) + ", not a " + want); return nullptr; }
    return f;
}
uint8_t* ParamAddr(Params* p, UObj* prop) { return p->data + ue4::At<int32_t>(prop, ue4::kProp_Offset); }

float PGetFloat(const std::string& n, Params* p) { UObj* f = ParamProp(p, n, "FloatProperty"); return f ? *reinterpret_cast<float*>(ParamAddr(p, f)) : 0; }
void PSetFloat(const std::string& n, float v, Params* p) { if (UObj* f = ParamProp(p, n, "FloatProperty")) *reinterpret_cast<float*>(ParamAddr(p, f)) = v; }
int PGetInt(const std::string& n, Params* p) {
    UObj* f = ParamProp(p, n);
    if (!f) return 0;
    std::string t = engine::TypeOf(f);
    if (t == "IntProperty") return *reinterpret_cast<int32_t*>(ParamAddr(p, f));
    if (t == "ByteProperty") return *ParamAddr(p, f);
    Throw("parameter '" + n + "' is a " + t);
    return 0;
}
void PSetInt(const std::string& n, int v, Params* p) {
    UObj* f = ParamProp(p, n);
    if (!f) return;
    std::string t = engine::TypeOf(f);
    if (t == "IntProperty") *reinterpret_cast<int32_t*>(ParamAddr(p, f)) = v;
    else if (t == "ByteProperty") *ParamAddr(p, f) = uint8_t(v);
    else Throw("parameter '" + n + "' is a " + t);
}
bool PGetBool(const std::string& n, Params* p) {
    UObj* f = ParamProp(p, n, "BoolProperty");
    return f && (ParamAddr(p, f)[ue4::At<uint8_t>(f, ue4::kBool_ByteOffset)] & ue4::At<uint8_t>(f, ue4::kBool_ByteMask));
}
void PSetBool(const std::string& n, bool v, Params* p) {
    UObj* f = ParamProp(p, n, "BoolProperty");
    if (!f) return;
    uint8_t* b = ParamAddr(p, f) + ue4::At<uint8_t>(f, ue4::kBool_ByteOffset);
    uint8_t m = ue4::At<uint8_t>(f, ue4::kBool_ByteMask);
    *b = v ? (*b | m) : (*b & uint8_t(~m));
}
UObj* PGetObject(const std::string& n, Params* p) {
    UObj* f = ParamProp(p, n);
    if (!f) return nullptr;
    std::string t = engine::TypeOf(f);
    if (t != "ObjectProperty" && t != "ClassProperty") { Throw("parameter '" + n + "' is a " + t); return nullptr; }
    return *reinterpret_cast<UObj**>(ParamAddr(p, f));
}
void PSetObject(const std::string& n, UObj* v, Params* p) {
    UObj* f = ParamProp(p, n);
    if (f) *reinterpret_cast<UObj**>(ParamAddr(p, f)) = v;
}
std::string PGetString(const std::string& n, Params* p) {
    UObj* f = ParamProp(p, n);
    if (!f) return "";
    std::string t = engine::TypeOf(f);
    uint8_t* a = ParamAddr(p, f);
    if (t == "StrProperty") { auto* s = reinterpret_cast<ue4::FString*>(a); return s->Data ? engine::ToUtf8(s->Data) : ""; }
    if (t == "NameProperty") return engine::NameToString(*reinterpret_cast<ue4::FName*>(a));
    if (t == "TextProperty") return engine::TextToUtf8(*reinterpret_cast<ue4::FText*>(a));
    Throw("parameter '" + n + "' is a " + t);
    return "";
}
uint64_t PAddress(const std::string& n, Params* p) {
    UObj* f = ParamProp(p, n);
    return f ? reinterpret_cast<uint64_t>(ParamAddr(p, f)) : 0;
}
UObj* PFunction(Params* p) { return p->func; }

bool RunHook(HookRec* h, Callback* cb, ArkHookCtx* ctx, bool wantResult) {
    if (!cb || h->s->dead || !dispatch::OnGameThread()) return true;
    Params params{reinterpret_cast<UObj*>(ctx->func), static_cast<uint8_t*>(ctx->params)};
    bool allow = true;
    Call(h->s, cb->fn,
         [&](asIScriptContext* c) {
             c->SetArgAddress(0, ctx->self);
             c->SetArgAddress(1, &params);
         },
         [&](asIScriptContext* c) {
             if (wantResult) allow = c->GetReturnByte() != 0;
         });
    return allow;
}
int PreTramp(ArkHookCtx* ctx) {
    auto* h = static_cast<HookRec*>(ctx->user);
    return RunHook(h, h->pre, ctx, true) ? 1 : 0;
}
void PostTramp(ArkHookCtx* ctx) {
    auto* h = static_cast<HookRec*>(ctx->user);
    RunHook(h, h->post, ctx, false);
}

// "AShooterCharacter.Fn" (script names) -> "ShooterCharacter.Fn" (engine names, what paths use).
std::string EnginePath(const std::string& path) {
    if (path.empty() || path[0] == '/') return path;
    size_t dot = path.find('.');
    if (dot == std::string::npos || dot < 2) return path;
    std::string cls = path.substr(0, dot);
    if ((cls[0] == 'A' || cls[0] == 'U') && IsUeType(cls)) return cls.substr(1) + path.substr(dot);
    return path;
}

int Hook(const std::string& scriptPath, asIScriptFunction* pre, asIScriptFunction* post) {
    std::string path = EnginePath(scriptPath);
    Script* s = Cur();
    if (!s) { if (pre) pre->Release(); if (post) post->Release(); return -1; }
    gHookRecs.push_back(std::make_unique<HookRec>(HookRec{s, Keep(s, pre), Keep(s, post)}));
    if (pre) pre->Release();
    if (post) post->Release();
    HookRec* h = gHookRecs.back().get();
    return dispatch::AddHook(path.c_str(), h->pre ? PreTramp : nullptr, h->post ? PostTramp : nullptr, h, s);
}

// ------------------------------------------------------------------ objects
struct NewObjRec {
    Script* s;
    Callback* cb;
};
std::vector<std::unique_ptr<NewObjRec>> gNewObjRecs;

void NewObjTramp(void* user, UObj* obj) {
    auto* r = static_cast<NewObjRec*>(user);
    if (r->s->dead) return;
    Call(r->s, r->cb->fn, [&](asIScriptContext* c) { c->SetArgAddress(0, obj); });
}
void OnNewObject(UObj* cls, asIScriptFunction* fn) {
    Script* s = Cur();
    if (!s || !fn || !cls) { if (fn) fn->Release(); if (!cls) Throw("OnNewObject: class is null"); return; }
    gNewObjRecs.push_back(std::make_unique<NewObjRec>(NewObjRec{s, Keep(s, fn)}));
    fn->Release();
    events::OnNewObject(cls, NewObjTramp, gNewObjRecs.back().get(), s);
}

UObj* FindObject(const std::string& path) { return engine::FindObject(path.c_str()); }
UObj* LoadObject(const std::string& path) { return engine::LoadObject(path.c_str()); }
UObj* LoadClass(const std::string& path) {
    UObj* o = engine::LoadObject(path.c_str());
    static UObj* sClass = engine::FindObject("/Script/CoreUObject.Class");
    if (o && !engine::IsA(o, sClass)) { Throw(path + " is not a class"); return nullptr; }
    return o;
}
CScriptArray* GetAllObjects(UObj* cls) {
    asITypeInfo* ti = E->GetTypeInfoByDecl("array<UObject@>");
    CScriptArray* out = CScriptArray::Create(ti);
    auto& arr = engine::Objects()->ObjObjects;
    for (int i = 0; i < arr.NumElements; ++i) {
        UObj* o = engine::LiveObject(arr.Objects[i]);
        if (!o || engine::IsCDO(o) || (cls && !engine::IsA(o, cls))) continue;
        out->InsertLast(&o);
    }
    return out;
}
UObj* SpawnActor(UObj* cls, float x, float y, float z, float yaw) {
    if (!cls) { Throw("SpawnActor: class is null"); return nullptr; }
    return engine::SpawnActor(cls, x, y, z, yaw);
}
UObj* GetWorld() { return engine::World(); }
UObj* GetPlayerController() { return engine::LocalPlayerController(); }
UObj* GetPlayerPawn() {
    UObj* pc = engine::LocalPlayerController();
    static int off = -2;
    if (off == -2 && pc) off = engine::PropertyOffset(reinterpret_cast<UObj*>(pc->ClassPrivate), "Pawn");
    UObj* pawn = pc && off > 0 ? ue4::At<UObj*>(pc, off) : nullptr;
    // On a network client the pawn is destroyed and replaced on respawn: never hand out a dead one.
    return pawn && engine::IsValid(pawn) ? pawn : nullptr;
}
bool ExecCommand(const std::string& cmd) { return engine::ExecCommand(cmd.c_str()); }
std::string DumpSdk(const std::string& filter) {
    Script* s = Cur();
    if (!s) return "";
    std::string dir = s->host.modDir.substr(0, s->host.modDir.rfind('/')) + "/sdk";
    sdk::Result r = sdk::Dump(dir, filter);
    if (!r.ok) { Throw("DumpSdk: " + r.error); return ""; }
    WritePredefined(dir);
    return r.path;
}

// ------------------------------------------------------------------ memory
template <typename T>
T Read(uint64_t a) { return a ? *reinterpret_cast<const T*>(a) : (Throw("read from address 0"), T()); }
template <typename T>
void Write(uint64_t a, T v) { if (a) *reinterpret_cast<T*>(a) = v; else Throw("write to address 0"); }
uint64_t Symbol(const std::string& name) { return reinterpret_cast<uint64_t>(engine::Sym(name.c_str())); }
// Address of a field found by name at run time (for tables of field names); 0 if there is none.
uint64_t FieldAddress(UObj* o, const std::string& name) {
    if (!o || !engine::IsValid(o)) { Throw("FieldAddress: object is not valid"); return 0; }
    UObj* f = engine::FindField(reinterpret_cast<UObj*>(o->ClassPrivate), name.c_str());
    if (!f || !engine::IsProperty(f)) return 0;
    return reinterpret_cast<uint64_t>(o) + uint64_t(ue4::At<int32_t>(f, ue4::kProp_Offset));
}

UObj* ToObject(uint64_t a) {
    auto* o = reinterpret_cast<UObj*>(a);
    return o && engine::IsValid(o) ? o : nullptr;
}

void R(int r, const char* decl) { Check(r, "register", decl); }

}  // namespace

void RunTimers(Script* s) {
    if (s->timers.empty()) return;
    double now = Now();
    // Collect first: a timer callback may add or cancel timers.
    std::vector<std::pair<int, Callback*>> due;
    for (Timer& t : s->timers) {
        if (!t.cb || t.due > now) continue;
        due.push_back({t.id, t.cb});
        if (t.interval > 0) t.due = now + t.interval;
        else t.cb = nullptr;
    }
    s->timers.erase(std::remove_if(s->timers.begin(), s->timers.end(), [](const Timer& t) { return !t.cb; }), s->timers.end());
    for (auto& [id, cb] : due) {
        if (s->dead) return;
        Call(s, cb->fn, nullptr);
    }
}

void DropScript(Script* s) {
    dispatch::RemoveOwner(s);
    events::RemoveOwner(s);
    ui::RemoveOwner(s);  // the UI mod releases the script functions it holds
    DropNativeHooks(s);
    // HookRec / NewObjRec records stay allocated (tiny); their script is dead so they do nothing.
}

void RegisterApi(asIScriptEngine* e) {
    E = e;
    R(e->RegisterGlobalFunction("void print(const string &in)", asFUNCTION(Print), asCALL_CDECL), "print");
    R(e->SetDefaultNamespace("ark"), "namespace ark");
    R(e->RegisterGlobalFunction("void Log(const string &in)", asFUNCTION(Print), asCALL_CDECL), "Log");
    R(e->RegisterGlobalFunction("string ModId()", asFUNCTION(ModId), asCALL_CDECL), "ModId");
    R(e->RegisterGlobalFunction("string ModDir()", asFUNCTION(ModDir), asCALL_CDECL), "ModDir");
    R(e->RegisterGlobalFunction("string Lang()", asFUNCTION(Lang), asCALL_CDECL), "Lang");
    R(e->RegisterGlobalFunction("string Tr(const string &in)", asFUNCTION(Tr), asCALL_CDECL), "Tr");
    R(e->RegisterGlobalFunction("double Time()", asFUNCTION(TimeNow), asCALL_CDECL), "Time");

    R(e->RegisterGlobalFunction("string Config(const string &in, const string &in)", asFUNCTION(ConfigStr), asCALL_CDECL), "Config s");
    R(e->RegisterGlobalFunction("int Config(const string &in, int)", asFUNCTION(ConfigInt), asCALL_CDECL), "Config i");
    R(e->RegisterGlobalFunction("float Config(const string &in, float)", asFUNCTION(ConfigFloat), asCALL_CDECL), "Config f");
    R(e->RegisterGlobalFunction("bool Config(const string &in, bool)", asFUNCTION(ConfigBool), asCALL_CDECL), "Config b");
    R(e->RegisterGlobalFunction("void SaveConfig(const string &in, const string &in)", asFUNCTION(SaveStr), asCALL_CDECL), "Save s");
    R(e->RegisterGlobalFunction("void SaveConfig(const string &in, int)", asFUNCTION(SaveInt), asCALL_CDECL), "Save i");
    R(e->RegisterGlobalFunction("void SaveConfig(const string &in, float)", asFUNCTION(SaveFloat), asCALL_CDECL), "Save f");
    R(e->RegisterGlobalFunction("void SaveConfig(const string &in, bool)", asFUNCTION(SaveBool), asCALL_CDECL), "Save b");
    R(e->RegisterGlobalFunction("void ConfigRange(const string &in, float, float, float = 0)", asFUNCTION(Range), asCALL_CDECL), "ConfigRange");

    R(e->RegisterFuncdef("void Callback()"), "Callback");
    R(e->RegisterGlobalFunction("int Delay(float, Callback@)", asFUNCTION(Delay), asCALL_CDECL), "Delay");
    R(e->RegisterGlobalFunction("int Every(float, Callback@)", asFUNCTION(Every), asCALL_CDECL), "Every");
    R(e->RegisterGlobalFunction("void Cancel(int)", asFUNCTION(Cancel), asCALL_CDECL), "Cancel");

    R(e->RegisterObjectType("Params", 0, asOBJ_REF | asOBJ_NOCOUNT), "Params");
    R(e->RegisterObjectMethod("Params", "float GetFloat(const string &in) const", asFUNCTION(PGetFloat), asCALL_CDECL_OBJLAST), "p");
    R(e->RegisterObjectMethod("Params", "void SetFloat(const string &in, float)", asFUNCTION(PSetFloat), asCALL_CDECL_OBJLAST), "p");
    R(e->RegisterObjectMethod("Params", "int GetInt(const string &in) const", asFUNCTION(PGetInt), asCALL_CDECL_OBJLAST), "p");
    R(e->RegisterObjectMethod("Params", "void SetInt(const string &in, int)", asFUNCTION(PSetInt), asCALL_CDECL_OBJLAST), "p");
    R(e->RegisterObjectMethod("Params", "bool GetBool(const string &in) const", asFUNCTION(PGetBool), asCALL_CDECL_OBJLAST), "p");
    R(e->RegisterObjectMethod("Params", "void SetBool(const string &in, bool)", asFUNCTION(PSetBool), asCALL_CDECL_OBJLAST), "p");
    R(e->RegisterObjectMethod("Params", "UObject@ GetObject(const string &in) const", asFUNCTION(PGetObject), asCALL_CDECL_OBJLAST), "p");
    R(e->RegisterObjectMethod("Params", "void SetObject(const string &in, UObject@)", asFUNCTION(PSetObject), asCALL_CDECL_OBJLAST), "p");
    R(e->RegisterObjectMethod("Params", "string GetString(const string &in) const", asFUNCTION(PGetString), asCALL_CDECL_OBJLAST), "p");
    R(e->RegisterObjectMethod("Params", "uint64 Address(const string &in) const", asFUNCTION(PAddress), asCALL_CDECL_OBJLAST), "p");
    R(e->RegisterObjectMethod("Params", "UObject@ get_Function() const property", asFUNCTION(PFunction), asCALL_CDECL_OBJLAST), "p");
    R(e->RegisterFuncdef("bool PreHook(UObject@, Params@)"), "PreHook");
    R(e->RegisterFuncdef("void PostHook(UObject@, Params@)"), "PostHook");
    R(e->RegisterGlobalFunction("int Hook(const string &in, PreHook@, PostHook@ = null)", asFUNCTION(Hook), asCALL_CDECL), "Hook");

    R(e->RegisterFuncdef("void ObjectFn(UObject@)"), "ObjectFn");
    R(e->RegisterGlobalFunction("void OnNewObject(UClass@, ObjectFn@)", asFUNCTION(OnNewObject), asCALL_CDECL), "OnNewObject");
    R(e->RegisterGlobalFunction("UObject@ FindObject(const string &in)", asFUNCTION(FindObject), asCALL_CDECL), "FindObject");
    R(e->RegisterGlobalFunction("UObject@ LoadObject(const string &in)", asFUNCTION(LoadObject), asCALL_CDECL), "LoadObject");
    R(e->RegisterGlobalFunction("UClass@ LoadClass(const string &in)", asFUNCTION(LoadClass), asCALL_CDECL), "LoadClass");
    R(e->RegisterGlobalFunction("array<UObject@>@ GetAllObjects(UClass@)", asFUNCTION(GetAllObjects), asCALL_CDECL), "GetAllObjects");
    R(e->RegisterGlobalFunction("UObject@ SpawnActor(UClass@, float, float, float, float = 0)", asFUNCTION(SpawnActor), asCALL_CDECL), "SpawnActor");
    R(e->RegisterGlobalFunction("UObject@ GetWorld()", asFUNCTION(GetWorld), asCALL_CDECL), "GetWorld");
    R(e->RegisterGlobalFunction("UObject@ GetPlayerController()", asFUNCTION(GetPlayerController), asCALL_CDECL), "GetPC");
    R(e->RegisterGlobalFunction("UObject@ GetPlayerPawn()", asFUNCTION(GetPlayerPawn), asCALL_CDECL), "GetPawn");
    R(e->RegisterGlobalFunction("bool ExecCommand(const string &in)", asFUNCTION(ExecCommand), asCALL_CDECL), "Exec");
    R(e->RegisterGlobalFunction("string DumpSdk(const string &in = \"\")", asFUNCTION(DumpSdk), asCALL_CDECL), "DumpSdk");
    R(e->RegisterGlobalFunction("uint64 FieldAddress(UObject@, const string &in)", asFUNCTION(FieldAddress), asCALL_CDECL), "FieldAddress");
    RegisterNativeHooks(e);
    R(e->SetDefaultNamespace("mem"), "namespace mem");
    R(e->RegisterGlobalFunction("int8 ReadI8(uint64)", asFUNCTION(Read<int8_t>), asCALL_CDECL), "r");
    R(e->RegisterGlobalFunction("uint8 ReadU8(uint64)", asFUNCTION(Read<uint8_t>), asCALL_CDECL), "r");
    R(e->RegisterGlobalFunction("int16 ReadI16(uint64)", asFUNCTION(Read<int16_t>), asCALL_CDECL), "r");
    R(e->RegisterGlobalFunction("uint16 ReadU16(uint64)", asFUNCTION(Read<uint16_t>), asCALL_CDECL), "r");
    R(e->RegisterGlobalFunction("int ReadI32(uint64)", asFUNCTION(Read<int32_t>), asCALL_CDECL), "r");
    R(e->RegisterGlobalFunction("uint ReadU32(uint64)", asFUNCTION(Read<uint32_t>), asCALL_CDECL), "r");
    R(e->RegisterGlobalFunction("int64 ReadI64(uint64)", asFUNCTION(Read<int64_t>), asCALL_CDECL), "r");
    R(e->RegisterGlobalFunction("uint64 ReadU64(uint64)", asFUNCTION(Read<uint64_t>), asCALL_CDECL), "r");
    R(e->RegisterGlobalFunction("float ReadFloat(uint64)", asFUNCTION(Read<float>), asCALL_CDECL), "r");
    R(e->RegisterGlobalFunction("double ReadDouble(uint64)", asFUNCTION(Read<double>), asCALL_CDECL), "r");
    R(e->RegisterGlobalFunction("void WriteI8(uint64, int8)", asFUNCTION(Write<int8_t>), asCALL_CDECL), "w");
    R(e->RegisterGlobalFunction("void WriteU8(uint64, uint8)", asFUNCTION(Write<uint8_t>), asCALL_CDECL), "w");
    R(e->RegisterGlobalFunction("void WriteI16(uint64, int16)", asFUNCTION(Write<int16_t>), asCALL_CDECL), "w");
    R(e->RegisterGlobalFunction("void WriteU16(uint64, uint16)", asFUNCTION(Write<uint16_t>), asCALL_CDECL), "w");
    R(e->RegisterGlobalFunction("void WriteI32(uint64, int)", asFUNCTION(Write<int32_t>), asCALL_CDECL), "w");
    R(e->RegisterGlobalFunction("void WriteU32(uint64, uint)", asFUNCTION(Write<uint32_t>), asCALL_CDECL), "w");
    R(e->RegisterGlobalFunction("void WriteI64(uint64, int64)", asFUNCTION(Write<int64_t>), asCALL_CDECL), "w");
    R(e->RegisterGlobalFunction("void WriteU64(uint64, uint64)", asFUNCTION(Write<uint64_t>), asCALL_CDECL), "w");
    R(e->RegisterGlobalFunction("void WriteFloat(uint64, float)", asFUNCTION(Write<float>), asCALL_CDECL), "w");
    R(e->RegisterGlobalFunction("void WriteDouble(uint64, double)", asFUNCTION(Write<double>), asCALL_CDECL), "w");
    R(e->RegisterGlobalFunction("uint64 Symbol(const string &in)", asFUNCTION(Symbol), asCALL_CDECL), "Symbol");
    R(e->RegisterGlobalFunction("UObject@ ToObject(uint64)", asFUNCTION(ToObject), asCALL_CDECL), "ToObject");
    R(e->SetDefaultNamespace(""), "namespace");
}

}  // namespace script
