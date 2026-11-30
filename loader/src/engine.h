// Engine access layer: symbols, names, objects, reflection, text helpers.
#pragma once
#include <string>

#include "elfsym.h"
#include "ue4.h"

namespace engine {

using ue4::FText;
using ue4::FUObjectArray;
using ue4::TCHAR;
using ue4::UObject;

bool Init(void* libue4, const elfsym::Image* image = nullptr);  // resolve symbols (libUE4 handle, or its ELF image)
bool InitWithResolver(void* (*sym)(const char*));               // in a mod: symbols through api->find_symbol
bool Ready();                     // names + objects populated
void* Sym(const char* name);

FUObjectArray* Objects();
UObject* World();
bool IsMainMenu();
uint32_t GameThreadId();
uint64_t FrameCounter();

std::string Name(UObject* o);
std::string Path(UObject* o);     // "/Script/Engine.Actor.ReceiveBeginPlay"
std::string ClassAndPath(UObject* o);

UObject* FindObject(const char* path);
bool IsA(UObject* o, UObject* cls);
bool IsValid(UObject* o);              // pointer is a live entry of GUObjectArray
UObject* ResolveWeak(const ue4::FWeakObjectPtr& w);
std::string NameToString(const ue4::FName& n);
ue4::FName MakeName(const char* utf8);  // FName(..., FNAME_Add)
std::string TypeOf(UObject* prop);     // "FloatProperty", "StructProperty", ...
bool IsProperty(UObject* field);
bool IsFunction(UObject* field);
UObject* LocalPlayerController();
bool IsCDO(UObject* o);

// Object i of GUObjectArray, or null when the slot is empty or the object must not be touched:
// still being created on the async loading thread, or unreachable / pending kill (being destroyed).
// Iterating the array with this instead of .Object avoids reading half-built or freed objects,
// which happens a lot on a listen server (actors of players streaming in and out).
inline UObject* LiveObject(const ue4::FUObjectItem& it) {
    constexpr int32_t kSkip = (1 << 26) | (1 << 27) | (1 << 28) | (1 << 29);  // Async, AsyncLoading, Unreachable, PendingKill
    return it.Object && !(it.Flags & kSkip) ? it.Object : nullptr;
}

UObject* FindField(UObject* strct, const char* name);   // walks supers
int PropertyOffset(UObject* strct, const char* name);
int ParamsSize(UObject* func);

std::string ToUtf8(const TCHAR* s);
std::wstring FromUtf8(const char* s);
FText MakeText(const char* utf8);
std::string TextToUtf8(const FText& t);
bool ExecCommand(const char* cmd);

void* Realloc(void* p, size_t size);       // FMemory (engine heap: TArray data etc.)
UObject* LoadObject(const char* path);     // find, or load from the game's packages (game thread)
UObject* SpawnActor(UObject* cls, float x, float y, float z, float yawDeg);  // game thread

}  // namespace engine
