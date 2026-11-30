// Game types for scripts, straight from UE reflection.
//
// Every UClass / UScriptStruct / UEnum of the game can be used by its C++-style name
// (AActor, UCharacterMovementComponent, FVector, EPrimalCharacterStatusValue, ADodo_Character_BP_C).
// There are ~5000 of them with ~100k members, so a type and its members are registered only when
// a script names them: the host scans the script files for identifiers and calls PrepareUe().
//
//   classes  -> reference types handled by plain pointers (UObject@), no reference counting;
//               upcasts are implicit, downcasts with cast<T>(obj) (checked with IsA)
//   fields   -> registered at their offset (direct memory access); object fields, bools in
//               bitfields, enums, fixed-size arrays and TArray go through small accessors
//   UFunctions -> methods (static ones in a namespace named after the class: UGameplayStatics::X)
//               called through ProcessEvent with a properly initialized parameter block
//   structs  -> value types with the engine's own init / copy / destroy
//   TArray   -> TArray<T>@ view of the game's array (Num, [i], Add, RemoveAt, Empty)
//   FString / FName / FText -> value types, convertible to and from string
#include <dlfcn.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <memory>
#include <unordered_map>

#include "../dispatch.h"
#include "../engine.h"
#include "../log.h"
#include "internal.h"
#include "scriptarray/scriptarray.h"

extern int asSoftConfigErrors;  // as_scriptengine.cpp (ArkModLoader change)

namespace script {
namespace {

using UObj = ue4::UObject;
using ue4::At;

asIScriptEngine* E = nullptr;

// ------------------------------------------------------------------ engine functions
UObj *gClassClass, *gScriptStructClass, *gEnumClass, *gActorClass, *gObjectClass, *gFunctionClass;

void (*pStructInit)(UObj*, void*, int);
void (*pStructDestroy)(UObj*, void*, int);
void (*pScriptStructInit)(UObj*, void*, int);
void (*pScriptStructDestroy)(UObj*, void*, int);
void (*pScriptStructCopy)(UObj*, void*, const void*, int);
void (*pTextCtor)(void*);
void (*pTextCopy)(void*, const void*);
void* (*pTextAssign)(void*, const void*);
void (*pTextDtor)(void*);
void* (*pMalloc)(uint64_t, uint32_t);
void (*pFree)(void*);

template <typename T>
bool Res(T& out, const char* sym) {
    out = reinterpret_cast<T>(engine::Sym(sym));
    if (!out) LOGE("script: missing engine symbol %s", sym);
    return out != nullptr;
}

constexpr int kStruct_MinAlignment = 0x44;  // UStruct::MinAlignment (after PropertiesSize)
constexpr int kFunc_Flags = 0x88;           // UFunction::FunctionFlags (verified in disasm)
constexpr uint32_t FUNC_Static = 0x2000;
constexpr uint32_t FUNC_Delegate = 0x100000;
constexpr uint64_t CPF_ConstParm = 0x2;
constexpr int kEnum_Names = 0x40;           // UEnum::Names TArray<TPair<FName,int64>> (verified)

UObj* Super(UObj* s) { return At<UObj*>(s, ue4::kStruct_Super); }
UObj* Children(UObj* s) { return At<UObj*>(s, ue4::kStruct_Children); }
UObj* NextField(UObj* f) { return At<UObj*>(f, ue4::kField_Next); }
int Offset(UObj* p) { return At<int32_t>(p, ue4::kProp_Offset); }
int ElemSize(UObj* p) { return At<int32_t>(p, ue4::kProp_ElementSize); }
int ArrayDim(UObj* p) { return At<int32_t>(p, ue4::kProp_ArrayDim); }
uint64_t PFlags(UObj* p) { return At<uint64_t>(p, ue4::kProp_Flags); }
UObj* Extra(UObj* p) { return At<UObj*>(p, ue4::kProp_Extra); }
UObj* Extra2(UObj* p) { return At<UObj*>(p, ue4::kProp_Extra + 8); }
int StructSize(UObj* s) {
    int size = At<int32_t>(s, ue4::kStruct_PropsSize), align = At<int32_t>(s, kStruct_MinAlignment);
    if (align < 1 || align > 16) align = 1;
    return (size + align - 1) / align * align;
}

bool IsChildOf(UObj* s, UObj* base) {
    for (int i = 0; s && i < 64; s = Super(s), ++i)
        if (s == base) return true;
    return false;
}

// ------------------------------------------------------------------ names
const std::set<std::string> kReserved = {
    "and", "abstract", "auto", "bool", "break", "case", "cast", "catch", "class", "const", "continue", "default",
    "do", "double", "else", "enum", "explicit", "external", "false", "final", "float", "for", "foreach", "from",
    "funcdef", "function", "get", "if", "import", "in", "inout", "int", "interface", "int8", "int16", "int32",
    "int64", "is", "mixin", "namespace", "not", "null", "or", "out", "override", "private", "property",
    "protected", "return", "set", "shared", "super", "switch", "this", "true", "try", "typedef", "uint",
    "uint8", "uint16", "uint32", "uint64", "void", "while", "xor", "string", "array", "dictionary"};

std::string Sanitize(const std::string& n) {
    std::string r;
    for (char c : n) r += (isalnum(static_cast<unsigned char>(c)) || c == '_') ? c : '_';
    if (r.empty() || isdigit(static_cast<unsigned char>(r[0]))) r = "_" + r;
    if (kReserved.count(r)) r += "_";
    return r;
}

// ------------------------------------------------------------------ type descriptions
enum class K : uint8_t { None, I8, U8, I16, U16, I32, U32, I64, U64, F32, F64, Bool, Enum, Name, Str, Text, Obj, Weak, Struct, Array };

struct TypeDesc {
    K k = K::None;
    int size = 0;               // bytes in game memory
    UObj* strct = nullptr;      // K::Struct
    UObj* cls = nullptr;        // K::Obj / K::Weak: class of the object
    uint8_t boolOff = 0, boolMask = 0xFF;
    std::shared_ptr<TypeDesc> inner;  // K::Array element
    std::string as;             // AngelScript type ("float", "AActor@", "FVector", "EFoo")
    bool IsValue() const { return k == K::Name || k == K::Str || k == K::Text || k == K::Struct; }
    bool IsNumber() const { return k >= K::I8 && k <= K::F64; }
};

struct UeType {
    UObj* u;
    std::string name;
    enum Kind { Class, Struct, Enum } kind;
    int typeId = 0;
    std::set<std::string> members;     // AS names taken on this type
    size_t syncedTokens = 0;
};

std::unordered_map<std::string, UObj*> gNames;     // AS name -> reflection object (all known)
std::unordered_map<UObj*, std::string> gNameOf;
std::unordered_map<UObj*, std::unique_ptr<UeType>> gTypes;  // registered
std::unordered_map<int, UeType*> gByTypeId;
std::vector<UeType*> gQueue;                       // registered, members to sync
std::set<std::string> gTokens;
std::set<std::pair<UObj*, UObj*>> gCasts;          // (from, to) registered
int gScannedObjects = -1;

void ScanTypes() {
    auto& arr = engine::Objects()->ObjObjects;
    if (arr.NumElements == gScannedObjects) return;
    gScannedObjects = arr.NumElements;
    // Types unloaded since the last scan (blueprints of a previous map): forget them, unless
    // they are registered in the script engine (those must keep their name).
    for (auto it = gNameOf.begin(); it != gNameOf.end();) {
        if (engine::IsValid(it->first) || gTypes.count(it->first)) { ++it; continue; }
        gNames.erase(it->second);
        it = gNameOf.erase(it);
    }
    for (int i = 0; i < arr.NumElements; ++i) {
        UObj* o = engine::LiveObject(arr.Objects[i]);
        if (!o || gNameOf.count(o) || engine::IsCDO(o)) continue;
        UObj* c = reinterpret_cast<UObj*>(o->ClassPrivate);
        if (!c) continue;
        std::string n = Sanitize(engine::Name(o)), as;
        if (IsChildOf(c, gClassClass)) as = (IsChildOf(o, gActorClass) ? "A" : "U") + n;
        else if (IsChildOf(c, gScriptStructClass)) as = "F" + n;
        else if (IsChildOf(c, gEnumClass)) as = n;
        else continue;
        if (gNames.count(as)) continue;  // same short name in another package: the first one wins
        gNames[as] = o;
        gNameOf[o] = as;
    }
}

// ------------------------------------------------------------------ value operations
// FString is TArray<TCHAR> with the terminator counted in Num; memory from the engine's heap.
void StrSet(ue4::FString* s, const std::wstring& w) {
    if (w.empty()) {
        if (s->Data) pFree(s->Data);
        *s = ue4::FString();
        return;
    }
    int n = int(w.size()) + 1;
    if (s->Max < n) {
        s->Data = static_cast<ue4::TCHAR*>(engine::Realloc(s->Data, size_t(n) * sizeof(ue4::TCHAR)));
        s->Max = n;
    }
    std::memcpy(s->Data, w.c_str(), size_t(n) * sizeof(ue4::TCHAR));
    s->Num = n;
}
std::string StrGet(const ue4::FString* s) { return s->Data && s->Num > 0 ? engine::ToUtf8(s->Data) : ""; }

void ValueInit(const TypeDesc& t, void* p) {
    switch (t.k) {
    case K::Name: case K::Str: std::memset(p, 0, t.size); break;
    case K::Text: pTextCtor(p); break;
    case K::Struct: std::memset(p, 0, t.size); pScriptStructInit(t.strct, p, 1); break;
    default: std::memset(p, 0, t.size);
    }
}
void ValueAssign(const TypeDesc& t, void* d, const void* s) {
    if (d == s) return;
    switch (t.k) {
    case K::Str: {
        auto* src = static_cast<const ue4::FString*>(s);
        StrSet(static_cast<ue4::FString*>(d), src->Data && src->Num > 0 ? std::wstring(src->Data) : std::wstring());
        break;
    }
    case K::Text: pTextAssign(d, s); break;
    case K::Struct: pScriptStructCopy(t.strct, d, s, 1); break;
    default: std::memcpy(d, s, t.size);
    }
}
void ValueDestroy(const TypeDesc& t, void* p) {
    switch (t.k) {
    case K::Str: if (auto* s = static_cast<ue4::FString*>(p); s->Data) pFree(s->Data); break;
    case K::Text: pTextDtor(p); break;
    case K::Struct: pScriptStructDestroy(t.strct, p, 1); break;
    default: break;
    }
}

// Reads game memory `ue` into a script value at `as` (already constructed for value types).
void Load(const TypeDesc& t, const void* ue, void* as) {
    switch (t.k) {
    case K::Bool: *static_cast<bool*>(as) = (static_cast<const uint8_t*>(ue)[t.boolOff] & t.boolMask) != 0; break;
    case K::Enum: {
        int64_t v = 0;
        std::memcpy(&v, ue, std::min(t.size, 8));
        *static_cast<int32_t*>(as) = int32_t(v);
        break;
    }
    case K::Obj: *static_cast<void**>(as) = *static_cast<void* const*>(ue); break;
    case K::Weak: *static_cast<void**>(as) = engine::ResolveWeak(*static_cast<const ue4::FWeakObjectPtr*>(ue)); break;
    case K::Name: case K::Str: case K::Text: case K::Struct: ValueAssign(t, as, ue); break;
    default: std::memcpy(as, ue, t.size);
    }
}
// Writes a script value into game memory (constructed).
void Store(const TypeDesc& t, const void* as, void* ue) {
    switch (t.k) {
    case K::Bool: {
        auto* b = static_cast<uint8_t*>(ue) + t.boolOff;
        if (*static_cast<const bool*>(as)) *b |= t.boolMask;
        else *b &= uint8_t(~t.boolMask);
        break;
    }
    case K::Enum: {
        int64_t v = *static_cast<const int32_t*>(as);
        std::memcpy(ue, &v, std::min(t.size, 8));
        break;
    }
    case K::Obj: *static_cast<void**>(ue) = *static_cast<void* const*>(as); break;
    case K::Weak: {
        auto* o = *static_cast<UObj* const*>(as);
        auto& arr = engine::Objects()->ObjObjects;
        ue4::FWeakObjectPtr w{-1, 0};
        if (o && engine::IsValid(o)) w = {o->InternalIndex, arr.Objects[o->InternalIndex].SerialNumber};
        *static_cast<ue4::FWeakObjectPtr*>(ue) = w;
        break;
    }
    case K::Name: case K::Str: case K::Text: case K::Struct: ValueAssign(t, ue, as); break;
    default: std::memcpy(ue, as, t.size);
    }
}

// TArray contents <-> script array<T>
using ByteArray = ue4::TArray<uint8_t>;
void ArrayToScript(const TypeDesc& inner, const ByteArray* a, CScriptArray* out) {
    out->Resize(a->Num);
    for (int i = 0; i < a->Num; ++i) Load(inner, a->Data + size_t(i) * inner.size, out->At(i));
}
void ScriptToArray(const TypeDesc& inner, const CScriptArray* in, ByteArray* a) {
    // `a` is an initialized (empty) TArray in a parameter block.
    int n = int(in->GetSize());
    if (n == 0) return;
    a->Data = static_cast<uint8_t*>(engine::Realloc(nullptr, size_t(n) * inner.size));
    a->Num = a->Max = n;
    for (int i = 0; i < n; ++i) {
        uint8_t* e = a->Data + size_t(i) * inner.size;
        ValueInit(inner, e);
        Store(inner, in->At(i), e);
    }
}

std::shared_ptr<TypeDesc> Describe(UObj* prop);
UeType* EnsureType(UObj* u);

// ------------------------------------------------------------------ registration helpers
bool Reg(int r, const char* what, const std::string& type, const std::string& decl) {
    if (r >= 0 || r == asALREADY_REGISTERED) return r >= 0;
    LOGE("script: cannot register %s %s :: %s (%d)", what, type.c_str(), decl.c_str(), r);
    return false;
}

struct SoftErrors {
    SoftErrors() { ++asSoftConfigErrors; }
    ~SoftErrors() { --asSoftConfigErrors; }
};

std::vector<std::unique_ptr<TypeDesc>> gKeepDesc;  // descriptors referenced by aux pointers

struct PropBind {
    std::shared_ptr<TypeDesc> t;
    int offset;
    int dim;
};
struct ParamBind {
    std::shared_ptr<TypeDesc> t;
    int offset;
    bool out;
};
struct FuncBind {
    UObj* func;
    UObj* cls;
    bool isStatic;
    UObj* cdo = nullptr;
    std::vector<ParamBind> params;    // in script order
    std::shared_ptr<ParamBind> ret;
    int size;
};
std::vector<std::unique_ptr<PropBind>> gPropBinds;
std::vector<std::unique_ptr<FuncBind>> gFuncBinds;

UObj* Self(asIScriptGeneric* g) {
    auto* o = static_cast<UObj*>(g->GetObject());
    if (!o || !engine::IsValid(o)) {
        Throw("object is no longer valid (destroyed or garbage collected)");
        return nullptr;
    }
    return o;
}

// ------------------------------------------------------------------ property accessors
void PropGet(asIScriptGeneric* g) {
    auto* b = static_cast<PropBind*>(g->GetAuxiliary());
    UObj* self = static_cast<UObj*>(g->GetObject());
    if ((E->GetTypeInfoById(g->GetObjectTypeId())->GetFlags() & asOBJ_REF) && !(self = Self(g))) return;
    int idx = 0;
    if (b->dim > 1) {
        idx = int(g->GetArgDWord(0));
        if (idx < 0 || idx >= b->dim) { Throw("index " + std::to_string(idx) + " out of range (size " + std::to_string(b->dim) + ")"); return; }
    }
    const uint8_t* addr = reinterpret_cast<uint8_t*>(self) + b->offset + idx * b->t->size;
    const TypeDesc& t = *b->t;
    void* ret = g->GetAddressOfReturnLocation();
    if (t.k == K::Array) { g->SetReturnAddress(const_cast<uint8_t*>(addr)); return; }
    if (t.IsValue()) {
        ValueInit(t, ret);
        Load(t, addr, ret);
        return;
    }
    if (t.k == K::Obj || t.k == K::Weak) {
        void* o = nullptr;
        Load(t, addr, &o);
        g->SetReturnAddress(o);
        return;
    }
    Load(t, addr, ret);
}

void PropSet(asIScriptGeneric* g) {
    auto* b = static_cast<PropBind*>(g->GetAuxiliary());
    UObj* self = static_cast<UObj*>(g->GetObject());
    if (E->GetTypeInfoById(g->GetObjectTypeId())->GetFlags() & asOBJ_REF && !(self = Self(g))) return;
    int idx = 0, arg = 0;
    if (b->dim > 1) {
        idx = int(g->GetArgDWord(0));
        arg = 1;
        if (idx < 0 || idx >= b->dim) { Throw("index " + std::to_string(idx) + " out of range (size " + std::to_string(b->dim) + ")"); return; }
    }
    uint8_t* addr = reinterpret_cast<uint8_t*>(self) + b->offset + idx * b->t->size;
    const TypeDesc& t = *b->t;
    if (t.IsValue()) Store(t, g->GetArgAddress(arg), addr);
    else Store(t, g->GetAddressOfArg(arg), addr);
}

// ------------------------------------------------------------------ UFunction calls
void CallFunc(asIScriptGeneric* g) {
    auto* f = static_cast<FuncBind*>(g->GetAuxiliary());
    UObj* self = f->isStatic ? f->cdo : Self(g);
    if (!self) return;
    uint8_t* buf = static_cast<uint8_t*>(alloca(size_t(f->size) + 16));
    std::memset(buf, 0, size_t(f->size) + 16);
    pStructInit(f->func, buf, 1);
    for (size_t i = 0; i < f->params.size(); ++i) {
        const ParamBind& p = f->params[i];
        if (p.out) continue;
        if (p.t->k == K::Array) ScriptToArray(*p.t->inner, static_cast<CScriptArray*>(g->GetArgAddress(asUINT(i))), reinterpret_cast<ByteArray*>(buf + p.offset));
        else if (p.t->IsValue()) Store(*p.t, g->GetArgAddress(asUINT(i)), buf + p.offset);
        else Store(*p.t, g->GetAddressOfArg(asUINT(i)), buf + p.offset);
    }
    dispatch::CallOriginal(self, f->func, buf);
    for (size_t i = 0; i < f->params.size(); ++i) {
        const ParamBind& p = f->params[i];
        if (!p.out) continue;
        void* dst = g->GetArgAddress(asUINT(i));
        if (p.t->k == K::Array) ArrayToScript(*p.t->inner, reinterpret_cast<ByteArray*>(buf + p.offset), static_cast<CScriptArray*>(dst));
        else Load(*p.t, buf + p.offset, dst);
    }
    if (f->ret) {
        const TypeDesc& t = *f->ret->t;
        uint8_t* src = buf + f->ret->offset;
        if (t.k == K::Array) {
            asITypeInfo* ti = E->GetTypeInfoByDecl(("array<" + t.inner->as + ">").c_str());
            CScriptArray* a = CScriptArray::Create(ti);
            ArrayToScript(*t.inner, reinterpret_cast<ByteArray*>(src), a);
            g->SetReturnAddress(a);  // the new array's reference goes to the caller
        } else if (t.k == K::Obj || t.k == K::Weak) {
            void* o = nullptr;
            Load(t, src, &o);
            g->SetReturnAddress(o);
        } else if (t.IsValue()) {
            void* ret = g->GetAddressOfReturnLocation();
            ValueInit(t, ret);
            Load(t, src, ret);
        } else {
            Load(t, src, g->GetAddressOfReturnLocation());
        }
    }
    pStructDestroy(f->func, buf, 1);
}

// ------------------------------------------------------------------ core object methods
void ObjGetName(asIScriptGeneric* g) { if (UObj* o = Self(g)) new (g->GetAddressOfReturnLocation()) std::string(engine::Name(o)); }
void ObjGetPath(asIScriptGeneric* g) { if (UObj* o = Self(g)) new (g->GetAddressOfReturnLocation()) std::string(engine::Path(o)); }
void ObjGetClass(asIScriptGeneric* g) { if (UObj* o = Self(g)) g->SetReturnAddress(o->ClassPrivate); }
void ObjGetOuter(asIScriptGeneric* g) { if (UObj* o = Self(g)) g->SetReturnAddress(o->OuterPrivate); }
void ObjIsA(asIScriptGeneric* g) {
    UObj* o = Self(g);
    auto* c = static_cast<UObj*>(g->GetArgAddress(0));
    g->SetReturnByte(o && c && engine::IsA(o, c));
}
void ObjIsValid(asIScriptGeneric* g) {
    auto* o = static_cast<UObj*>(g->GetObject());
    g->SetReturnByte(o && engine::IsValid(o));
}
void ObjAddress(asIScriptGeneric* g) { g->SetReturnQWord(reinterpret_cast<uint64_t>(g->GetObject())); }
void ObjStaticClass(asIScriptGeneric* g) { g->SetReturnAddress(g->GetAuxiliary()); }
void ObjImplCast(asIScriptGeneric* g) { g->SetReturnAddress(g->GetObject()); }
void ObjCast(asIScriptGeneric* g) {
    auto* o = static_cast<UObj*>(g->GetObject());
    auto* to = static_cast<UObj*>(g->GetAuxiliary());
    g->SetReturnAddress(o && engine::IsValid(o) && engine::IsA(o, to) ? o : nullptr);
}

// ------------------------------------------------------------------ struct value types
void StructCtor(asIScriptGeneric* g) {
    auto* s = static_cast<UObj*>(g->GetAuxiliary());
    std::memset(g->GetObject(), 0, size_t(StructSize(s)));
    pScriptStructInit(s, g->GetObject(), 1);
}
void StructCopyCtor(asIScriptGeneric* g) {
    auto* s = static_cast<UObj*>(g->GetAuxiliary());
    std::memset(g->GetObject(), 0, size_t(StructSize(s)));
    pScriptStructInit(s, g->GetObject(), 1);
    pScriptStructCopy(s, g->GetObject(), g->GetArgAddress(0), 1);
}
void StructDtor(asIScriptGeneric* g) { pScriptStructDestroy(static_cast<UObj*>(g->GetAuxiliary()), g->GetObject(), 1); }
void StructAssign(asIScriptGeneric* g) {
    pScriptStructCopy(static_cast<UObj*>(g->GetAuxiliary()), g->GetObject(), g->GetArgAddress(0), 1);
    g->SetReturnAddress(g->GetObject());
}

// Convenience for the common math structs (FVector(1, 2, 3), a + b, v * 2, v.Size()).
template <int N>
void FloatsCtor(asIScriptGeneric* g) {
    auto* p = static_cast<float*>(g->GetObject());
    for (int i = 0; i < N; ++i) p[i] = g->GetArgFloat(asUINT(i));
}
template <int N, int Op>
void FloatsOp(asIScriptGeneric* g) {  // Op: 0 add, 1 sub, 2 mul scalar, 3 neg, 4 div scalar
    auto* a = static_cast<const float*>(g->GetObject());
    float r[N];
    for (int i = 0; i < N; ++i) {
        switch (Op) {
        case 0: r[i] = a[i] + static_cast<const float*>(g->GetArgAddress(0))[i]; break;
        case 1: r[i] = a[i] - static_cast<const float*>(g->GetArgAddress(0))[i]; break;
        case 2: r[i] = a[i] * g->GetArgFloat(0); break;
        case 3: r[i] = -a[i]; break;
        case 4: r[i] = a[i] / g->GetArgFloat(0); break;
        }
    }
    std::memcpy(g->GetAddressOfReturnLocation(), r, sizeof r);
}
template <int N>
void FloatsSize(asIScriptGeneric* g) {
    auto* a = static_cast<const float*>(g->GetObject());
    float s = 0;
    for (int i = 0; i < N; ++i) s += a[i] * a[i];
    g->SetReturnFloat(std::sqrt(s));
}
template <int N>
void FloatsToString(asIScriptGeneric* g) {
    auto* a = static_cast<const float*>(g->GetObject());
    char buf[128];
    int n = 0;
    for (int i = 0; i < N; ++i) n += snprintf(buf + n, sizeof buf - n, i ? ", %g" : "(%g", a[i]);
    snprintf(buf + n, sizeof buf - n, ")");
    new (g->GetAddressOfReturnLocation()) std::string(buf);
}

// FColor is stored B, G, R, A (one byte each).
void ColorCtorRGBA(asIScriptGeneric* g) {
    auto* p = static_cast<uint8_t*>(g->GetObject());
    p[2] = g->GetArgByte(0);
    p[1] = g->GetArgByte(1);
    p[0] = g->GetArgByte(2);
    p[3] = g->GetArgByte(3);
}
void ColorCtorPacked(asIScriptGeneric* g) {  // 0xAARRGGBB, as FColor(uint32) in the engine
    const uint32_t v = g->GetArgDWord(0);
    std::memcpy(g->GetObject(), &v, 4);       // little endian: B, G, R, A
}

void AddMathHelpers(UeType* ty) {
    if (ty->name == "FColor") {
        Reg(E->RegisterObjectBehaviour("FColor", asBEHAVE_CONSTRUCT, "void f(uint8 r, uint8 g, uint8 b, uint8 a = 255)",
                                       asFUNCTION(ColorCtorRGBA), asCALL_GENERIC), "ctor", "FColor", "rgba");
        Reg(E->RegisterObjectBehaviour("FColor", asBEHAVE_CONSTRUCT, "void f(uint argb)",
                                       asFUNCTION(ColorCtorPacked), asCALL_GENERIC), "ctor", "FColor", "argb");
        return;
    }
    struct M { const char* type; int n; const char* ctor; };
    static const M kMath[] = {{"FVector", 3, "float, float, float"}, {"FRotator", 3, "float, float, float"},
                              {"FVector2D", 2, "float, float"}, {"FLinearColor", 4, "float, float, float, float"},
                              {"FVector4", 4, "float, float, float, float"}};
    for (const M& m : kMath) {
        if (ty->name != m.type) continue;
        const std::string T = m.type;
        auto method = [&](const std::string& decl, asGENFUNC_t fn) {
            Reg(E->RegisterObjectMethod(T.c_str(), decl.c_str(), asFUNCTION(fn), asCALL_GENERIC), "method", T, decl);
        };
        std::string ctor = std::string("void f(") + m.ctor + ")";
        asGENFUNC_t c = m.n == 2 ? FloatsCtor<2> : m.n == 3 ? FloatsCtor<3> : FloatsCtor<4>;
        Reg(E->RegisterObjectBehaviour(T.c_str(), asBEHAVE_CONSTRUCT, ctor.c_str(), asFUNCTION(c), asCALL_GENERIC), "ctor", T, ctor);
        if (m.n == 3) {
            method(T + " opAdd(const " + T + " &in) const", FloatsOp<3, 0>);
            method(T + " opSub(const " + T + " &in) const", FloatsOp<3, 1>);
            method(T + " opMul(float) const", FloatsOp<3, 2>);
            method(T + " opNeg() const", FloatsOp<3, 3>);
            method(T + " opDiv(float) const", FloatsOp<3, 4>);
            method("float Size() const", FloatsSize<3>);
            method("string ToString() const", FloatsToString<3>);
        } else if (m.n == 2) {
            method(T + " opAdd(const " + T + " &in) const", FloatsOp<2, 0>);
            method(T + " opSub(const " + T + " &in) const", FloatsOp<2, 1>);
            method(T + " opMul(float) const", FloatsOp<2, 2>);
            method("float Size() const", FloatsSize<2>);
            method("string ToString() const", FloatsToString<2>);
        } else {
            method("string ToString() const", FloatsToString<4>);
        }
        ty->members.insert("Size");
        ty->members.insert("ToString");
    }
}

// ------------------------------------------------------------------ descriptors
std::shared_ptr<TypeDesc> Describe(UObj* prop) {
    auto t = std::make_shared<TypeDesc>();
    const std::string k = engine::TypeOf(prop);
    t->size = ElemSize(prop);
    struct Num { const char* ue; K k; const char* as; };
    static const Num kNums[] = {{"Int8Property", K::I8, "int8"}, {"Int16Property", K::I16, "int16"},
                                {"IntProperty", K::I32, "int"}, {"Int64Property", K::I64, "int64"},
                                {"UInt16Property", K::U16, "uint16"}, {"UInt32Property", K::U32, "uint"},
                                {"UInt64Property", K::U64, "uint64"}, {"FloatProperty", K::F32, "float"},
                                {"DoubleProperty", K::F64, "double"}};
    for (const Num& n : kNums)
        if (k == n.ue) { t->k = n.k; t->as = n.as; return t; }
    if (k == "ByteProperty" || k == "EnumProperty") {
        UObj* en = k == "ByteProperty" ? Extra(prop) : Extra2(prop);
        UeType* et = en ? EnsureType(en) : nullptr;
        if (et) { t->k = K::Enum; t->as = et->name; }
        else if (k == "ByteProperty") { t->k = K::U8; t->as = "uint8"; }
        else return nullptr;
        return t;
    }
    if (k == "BoolProperty") {
        t->k = K::Bool;
        t->as = "bool";
        t->boolOff = At<uint8_t>(prop, ue4::kBool_ByteOffset);
        t->boolMask = At<uint8_t>(prop, ue4::kBool_ByteMask);
        return t;
    }
    if (k == "NameProperty") { t->k = K::Name; t->as = "FName"; return t; }
    if (k == "StrProperty") { t->k = K::Str; t->as = "FString"; return t; }
    if (k == "TextProperty") { t->k = K::Text; t->as = "FText"; return t; }
    if (k == "ObjectProperty" || k == "ClassProperty" || k == "WeakObjectProperty") {
        UObj* c = k == "ClassProperty" ? gClassClass : Extra(prop);
        UeType* ct = c ? EnsureType(c) : nullptr;
        if (!ct) return nullptr;
        t->k = k == "WeakObjectProperty" ? K::Weak : K::Obj;
        t->cls = c;
        t->as = ct->name + "@";
        return t;
    }
    if (k == "StructProperty") {
        UeType* st = Extra(prop) ? EnsureType(Extra(prop)) : nullptr;
        if (!st) return nullptr;
        t->k = K::Struct;
        t->strct = Extra(prop);
        t->as = st->name;
        return t;
    }
    if (k == "ArrayProperty") {
        auto in = Extra(prop) ? Describe(Extra(prop)) : nullptr;
        if (!in || in->k == K::Array) return nullptr;
        if (in->k == K::Bool && in->boolMask != 0xFF) return nullptr;
        if (in->k == K::Enum) {  // elements keep their byte size: expose the raw number
            static const char* kInts[] = {"", "uint8", "uint16", "", "uint"};
            if (in->size < 1 || in->size > 4 || !*kInts[in->size]) return nullptr;
            in->k = in->size == 1 ? K::U8 : in->size == 2 ? K::U16 : K::U32;
            in->as = kInts[in->size];
        }
        t->k = K::Array;
        t->inner = in;
        t->as = "TArray<" + in->as + ">";
        return t;
    }
    return nullptr;  // maps, sets, delegates, interfaces, soft references: not exposed
}

// ------------------------------------------------------------------ members
void RegisterProperty(UeType* ty, UObj* prop, const std::string& name) {
    auto t = Describe(prop);
    if (!t) return;
    int off = Offset(prop), dim = ArrayDim(prop);
    const char* T = ty->name.c_str();
    bool isRef = ty->kind == UeType::Class;
    bool direct = dim == 1 && off <= 32767 && (t->IsNumber() || (t->k == K::Bool && t->boolMask == 0xFF) || t->IsValue());
    if (direct) {
        std::string decl = t->as + " " + name;
        if (Reg(E->RegisterObjectProperty(T, decl.c_str(), off), "property", T, decl)) ty->members.insert(name);
        return;
    }
    gPropBinds.push_back(std::make_unique<PropBind>(PropBind{t, off, dim}));
    PropBind* b = gPropBinds.back().get();
    std::string getT = t->k == K::Array ? t->as + "@" : t->as;
    std::string setT = t->IsValue() ? "const " + t->as + " &in" : t->as;
    std::string idx = dim > 1 ? "uint" : "";
    std::string getDecl = getT + " get_" + name + "(" + idx + ") const property";
    bool ok = Reg(E->RegisterObjectMethod(T, getDecl.c_str(), asFUNCTION(PropGet), asCALL_GENERIC, b), "getter", T, getDecl);
    if (t->k != K::Array) {
        std::string setDecl = "void set_" + name + "(" + (dim > 1 ? "uint, " : "") + setT + ") property";
        Reg(E->RegisterObjectMethod(T, setDecl.c_str(), asFUNCTION(PropSet), asCALL_GENERIC, b), "setter", T, setDecl);
    }
    (void)isRef;
    if (ok) ty->members.insert(name);
}

void RegisterFunction(UeType* ty, UObj* fn, const std::string& name) {
    uint32_t flags = At<uint32_t>(fn, kFunc_Flags);
    if (flags & FUNC_Delegate) return;
    auto fb = std::make_unique<FuncBind>();
    fb->func = fn;
    fb->cls = ty->u;
    fb->isStatic = (flags & FUNC_Static) != 0;
    fb->size = At<int32_t>(fn, ue4::kStruct_PropsSize);
    std::string args;
    for (UObj* p = Children(fn); p; p = NextField(p)) {
        if (!engine::IsProperty(p)) continue;
        uint64_t pf = PFlags(p);
        if (!(pf & ue4::CPF_Parm)) continue;
        auto t = Describe(p);
        if (!t) return;  // a parameter type scripts cannot express
        if (pf & ue4::CPF_ReturnParm) {
            fb->ret = std::make_shared<ParamBind>(ParamBind{t, Offset(p), false});
            continue;
        }
        bool out = (pf & ue4::CPF_OutParm) && !(pf & CPF_ConstParm);
        std::string decl;
        if (t->k == K::Array) decl = out ? "array<" + t->inner->as + "> &out" : "const array<" + t->inner->as + "> &in";
        else if (out) decl = t->as + " &out";
        else if (t->IsValue()) decl = "const " + t->as + " &in";
        else decl = t->as;
        args += (args.empty() ? "" : ", ") + decl + " " + Sanitize(engine::Name(p));
        fb->params.push_back(ParamBind{t, Offset(p), out});
    }
    std::string ret = "void";
    if (fb->ret) ret = fb->ret->t->k == K::Array ? "array<" + fb->ret->t->inner->as + ">@" : fb->ret->t->as;
    std::string decl = ret + " " + name + "(" + args + ")";
    FuncBind* b = fb.get();
    gFuncBinds.push_back(std::move(fb));
    bool ok;
    if (b->isStatic) {
        // Static functions run on the class default object, in a namespace named after the class.
        std::string cdoPath = engine::Path(ty->u);
        size_t dot = cdoPath.rfind('.');
        if (dot != std::string::npos) cdoPath = cdoPath.substr(0, dot + 1) + "Default__" + engine::Name(ty->u);
        b->cdo = engine::FindObject(cdoPath.c_str());
        if (!b->cdo) return;
        E->SetDefaultNamespace(ty->name.c_str());
        ok = Reg(E->RegisterGlobalFunction(decl.c_str(), asFUNCTION(CallFunc), asCALL_GENERIC, b), "static function", ty->name, decl);
        E->SetDefaultNamespace("");
    } else {
        ok = Reg(E->RegisterObjectMethod(ty->name.c_str(), decl.c_str(), asFUNCTION(CallFunc), asCALL_GENERIC, b), "method", ty->name, decl);
    }
    if (ok) ty->members.insert(name);
}

void SyncMembers(UeType* ty) {
    if (ty->kind == UeType::Enum || ty->syncedTokens == gTokens.size()) return;
    ty->syncedTokens = gTokens.size();
    for (UObj* s = ty->u; s; s = Super(s)) {
        for (UObj* f = Children(s); f; f = NextField(f)) {
            std::string name = Sanitize(engine::Name(f));
            if (!gTokens.count(name) || ty->members.count(name)) continue;
            if (engine::IsProperty(f)) RegisterProperty(ty, f, name);
            else if (ty->kind == UeType::Class && engine::IsFunction(f)) RegisterFunction(ty, f, name);
            ty->members.insert(name);  // taken (also when it failed: don't retry, don't let a base shadow it)
        }
    }
}

void AddCast(UeType* from, UeType* to) {
    if (!gCasts.insert({from->u, to->u}).second) return;
    // Upcast from -> to is implicit; the reverse (to -> from) is an explicit, checked cast<>.
    std::string up = to->name + "@ opImplCast()", upc = "const " + to->name + "@ opImplCast() const";
    Reg(E->RegisterObjectMethod(from->name.c_str(), up.c_str(), asFUNCTION(ObjImplCast), asCALL_GENERIC), "cast", from->name, up);
    Reg(E->RegisterObjectMethod(from->name.c_str(), upc.c_str(), asFUNCTION(ObjImplCast), asCALL_GENERIC), "cast", from->name, upc);
    std::string down = from->name + "@ opCast()", downc = "const " + from->name + "@ opCast() const";
    Reg(E->RegisterObjectMethod(to->name.c_str(), down.c_str(), asFUNCTION(ObjCast), asCALL_GENERIC, from->u), "cast", to->name, down);
    Reg(E->RegisterObjectMethod(to->name.c_str(), downc.c_str(), asFUNCTION(ObjCast), asCALL_GENERIC, from->u), "cast", to->name, downc);
}

// Methods every object has, StaticClass() and the casts to / from related registered classes.
void FinishClass(UeType* t) {
    const char* T = t->name.c_str();
    struct Core { const char* decl; asGENFUNC_t fn; const char* name; };
    static const Core kCore[] = {
        {"string GetName() const", ObjGetName, "GetName"}, {"string GetPathName() const", ObjGetPath, "GetPathName"},
        {"UClass@ GetClass() const", ObjGetClass, "GetClass"}, {"UObject@ GetOuter() const", ObjGetOuter, "GetOuter"},
        {"bool IsA(UClass@) const", ObjIsA, "IsA"}, {"bool IsValid() const", ObjIsValid, "IsValid"},
        {"uint64 GetAddress() const", ObjAddress, "GetAddress"}};
    for (const Core& c : kCore) {
        t->members.insert(c.name);  // reserved: a game member of the same name is not registered
        Reg(E->RegisterObjectMethod(T, c.decl, asFUNCTION(c.fn), asCALL_GENERIC), "method", T, c.decl);
    }
    E->SetDefaultNamespace(T);
    Reg(E->RegisterGlobalFunction("UClass@ StaticClass()", asFUNCTION(ObjStaticClass), asCALL_GENERIC, t->u), "StaticClass", T, "");
    E->SetDefaultNamespace("");
    for (auto& [ou, other] : gTypes) {
        if (other->kind != UeType::Class || other.get() == t) continue;
        if (IsChildOf(t->u, ou)) AddCast(t, other.get());
        else if (IsChildOf(ou, t->u)) AddCast(other.get(), t);
    }
}

UeType* EnsureType(UObj* u) {
    auto it = gTypes.find(u);
    if (it != gTypes.end()) return it->second.get();
    auto nm = gNameOf.find(u);
    if (nm == gNameOf.end()) {
        ScanTypes();
        nm = gNameOf.find(u);
        if (nm == gNameOf.end()) return nullptr;
    }
    UObj* meta = reinterpret_cast<UObj*>(u->ClassPrivate);
    auto ty = std::make_unique<UeType>();
    ty->u = u;
    ty->name = nm->second;
    const char* T = ty->name.c_str();
    int r;
    if (IsChildOf(meta, gEnumClass)) {
        ty->kind = UeType::Enum;
        r = E->RegisterEnum(T);
        if (!Reg(r, "enum", T, "")) return nullptr;
        auto& names = At<ue4::TArray<uint8_t>>(u, kEnum_Names);
        std::set<std::string> seen;
        for (int i = 0; i < names.Num; ++i) {
            const uint8_t* e = names.Data + i * 16;
            std::string v = engine::NameToString(*reinterpret_cast<const ue4::FName*>(e));
            size_t c = v.rfind("::");
            if (c != std::string::npos) v = v.substr(c + 2);
            v = Sanitize(v);
            if (!seen.insert(v).second) continue;
            int64_t val = *reinterpret_cast<const int64_t*>(e + 8);
            E->RegisterEnumValue(T, v.c_str(), int(val));
        }
    } else if (IsChildOf(meta, gScriptStructClass)) {
        ty->kind = UeType::Struct;
        int size = StructSize(u), align = At<int32_t>(u, kStruct_MinAlignment);
        asQWORD flags = asOBJ_VALUE | asOBJ_APP_CLASS_CDAK | (align >= 16 ? asOBJ_APP_ALIGN16 : 0);
        r = E->RegisterObjectType(T, size, flags);
        if (!Reg(r, "struct", T, "")) return nullptr;
        std::string copy = std::string("void f(const ") + T + " &in)", assign = std::string(T) + "& opAssign(const " + T + " &in)";
        Reg(E->RegisterObjectBehaviour(T, asBEHAVE_CONSTRUCT, "void f()", asFUNCTION(StructCtor), asCALL_GENERIC, u), "ctor", T, "");
        Reg(E->RegisterObjectBehaviour(T, asBEHAVE_CONSTRUCT, copy.c_str(), asFUNCTION(StructCopyCtor), asCALL_GENERIC, u), "copy", T, copy);
        Reg(E->RegisterObjectBehaviour(T, asBEHAVE_DESTRUCT, "void f()", asFUNCTION(StructDtor), asCALL_GENERIC, u), "dtor", T, "");
        Reg(E->RegisterObjectMethod(T, assign.c_str(), asFUNCTION(StructAssign), asCALL_GENERIC, u), "assign", T, assign);
        AddMathHelpers(ty.get());
    } else {
        ty->kind = UeType::Class;
        r = E->RegisterObjectType(T, 0, asOBJ_REF | asOBJ_NOCOUNT);
        if (!Reg(r, "class", T, "")) return nullptr;
    }
    UeType* t = ty.get();
    t->typeId = E->GetTypeIdByDecl(T);
    gByTypeId[t->typeId] = t;
    gTypes[u] = std::move(ty);
    if (t->kind == UeType::Class) FinishClass(t);
    gQueue.push_back(t);
    return t;
}

// ------------------------------------------------------------------ TArray<T> view
struct ElemInfo {
    int size;
    const TypeDesc* value;  // value types: how to copy / init / destroy
};
std::unordered_map<int, TypeDesc> gValueDescByTypeId;

ElemInfo Elem(asITypeInfo* ti) {
    int sub = ti->GetSubTypeId();
    if (sub & asTYPEID_OBJHANDLE) return {8, nullptr};
    if (sub <= asTYPEID_DOUBLE) return {E->GetSizeOfPrimitiveType(sub), nullptr};
    if (asITypeInfo* st = E->GetTypeInfoById(sub); st && (st->GetFlags() & asOBJ_ENUM)) return {4, nullptr};
    auto it = gValueDescByTypeId.find(sub & asTYPEID_MASK_SEQNBR ? sub : sub);
    if (it != gValueDescByTypeId.end()) return {it->second.size, &it->second};
    if (auto ut = gByTypeId.find(sub); ut != gByTypeId.end() && ut->second->kind == UeType::Struct) {
        TypeDesc d;
        d.k = K::Struct;
        d.strct = ut->second->u;
        d.size = StructSize(d.strct);
        auto& slot = gValueDescByTypeId[sub] = d;
        return {d.size, &slot};
    }
    return {0, nullptr};
}

bool ArrayTemplateCallback(asITypeInfo* ti, bool& noGC) {
    noGC = true;
    return Elem(ti).size > 0;
}
void ArrNum(asIScriptGeneric* g) { g->SetReturnDWord(asDWORD(static_cast<ByteArray*>(g->GetObject())->Num)); }
void ArrIndex(asIScriptGeneric* g) {
    auto* a = static_cast<ByteArray*>(g->GetObject());
    asUINT i = g->GetArgDWord(0);
    if (i >= asUINT(a->Num)) { Throw("TArray index " + std::to_string(i) + " out of range (Num " + std::to_string(a->Num) + ")"); return; }
    g->SetReturnAddress(a->Data + size_t(i) * Elem(E->GetTypeInfoById(g->GetObjectTypeId())).size);
}
void ArrAdd(asIScriptGeneric* g) {
    auto* a = static_cast<ByteArray*>(g->GetObject());
    ElemInfo e = Elem(E->GetTypeInfoById(g->GetObjectTypeId()));
    if (a->Num == a->Max) {
        int nmax = std::max(4, a->Max * 2);
        void* d = engine::Realloc(a->Data, size_t(nmax) * e.size);
        if (!d) { Throw("out of memory"); return; }
        a->Data = static_cast<uint8_t*>(d);
        a->Max = nmax;
    }
    uint8_t* slot = a->Data + size_t(a->Num) * e.size;
    void* src = g->GetArgAddress(0);
    if (e.value) {
        ValueInit(*e.value, slot);
        ValueAssign(*e.value, slot, src);
    } else {
        std::memcpy(slot, src, size_t(e.size));
    }
    ++a->Num;
}
void ArrRemoveAt(asIScriptGeneric* g) {
    auto* a = static_cast<ByteArray*>(g->GetObject());
    ElemInfo e = Elem(E->GetTypeInfoById(g->GetObjectTypeId()));
    asUINT i = g->GetArgDWord(0);
    if (i >= asUINT(a->Num)) { Throw("TArray index out of range"); return; }
    uint8_t* slot = a->Data + size_t(i) * e.size;
    if (e.value) ValueDestroy(*e.value, slot);
    std::memmove(slot, slot + e.size, size_t(a->Num - int(i) - 1) * e.size);
    --a->Num;
}
void ArrEmpty(asIScriptGeneric* g) {
    auto* a = static_cast<ByteArray*>(g->GetObject());
    ElemInfo e = Elem(E->GetTypeInfoById(g->GetObjectTypeId()));
    if (e.value)
        for (int i = 0; i < a->Num; ++i) ValueDestroy(*e.value, a->Data + size_t(i) * e.size);
    a->Num = 0;
}

// ------------------------------------------------------------------ FString / FName / FText
void FStrCtor(ue4::FString* s) { new (s) ue4::FString(); }
void FStrCopy(const ue4::FString& o, ue4::FString* s) {
    new (s) ue4::FString();
    if (o.Data && o.Num > 0) StrSet(s, o.Data);
}
void FStrFromString(const std::string& v, ue4::FString* s) {
    new (s) ue4::FString();
    StrSet(s, engine::FromUtf8(v.c_str()));
}
void FStrDtor(ue4::FString* s) { if (s->Data) pFree(s->Data); }
ue4::FString& FStrAssign(const ue4::FString& o, ue4::FString* s) {
    if (&o != s) StrSet(s, o.Data && o.Num > 0 ? std::wstring(o.Data) : std::wstring());
    return *s;
}
ue4::FString& FStrAssignStr(const std::string& v, ue4::FString* s) { StrSet(s, engine::FromUtf8(v.c_str())); return *s; }
std::string FStrToString(ue4::FString* s) { return StrGet(s); }
int FStrLen(ue4::FString* s) { return s->Num > 0 ? s->Num - 1 : 0; }

void FNameCtor(ue4::FName* n) { *n = ue4::FName{0, 0}; }
void FNameFromString(const std::string& v, ue4::FName* n) { *n = engine::MakeName(v.c_str()); }
std::string FNameToString(ue4::FName* n) { return engine::NameToString(*n); }
bool FNameEquals(const ue4::FName& o, ue4::FName* n) { return n->ComparisonIndex == o.ComparisonIndex && n->Number == o.Number; }
bool FNameIsNone(ue4::FName* n) { return n->ComparisonIndex == 0 && n->Number == 0; }

void FTextCtor(void* t) { pTextCtor(t); }
void FTextCopy(const ue4::FText& o, void* t) { pTextCopy(t, &o); }
void FTextFromString(const std::string& v, void* t) {
    ue4::FText x = engine::MakeText(v.c_str());  // a new text: its reference is ours
    std::memcpy(t, &x, sizeof x);
}
void FTextDtor(void* t) { pTextDtor(t); }
void* FTextAssign(const ue4::FText& o, void* t) { pTextAssign(t, &o); return t; }
void* FTextAssignStr(const std::string& v, void* t) {
    ue4::FText x = engine::MakeText(v.c_str());
    pTextAssign(t, &x);
    pTextDtor(&x);
    return t;
}
std::string FTextToString(ue4::FText* t) { return engine::TextToUtf8(*t); }

void RegisterValueCore() {
    int r;
    r = E->RegisterObjectType("FString", sizeof(ue4::FString), asOBJ_VALUE | asOBJ_APP_CLASS_CDAK);
    Check(r, "type", "FString");
    E->RegisterObjectBehaviour("FString", asBEHAVE_CONSTRUCT, "void f()", asFUNCTION(FStrCtor), asCALL_CDECL_OBJLAST);
    E->RegisterObjectBehaviour("FString", asBEHAVE_CONSTRUCT, "void f(const FString &in)", asFUNCTION(FStrCopy), asCALL_CDECL_OBJLAST);
    E->RegisterObjectBehaviour("FString", asBEHAVE_CONSTRUCT, "void f(const string &in)", asFUNCTION(FStrFromString), asCALL_CDECL_OBJLAST);
    E->RegisterObjectBehaviour("FString", asBEHAVE_DESTRUCT, "void f()", asFUNCTION(FStrDtor), asCALL_CDECL_OBJLAST);
    E->RegisterObjectMethod("FString", "FString& opAssign(const FString &in)", asFUNCTION(FStrAssign), asCALL_CDECL_OBJLAST);
    E->RegisterObjectMethod("FString", "FString& opAssign(const string &in)", asFUNCTION(FStrAssignStr), asCALL_CDECL_OBJLAST);
    E->RegisterObjectMethod("FString", "string opImplConv() const", asFUNCTION(FStrToString), asCALL_CDECL_OBJLAST);
    E->RegisterObjectMethod("FString", "string ToString() const", asFUNCTION(FStrToString), asCALL_CDECL_OBJLAST);
    E->RegisterObjectMethod("FString", "int Len() const", asFUNCTION(FStrLen), asCALL_CDECL_OBJLAST);

    r = E->RegisterObjectType("FName", sizeof(ue4::FName), asOBJ_VALUE | asOBJ_POD | asOBJ_APP_CLASS_C | asOBJ_APP_CLASS_ALLINTS);
    Check(r, "type", "FName");
    E->RegisterObjectBehaviour("FName", asBEHAVE_CONSTRUCT, "void f()", asFUNCTION(FNameCtor), asCALL_CDECL_OBJLAST);
    E->RegisterObjectBehaviour("FName", asBEHAVE_CONSTRUCT, "void f(const string &in)", asFUNCTION(FNameFromString), asCALL_CDECL_OBJLAST);
    E->RegisterObjectMethod("FName", "string opImplConv() const", asFUNCTION(FNameToString), asCALL_CDECL_OBJLAST);
    E->RegisterObjectMethod("FName", "string ToString() const", asFUNCTION(FNameToString), asCALL_CDECL_OBJLAST);
    E->RegisterObjectMethod("FName", "bool opEquals(const FName &in) const", asFUNCTION(FNameEquals), asCALL_CDECL_OBJLAST);
    E->RegisterObjectMethod("FName", "bool IsNone() const", asFUNCTION(FNameIsNone), asCALL_CDECL_OBJLAST);

    r = E->RegisterObjectType("FText", sizeof(ue4::FText), asOBJ_VALUE | asOBJ_APP_CLASS_CDAK);
    Check(r, "type", "FText");
    E->RegisterObjectBehaviour("FText", asBEHAVE_CONSTRUCT, "void f()", asFUNCTION(FTextCtor), asCALL_CDECL_OBJLAST);
    E->RegisterObjectBehaviour("FText", asBEHAVE_CONSTRUCT, "void f(const FText &in)", asFUNCTION(FTextCopy), asCALL_CDECL_OBJLAST);
    E->RegisterObjectBehaviour("FText", asBEHAVE_CONSTRUCT, "void f(const string &in)", asFUNCTION(FTextFromString), asCALL_CDECL_OBJLAST);
    E->RegisterObjectBehaviour("FText", asBEHAVE_DESTRUCT, "void f()", asFUNCTION(FTextDtor), asCALL_CDECL_OBJLAST);
    E->RegisterObjectMethod("FText", "FText& opAssign(const FText &in)", asFUNCTION(FTextAssign), asCALL_CDECL_OBJLAST);
    E->RegisterObjectMethod("FText", "FText& opAssign(const string &in)", asFUNCTION(FTextAssignStr), asCALL_CDECL_OBJLAST);
    E->RegisterObjectMethod("FText", "string opImplConv() const", asFUNCTION(FTextToString), asCALL_CDECL_OBJLAST);
    E->RegisterObjectMethod("FText", "string ToString() const", asFUNCTION(FTextToString), asCALL_CDECL_OBJLAST);

    // Value descriptors for TArray<FString> etc.
    TypeDesc d;
    d.k = K::Str; d.size = sizeof(ue4::FString); gValueDescByTypeId[E->GetTypeIdByDecl("FString")] = d;
    d.k = K::Name; d.size = sizeof(ue4::FName); gValueDescByTypeId[E->GetTypeIdByDecl("FName")] = d;
    d.k = K::Text; d.size = sizeof(ue4::FText); gValueDescByTypeId[E->GetTypeIdByDecl("FText")] = d;

    // TArray<T>: a view of an array that lives in game memory (no construction from scripts).
    r = E->RegisterObjectType("TArray<class T>", 0, asOBJ_REF | asOBJ_NOCOUNT | asOBJ_TEMPLATE);
    Check(r, "type", "TArray<T>");
    E->RegisterObjectBehaviour("TArray<T>", asBEHAVE_TEMPLATE_CALLBACK, "bool f(int&in, bool&out)", asFUNCTION(ArrayTemplateCallback), asCALL_CDECL);
    E->RegisterObjectMethod("TArray<T>", "uint Num() const", asFUNCTION(ArrNum), asCALL_GENERIC);
    E->RegisterObjectMethod("TArray<T>", "T& opIndex(uint)", asFUNCTION(ArrIndex), asCALL_GENERIC);
    E->RegisterObjectMethod("TArray<T>", "const T& opIndex(uint) const", asFUNCTION(ArrIndex), asCALL_GENERIC);
    E->RegisterObjectMethod("TArray<T>", "void Add(const T&in)", asFUNCTION(ArrAdd), asCALL_GENERIC);
    E->RegisterObjectMethod("TArray<T>", "void RemoveAt(uint)", asFUNCTION(ArrRemoveAt), asCALL_GENERIC);
    E->RegisterObjectMethod("TArray<T>", "void Empty()", asFUNCTION(ArrEmpty), asCALL_GENERIC);
}

}  // namespace

void RegisterUeCore(asIScriptEngine* e) {
    E = e;
    bool ok = true;
    ok &= Res(pStructInit, "_ZNK7UStruct16InitializeStructEPvi");
    ok &= Res(pStructDestroy, "_ZNK7UStruct13DestroyStructEPvi");
    ok &= Res(pScriptStructInit, "_ZNK13UScriptStruct16InitializeStructEPvi");
    ok &= Res(pScriptStructDestroy, "_ZNK13UScriptStruct13DestroyStructEPvi");
    ok &= Res(pScriptStructCopy, "_ZNK13UScriptStruct16CopyScriptStructEPvPKvi");
    ok &= Res(pTextCtor, "_ZN5FTextC1Ev");
    ok &= Res(pTextCopy, "_ZN5FTextC1ERKS_");
    ok &= Res(pTextAssign, "_ZN5FTextaSERKS_");
    ok &= Res(pTextDtor, "_ZN5FTextD2Ev");
    ok &= Res(pMalloc, "_ZN7FMemory6MallocEyj");
    ok &= Res(pFree, "_ZN7FMemory4FreeEPv");
    gClassClass = engine::FindObject("/Script/CoreUObject.Class");
    gScriptStructClass = engine::FindObject("/Script/CoreUObject.ScriptStruct");
    gEnumClass = engine::FindObject("/Script/CoreUObject.Enum");
    gObjectClass = engine::FindObject("/Script/CoreUObject.Object");
    gFunctionClass = engine::FindObject("/Script/CoreUObject.Function");
    gActorClass = engine::FindObject("/Script/Engine.Actor");
    if (!ok || !gClassClass || !gScriptStructClass || !gEnumClass || !gObjectClass || !gActorClass) {
        LOGE("script: engine reflection not available, game types disabled");
        return;
    }
    RegisterValueCore();
    ScanTypes();
    // UObject and UClass appear in every class's core methods: declare both before finishing either.
    SoftErrors soft;
    std::vector<UeType*> boot;
    for (UObj* u : {gObjectClass, gClassClass}) {
        auto ty = std::make_unique<UeType>();
        ty->u = u;
        ty->name = gNameOf[u];
        ty->kind = UeType::Class;
        if (!Reg(E->RegisterObjectType(ty->name.c_str(), 0, asOBJ_REF | asOBJ_NOCOUNT), "class", ty->name, "")) return;
        ty->typeId = E->GetTypeIdByDecl(ty->name.c_str());
        gByTypeId[ty->typeId] = ty.get();
        boot.push_back(ty.get());
        gTypes[u] = std::move(ty);
    }
    for (UeType* t : boot) {
        FinishClass(t);
        gQueue.push_back(t);
    }
    LOG("script: %zu game types known (struct sizes: FVector %d, FTransform %d)", gNames.size(),
        gNames.count("FVector") ? StructSize(gNames["FVector"]) : -1,
        gNames.count("FTransform") ? StructSize(gNames["FTransform"]) : -1);
}

bool IsUeType(const std::string& asName) {
    ScanTypes();
    return gNames.count(asName) != 0;
}

void PrepareUe(const std::set<std::string>& tokens) {
    if (!gObjectClass) return;
    SoftErrors soft;
    ScanTypes();
    size_t before = gTokens.size();
    gTokens.insert(tokens.begin(), tokens.end());
    for (const std::string& tok : tokens) {
        auto it = gNames.find(tok);
        if (it != gNames.end()) EnsureType(it->second);
    }
    if (gTokens.size() != before)
        for (auto& [u, t] : gTypes) gQueue.push_back(t.get());
    // Members can name more types (field and parameter types): keep going until nothing is new.
    while (!gQueue.empty()) {
        UeType* t = gQueue.back();
        gQueue.pop_back();
        SyncMembers(t);
    }
}

}  // namespace script

// ------------------------------------------------------------------ as.predefined
// Declarations of everything a script can use, for editors (VS Code "AngelScript Language
// Server" reads as.predefined from the workspace root). Game types come straight from
// reflection with the same names and mapping as the on-demand registration above (nothing is
// registered here); the loader's own API (ark::, mem::, UI::, FString ...) is listed from the
// engine.
namespace script {
namespace {

std::string PreType(UObj* prop, bool param, bool* ok) {
    const std::string k = engine::TypeOf(prop);
    static const std::map<std::string, std::string> kNum = {
        {"Int8Property", "int8"}, {"Int16Property", "int16"}, {"IntProperty", "int"}, {"Int64Property", "int64"},
        {"UInt16Property", "uint16"}, {"UInt32Property", "uint"}, {"UInt64Property", "uint64"},
        {"FloatProperty", "float"}, {"DoubleProperty", "double"}, {"BoolProperty", "bool"},
        {"NameProperty", "FName"}, {"StrProperty", "FString"}, {"TextProperty", "FText"}};
    auto n = kNum.find(k);
    if (n != kNum.end()) return n->second;
    auto named = [&](UObj* u) -> std::string {
        auto it = u ? gNameOf.find(u) : gNameOf.end();
        if (it == gNameOf.end() || !engine::IsValid(u)) { *ok = false; return "?"; }
        return it->second;
    };
    if (k == "ByteProperty") return Extra(prop) ? named(Extra(prop)) : "uint8";
    if (k == "EnumProperty") return named(Extra2(prop));
    if (k == "ClassProperty") return "UClass@";
    if (k == "ObjectProperty" || k == "WeakObjectProperty") return named(Extra(prop)) + "@";
    if (k == "StructProperty") return named(Extra(prop));
    if (k == "ArrayProperty") {
        std::string in = Extra(prop) ? PreType(Extra(prop), false, ok) : "?";
        return param ? "array<" + in + ">" : "TArray<" + in + ">@";
    }
    *ok = false;
    return "?";
}

bool IsStructName(const std::string& t) {
    auto it = gNames.find(t);
    return it != gNames.end() && IsChildOf(reinterpret_cast<UObj*>(it->second->ClassPrivate), gScriptStructClass);
}

void PreMembers(std::string& o, UObj* u, bool isClass, std::string* statics) {
    std::set<std::string> seen;
    for (UObj* f = Children(u); f; f = NextField(f)) {
        std::string name = Sanitize(engine::Name(f));
        if (!seen.insert(name).second) continue;
        bool ok = true;
        if (engine::IsProperty(f)) {
            std::string t = PreType(f, false, &ok);
            if (!ok) continue;
            o += "    " + t + " " + name + (ArrayDim(f) > 1 ? "[" + std::to_string(ArrayDim(f)) + "]" : "") + ";\n";
        } else if (isClass && engine::IsFunction(f)) {
            uint32_t flags = At<uint32_t>(f, kFunc_Flags);
            if (flags & FUNC_Delegate) continue;
            std::string ret = "void", args;
            for (UObj* p = Children(f); p && ok; p = NextField(p)) {
                if (!engine::IsProperty(p) || !(PFlags(p) & ue4::CPF_Parm)) continue;
                uint64_t pf = PFlags(p);
                std::string t = PreType(p, true, &ok);
                if (!ok) break;
                if (pf & ue4::CPF_ReturnParm) { ret = t.compare(0, 6, "array<") == 0 ? t + "@" : t; continue; }
                bool out = (pf & ue4::CPF_OutParm) && !(pf & CPF_ConstParm);
                bool value = t == "FName" || t == "FString" || t == "FText" || t.compare(0, 6, "array<") == 0 || IsStructName(t);
                std::string d = out ? t + " &out" : value ? "const " + t + " &in" : t;
                args += (args.empty() ? "" : ", ") + d + " " + Sanitize(engine::Name(p));
            }
            if (!ok) continue;
            std::string decl = ret + " " + name + "(" + args + ");\n";
            if (flags & FUNC_Static) *statics += "    " + decl;
            else o += "    " + decl;
        }
    }
}

std::string Z(const char* c) { return c ? c : ""; }  // AngelScript may return null names

std::string InNs(const std::string& ns, const std::string& decl) {
    return ns.empty() ? decl + "\n" : "namespace " + ns + " { " + decl + " }\n";
}

}  // namespace

std::string Predefined() {
    std::string o = "// ArkModLoader script API for editors: put this file into your mod folder (workspace root).\n"
                    "// Generated by the game (MODS -> DUMP SDK); game types are named as the script host names them.\n\n";
    for (asUINT i = 0; i < E->GetObjectTypeCount(); ++i) {
        asITypeInfo* t = E->GetObjectTypeByIndex(i);
        if (gNames.count(Z(t->GetName()))) continue;  // game types: written below
        std::string ns = Z(t->GetNamespace()), name = Z(t->GetName()), body;
        for (asUINT b = 0; b < t->GetBehaviourCount(); ++b) {
            asEBehaviours beh;
            asIScriptFunction* f = t->GetBehaviourByIndex(b, &beh);
            if (beh != asBEHAVE_CONSTRUCT) continue;
            std::string d = Z(f->GetDeclaration(false, false, true));
            body += "    " + name + d.substr(d.find('(')) + ";\n";
        }
        for (asUINT m = 0; m < t->GetMethodCount(); ++m)
            body += "    " + Z(t->GetMethodByIndex(m)->GetDeclaration(false, false, true)) + ";\n";
        if (t->GetSubTypeCount() > 0) name += "<class T>";
        std::string cls = "class " + name + " {\n" + body + "}";
        o += ns.empty() ? cls + "\n" : "namespace " + ns + " {\n" + cls + "\n}\n";
    }
    for (asUINT i = 0; i < E->GetFuncdefCount(); ++i) {
        asITypeInfo* t = E->GetFuncdefByIndex(i);
        o += InNs(Z(t->GetNamespace()), "funcdef " + Z(t->GetFuncdefSignature()->GetDeclaration(false, false, true)) + ";");
    }
    for (asUINT i = 0; i < E->GetGlobalFunctionCount(); ++i) {
        asIScriptFunction* f = E->GetGlobalFunctionByIndex(i);
        std::string ns = Z(f->GetNamespace());
        if (!ns.empty() && gNames.count(ns)) continue;  // StaticClass / static UFunctions: below
        o += InNs(ns, Z(f->GetDeclaration(false, false, true)) + ";");
    }
    o += "\n// ---- game types\n";
    ScanTypes();
    std::vector<std::pair<std::string, UObj*>> all(gNames.begin(), gNames.end());
    std::sort(all.begin(), all.end());
    for (auto& entry : all) {
        const std::string& name = entry.first;
        UObj* u = entry.second;
        if (!engine::IsValid(u)) continue;
        UObj* meta = reinterpret_cast<UObj*>(u->ClassPrivate);
        if (IsChildOf(meta, gEnumClass)) {
            o += "enum " + name + " {";
            auto& names = At<ue4::TArray<uint8_t>>(u, kEnum_Names);
            std::set<std::string> seen;
            for (int i = 0; i < names.Num; ++i) {
                std::string v = engine::NameToString(*reinterpret_cast<const ue4::FName*>(names.Data + i * 16));
                size_t c = v.rfind("::");
                v = Sanitize(c == std::string::npos ? v : v.substr(c + 2));
                if (!seen.insert(v).second) continue;
                o += (seen.size() > 1 ? ", " : " ") + v + " = " + std::to_string(int(*reinterpret_cast<const int64_t*>(names.Data + i * 16 + 8)));
            }
            o += " }\n";
            continue;
        }
        bool isClass = IsChildOf(meta, gClassClass);
        UObj* super = Super(u);
        auto sn = super && engine::IsValid(super) ? gNameOf.find(super) : gNameOf.end();
        std::string statics;
        o += "class " + name + (sn != gNameOf.end() ? " : " + sn->second : "") + " {\n";
        PreMembers(o, u, isClass, &statics);
        o += "}\n";
        if (isClass) o += "namespace " + name + " {\n    UClass@ StaticClass();\n" + statics + "}\n";
    }
    return o;
}

}  // namespace script
