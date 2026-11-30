#include "engine.h"

#include <dlfcn.h>

#include <cmath>
#include <cstring>

#include "dispatch.h"
#include "elfsym.h"
#include "log.h"

namespace engine {
using namespace ue4;
namespace {

void* gLib = nullptr;
elfsym::Image gImage;  // used when libUE4 is not reachable through dlopen
FUObjectArray* gObjects = nullptr;
TNameEntryArray* (*gGetNames)() = nullptr;
UObject** gWorld = nullptr;
uint32_t* gGameThreadId = nullptr;
uint64_t* gFrameCounter = nullptr;
UObject* (*gStaticFindObject)(UObject*, UObject*, const TCHAR*, bool) = nullptr;
FText (*gTextFromString)(const FString&) = nullptr;
const FString& (*gTextToString)(const FText*) = nullptr;
void (*gMemFree)(void*) = nullptr;
void (*gNameCtor)(FName*, const TCHAR*, int) = nullptr;

// Non-trivial so the AArch64 ABI returns it indirectly (x8), like the real FString.
struct FStringRet {
    FString s;
    ~FStringRet() {}
};
FStringRet (*gConsoleCommand)(UObject*, const FString&, bool) = nullptr;

TNameEntryArray* Names() { return gGetNames ? gGetNames() : nullptr; }
void* (*gRealloc)(void*, uint64_t, uint32_t) = nullptr;
UObject* (*gStaticLoadObject)(UObject*, UObject*, const TCHAR*, const TCHAR*, uint32_t, void*, bool) = nullptr;

}  // namespace

void* (*gResolver)(const char*) = nullptr;

void* Sym(const char* name) {
    if (gResolver) return gResolver(name);
    if (gLib) return dlsym(gLib, name);
    return elfsym::Lookup(gImage, name);
}

template <typename T>
static bool Resolve(T& out, const char* name) {
    out = reinterpret_cast<T>(Sym(name));
    if (!out) LOGE("missing symbol %s", name);
    return out != nullptr;
}

bool InitWithResolver(void* (*sym)(const char*)) {
    gResolver = sym;
    return Init(nullptr, nullptr);
}

bool Init(void* lib, const elfsym::Image* image) {
    gLib = lib;
    if (image) gImage = *image;
    bool ok = true;
    ok &= Resolve(gObjects, "GUObjectArray");
    ok &= Resolve(gGetNames, "_ZN5FName8GetNamesEv");
    ok &= Resolve(gWorld, "GWorld");
    ok &= Resolve(gGameThreadId, "GGameThreadId");
    ok &= Resolve(gFrameCounter, "GFrameCounter");
    ok &= Resolve(gStaticFindObject, "_Z16StaticFindObjectP6UClassP7UObjectPKwb");
    ok &= Resolve(gTextFromString, "_ZN5FText10FromStringERK7FString");
    ok &= Resolve(gTextToString, "_ZNK5FText8ToStringEv");
    ok &= Resolve(gMemFree, "_ZN7FMemory4FreeEPv");
    ok &= Resolve(gNameCtor, "_ZN5FNameC1EPKw9EFindName");
    ok &= Resolve(gConsoleCommand, "_ZN17APlayerController14ConsoleCommandERK7FStringb");
    // Optional (features that need them report an error instead).
    gRealloc = reinterpret_cast<decltype(gRealloc)>(Sym("_ZN7FMemory7ReallocEPvyj"));
    gStaticLoadObject = reinterpret_cast<decltype(gStaticLoadObject)>(Sym("_Z16StaticLoadObjectP6UClassP7UObjectPKwS4_jP11UPackageMapb"));
    return ok;
}

bool Ready() {
    TNameEntryArray* n = Names();
    return gObjects && gObjects->ObjObjects.NumElements > 1000 && n && n->NumElements > 1000;
}

FUObjectArray* Objects() { return gObjects; }
UObject* World() { return gWorld ? *gWorld : nullptr; }
bool IsMainMenu() { UObject* w = World(); return !w || Name(w) == "MainMenu"; }
uint32_t GameThreadId() { return gGameThreadId ? *gGameThreadId : 0; }
uint64_t FrameCounter() { return gFrameCounter ? *gFrameCounter : 0; }

// ---------------------------------------------------------------- strings

std::string ToUtf8(const TCHAR* s) {
    std::string out;
    for (; s && *s; ++s) {
        uint32_t c = static_cast<uint32_t>(*s);
        if (c < 0x80) out += char(c);
        else if (c < 0x800) { out += char(0xC0 | (c >> 6)); out += char(0x80 | (c & 0x3F)); }
        else if (c < 0x10000) { out += char(0xE0 | (c >> 12)); out += char(0x80 | ((c >> 6) & 0x3F)); out += char(0x80 | (c & 0x3F)); }
        else { out += char(0xF0 | (c >> 18)); out += char(0x80 | ((c >> 12) & 0x3F)); out += char(0x80 | ((c >> 6) & 0x3F)); out += char(0x80 | (c & 0x3F)); }
    }
    return out;
}

std::wstring FromUtf8(const char* s) {
    std::wstring out;
    const auto* p = reinterpret_cast<const unsigned char*>(s);
    while (p && *p) {
        uint32_t c = *p++;
        int extra = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
        if (extra) c &= (0x3F >> extra);
        for (; extra > 0 && (*p & 0xC0) == 0x80; --extra) c = (c << 6) | (*p++ & 0x3F);
        out += wchar_t(c);
    }
    return out;
}

static FString TempFString(std::wstring& w) {
    FString f;
    f.Data = w.data();
    f.Num = f.Max = static_cast<int32_t>(w.size() + 1);
    return f;
}

// ---------------------------------------------------------------- names / objects

std::string NameToString(const FName& n) {
    TNameEntryArray* names = Names();
    FNameEntry* e = names ? names->Get(n.ComparisonIndex) : nullptr;
    if (!e) return "<bad name>";
    std::string s = e->IsWide() ? ToUtf8(e->WideName) : std::string(e->AnsiName);
    if (n.Number > 0) s += "_" + std::to_string(n.Number - 1);
    return s;
}

std::string Name(UObject* o) { return o ? NameToString(o->NamePrivate) : "None"; }

FName MakeName(const char* utf8) {
    std::wstring w = FromUtf8(utf8);
    FName n{0, 0};
    gNameCtor(&n, w.c_str(), 1 /*FNAME_Add*/);
    return n;
}

bool IsValid(UObject* o) {
    if (!o || (reinterpret_cast<uintptr_t>(o) & 7)) return false;
    FFixedUObjectArray& arr = gObjects->ObjObjects;
    int32_t i = o->InternalIndex;  // reading this is safe only if o points to mapped memory...
    return i >= 0 && i < arr.NumElements && arr.Objects[i].Object == o;
}

UObject* ResolveWeak(const FWeakObjectPtr& w) {
    FFixedUObjectArray& arr = gObjects->ObjObjects;
    if (w.ObjectIndex < 0 || w.ObjectIndex >= arr.NumElements) return nullptr;
    const FUObjectItem& it = arr.Objects[w.ObjectIndex];
    return it.Object && it.SerialNumber == w.ObjectSerialNumber ? it.Object : nullptr;
}

std::string Path(UObject* o) {
    if (!o) return "None";
    std::string p = Name(o);
    for (UObject* outer = o->OuterPrivate; outer; outer = outer->OuterPrivate) p = Name(outer) + "." + p;
    return p;
}

std::string ClassAndPath(UObject* o) {
    return o ? Name(reinterpret_cast<UObject*>(o->ClassPrivate)) + " " + Path(o) : "None";
}

UObject* FindObject(const char* path) {
    std::wstring w = FromUtf8(path);
    return gStaticFindObject(nullptr, reinterpret_cast<UObject*>(-1) /*ANY_PACKAGE*/, w.c_str(), false);
}

bool IsA(UObject* o, UObject* cls) {
    if (!o || !cls) return false;
    for (UObject* c = reinterpret_cast<UObject*>(o->ClassPrivate); c; c = At<UObject*>(c, kStruct_Super))
        if (c == cls) return true;
    return false;
}

bool IsCDO(UObject* o) { return o && (o->ObjectFlags & RF_ClassDefaultObject); }

// ---------------------------------------------------------------- reflection

static UObject* StructClass() {
    static UObject* c = FindObject("/Script/CoreUObject.Struct");
    return c;
}
static UObject* PropertyClass() {
    static UObject* c = FindObject("/Script/CoreUObject.Property");
    return c;
}

UObject* FindField(UObject* strct, const char* name) {
    if (strct && !IsA(strct, StructClass()))
        strct = reinterpret_cast<UObject*>(strct->ClassPrivate);  // instance -> its class
    for (UObject* s = strct; s; s = At<UObject*>(s, kStruct_Super))
        for (UObject* f = At<UObject*>(s, kStruct_Children); f; f = At<UObject*>(f, kField_Next))
            if (Name(f) == name) return f;
    return nullptr;
}

int PropertyOffset(UObject* strct, const char* name) {
    UObject* p = FindField(strct, name);
    if (!p || !IsA(p, PropertyClass())) return -1;
    return At<int32_t>(p, kProp_Offset);
}

int ParamsSize(UObject* func) {
    int size = 0;
    for (UObject* f = At<UObject*>(func, kStruct_Children); f; f = At<UObject*>(f, kField_Next)) {
        if (!(At<uint64_t>(f, kProp_Flags) & CPF_Parm)) continue;
        int end = At<int32_t>(f, kProp_Offset) + At<int32_t>(f, kProp_ElementSize) * At<int32_t>(f, kProp_ArrayDim);
        if (end > size) size = end;
    }
    return std::max(size, At<int32_t>(func, kStruct_PropsSize));
}

// ---------------------------------------------------------------- text / commands

FText MakeText(const char* utf8) {
    std::wstring w = FromUtf8(utf8);
    FString f = TempFString(w);
    return gTextFromString(f);  // FromString copies the string
}

std::string TextToUtf8(const FText& t) {
    const FString& s = gTextToString(&t);
    return s.Data ? ToUtf8(s.Data) : std::string();
}

std::string TypeOf(UObject* prop) { return prop ? Name(reinterpret_cast<UObject*>(prop->ClassPrivate)) : ""; }
bool IsProperty(UObject* f) { return f && IsA(f, PropertyClass()); }
bool IsFunction(UObject* f) {
    static UObject* fn = FindObject("/Script/CoreUObject.Function");
    return f && IsA(f, fn);
}

UObject* LocalPlayerController() {
    static UObject* pcClass = FindObject("/Script/Engine.PlayerController");
    static int playerOff = PropertyOffset(pcClass, "Player");
    if (!pcClass || playerOff < 0) return nullptr;
    FFixedUObjectArray& arr = gObjects->ObjObjects;
    for (int i = 0; i < arr.NumElements; ++i) {
        UObject* o = engine::LiveObject(arr.Objects[i]);
        if (o && !IsCDO(o) && IsA(o, pcClass) && At<void*>(o, playerOff)) return o;
    }
    return nullptr;
}

bool ExecCommand(const char* cmd) {
    UObject* pc = LocalPlayerController();
    if (!pc) return false;
    std::wstring w = FromUtf8(cmd);
    FString f = TempFString(w);
    FStringRet r = gConsoleCommand(pc, f, true);
    if (r.s.Data) gMemFree(r.s.Data);
    return true;
}

}  // namespace engine

namespace engine {

void* Realloc(void* p, size_t size) { return gRealloc ? gRealloc(p, size, 0) : nullptr; }

UObject* LoadObject(const char* path) {
    static UObject* objectClass = FindObject("/Script/CoreUObject.Object");
    if (UObject* o = FindObject(path)) return o;  // already loaded
    if (!gStaticLoadObject || !objectClass) return nullptr;
    std::wstring w = FromUtf8(path);
    return gStaticLoadObject(objectClass, nullptr, w.c_str(), nullptr, 0, nullptr, true);
}

// GameplayStatics.BeginDeferredActorSpawnFromClass + FinishSpawningActor through reflection
// (static UFunctions, called on the class default object).
UObject* SpawnActor(UObject* cls, float x, float y, float z, float yawDeg) {
    static UObject* statics = FindObject("/Script/Engine.Default__GameplayStatics");
    static UObject* begin = statics ? FindField(statics, "BeginDeferredActorSpawnFromClass") : nullptr;
    static UObject* finish = statics ? FindField(statics, "FinishSpawningActor") : nullptr;
    static UObject* transform = FindObject("/Script/CoreUObject.Transform");
    static UObject* actorClass = FindObject("/Script/Engine.Actor");
    if (!begin || !finish || !transform || !cls || !IsA(cls, FindObject("/Script/CoreUObject.Class"))) return nullptr;
    bool isActor = false;
    for (UObject* c = cls; c && !isActor; c = At<UObject*>(c, kStruct_Super)) isActor = c == actorClass;
    if (!isActor || !World() || ParamsSize(begin) > 256 || ParamsSize(finish) > 256) return nullptr;

    alignas(16) uint8_t xf[96] = {};  // FTransform: quat rotation, translation, scale
    float half = yawDeg * 3.14159265f / 360.f;
    float quat[4] = {0, 0, std::sin(half), std::cos(half)}, pos[3] = {x, y, z}, scale[3] = {1, 1, 1};
    std::memcpy(xf + PropertyOffset(transform, "Rotation"), quat, sizeof quat);
    std::memcpy(xf + PropertyOffset(transform, "Translation"), pos, sizeof pos);
    std::memcpy(xf + PropertyOffset(transform, "Scale3D"), scale, sizeof scale);

    alignas(16) uint8_t p[256] = {};
    At<UObject*>(p, PropertyOffset(begin, "WorldContextObject")) = World();
    At<UObject*>(p, PropertyOffset(begin, "ActorClass")) = cls;
    std::memcpy(p + PropertyOffset(begin, "SpawnTransform"), xf, At<int32_t>(transform, kStruct_PropsSize));
    At<uint8_t>(p, PropertyOffset(begin, "CollisionHandlingOverride")) = 2;  // AdjustIfPossibleButAlwaysSpawn
    dispatch::CallOriginal(statics, begin, p);
    UObject* actor = At<UObject*>(p, PropertyOffset(begin, "ReturnValue"));
    if (!actor) return nullptr;

    alignas(16) uint8_t q[256] = {};
    At<UObject*>(q, PropertyOffset(finish, "Actor")) = actor;
    std::memcpy(q + PropertyOffset(finish, "SpawnTransform"), xf, At<int32_t>(transform, kStruct_PropsSize));
    dispatch::CallOriginal(statics, finish, q);
    return At<UObject*>(q, PropertyOffset(finish, "ReturnValue")) ? At<UObject*>(q, PropertyOffset(finish, "ReturnValue")) : actor;
}

}  // namespace engine
