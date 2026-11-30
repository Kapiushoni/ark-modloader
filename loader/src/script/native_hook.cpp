// Script hooks on any native engine function (not only UFunctions through ProcessEvent).
//
//   ark::HookNative("_ZN16APrimalCharacter3DieEfR13FDamageEventP10AControllerP6AActor", function(ark::NativeCall@ c) {
//       print("Die, damage " + c.FloatArg(0));   // float args by index among float args (s0..s7)
//       c.CallOriginal();                         // optional: without it the original runs after you
//   });
//
// Each hooked function gets a permanent inline hook to a small thunk written at run time, so there
// is no limit on the number of hooked functions. The thunk loads its Slot* into x16 and jumps to the
// common stub, which saves the argument registers (x0-x8, d0-d7); the dispatcher runs the scripts'
// handlers (game thread only; other threads and nested calls go straight to the original), then
// returns x0 / d0. Unloading a script removes its handlers; the patch stays and just passes through,
// so script mods keep reloading live. Limits: arguments must fit in registers (8 integer/pointer +
// 8 float); the function's prologue must have no pc-relative instruction (the inline hook says so).
#include <pthread.h>
#include <sys/mman.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <memory>
#include <vector>

#include "../dispatch.h"
#include "../engine.h"
#include "../hook.h"
#include "../log.h"
#include "internal.h"

struct ArkNativeRegs {        // layout used by the asm below
    uint64_t x[8];            // 0
    double d[8];              // 64
    uint64_t x8;              // 128 (indirect result address)
    uint64_t retX;            // 136
    double retD;              // 144
    uint64_t pad;             // 152
    uint64_t fp, lr;          // 160
};                            // 176
static_assert(sizeof(ArkNativeRegs) == 176, "regs layout");

extern "C" {
void arkml_native_dispatch(void* slot, ArkNativeRegs* r);
void* arkml_native_dispatch_ptr = reinterpret_cast<void*>(&arkml_native_dispatch);
}

namespace script {
namespace {

// Calls fn with the saved argument registers; stores x0 / d0 into retX / retD.
__attribute__((naked)) void CallWithRegs(void* fn, ArkNativeRegs* r) {
    asm volatile(
        "stp x29, x30, [sp, #-32]!\n"
        "mov x29, sp\n"
        "str x19, [sp, #16]\n"
        "mov x19, x1\n"
        "mov x16, x0\n"
        "ldp x0, x1, [x19, #0]\n"
        "ldp x2, x3, [x19, #16]\n"
        "ldp x4, x5, [x19, #32]\n"
        "ldp x6, x7, [x19, #48]\n"
        "ldp d0, d1, [x19, #64]\n"
        "ldp d2, d3, [x19, #80]\n"
        "ldp d4, d5, [x19, #96]\n"
        "ldp d6, d7, [x19, #112]\n"
        "ldr x8, [x19, #128]\n"
        "blr x16\n"
        "str x0, [x19, #136]\n"
        "str d0, [x19, #144]\n"
        "ldr x19, [sp, #16]\n"
        "ldp x29, x30, [sp], #32\n"
        "ret\n");
}

// Entered from a thunk with x16 = the Slot*; everything else is as at the hooked function's entry.
__attribute__((naked)) void CommonStub() {
    asm volatile(
        "sub sp, sp, #176\n"
        "stp x0, x1, [sp, #0]\n"
        "stp x2, x3, [sp, #16]\n"
        "stp x4, x5, [sp, #32]\n"
        "stp x6, x7, [sp, #48]\n"
        "stp d0, d1, [sp, #64]\n"
        "stp d2, d3, [sp, #80]\n"
        "stp d4, d5, [sp, #96]\n"
        "stp d6, d7, [sp, #112]\n"
        "str x8, [sp, #128]\n"
        "stp x29, x30, [sp, #160]\n"
        "mov x29, sp\n"
        "mov x0, x16\n"
        "mov x1, sp\n"
        "adrp x16, arkml_native_dispatch_ptr\n"
        "ldr x16, [x16, :lo12:arkml_native_dispatch_ptr]\n"
        "blr x16\n"
        "ldr x0, [sp, #136]\n"
        "ldr d0, [sp, #144]\n"
        "ldp x29, x30, [sp, #160]\n"
        "add sp, sp, #176\n"
        "ret\n");
}

struct Handler { Script* s; Callback* cb; };

}  // namespace

struct Slot {
    int id = 0;
    void* target = nullptr;
    void* original = nullptr;  // trampoline to the original code
    std::string symbol;
    std::vector<Handler> handlers;
};

namespace {

std::vector<Slot*> gSlots;              // never freed: patched code points at them; changed on the game thread
thread_local std::vector<int> tInside;  // per slot id: calls of that function running on this thread

int& Inside(const Slot* slot) {
    if (tInside.size() <= static_cast<size_t>(slot->id)) tInside.resize(slot->id + 16);
    return tInside[slot->id];
}

// Thunk (32 bytes): ldr x16, =slot; ldr x17, =CommonStub; br x17; nop; .quad slot; .quad CommonStub.
// x16 / x17 are the intra-procedure-call scratch registers, free at a function's entry.
void* MakeThunk(Slot* slot) {
    static uint8_t* page = nullptr;
    static size_t used = 0;
    constexpr size_t kPage = 4096, kSize = 32;
    if (!page || used + kSize > kPage) {
        void* p = mmap(nullptr, kPage, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) return nullptr;
        page = static_cast<uint8_t*>(p);
        used = 0;
    }
    auto* t = reinterpret_cast<uint32_t*>(page + used);
    t[0] = 0x58000090;  // ldr x16, #16  -> slot
    t[1] = 0x580000B1;  // ldr x17, #20  -> stub (byte 24)
    t[2] = 0xD61F0220;  // br x17
    t[3] = 0xD503201F;  // nop
    void* stub = reinterpret_cast<void*>(&CommonStub);
    std::memcpy(t + 4, &slot, 8);
    std::memcpy(t + 6, &stub, 8);
    __builtin___clear_cache(reinterpret_cast<char*>(t), reinterpret_cast<char*>(t + 8));
    used += kSize;
    return t;
}

// What a handler sees (valid during the call).
struct NativeCall {
    ArkNativeRegs* r;
    Slot* slot;
    bool originalCalled = false, returnSet = false;
};

void CallOriginal(NativeCall* c) {
    if (c->originalCalled) return;
    c->originalCalled = true;
    ++Inside(c->slot);
    CallWithRegs(c->slot->original, c->r);
    --Inside(c->slot);
}

uint64_t Arg(asUINT i, NativeCall* c) { return i < 8 ? c->r->x[i] : (Throw("NativeCall: argument index 0..7"), 0); }
void SetArg(asUINT i, uint64_t v, NativeCall* c) { if (i < 8) c->r->x[i] = v; else Throw("NativeCall: argument index 0..7"); }
float FloatArg(asUINT i, NativeCall* c) {
    if (i >= 8) { Throw("NativeCall: float argument index 0..7"); return 0; }
    float f;
    std::memcpy(&f, &c->r->d[i], sizeof f);  // s<i> is the low half of d<i>
    return f;
}
void SetFloatArg(asUINT i, float v, NativeCall* c) {
    if (i >= 8) { Throw("NativeCall: float argument index 0..7"); return; }
    std::memcpy(&c->r->d[i], &v, sizeof v);
}
double DoubleArg(asUINT i, NativeCall* c) { return i < 8 ? c->r->d[i] : 0; }
ue4::UObject* ObjectArg(asUINT i, NativeCall* c) {
    if (i >= 8) return nullptr;
    auto* o = reinterpret_cast<ue4::UObject*>(c->r->x[i]);
    return o && engine::IsValid(o) ? o : nullptr;
}
uint64_t GetReturn(NativeCall* c) { return c->r->retX; }
void SetReturn(uint64_t v, NativeCall* c) { c->r->retX = v; c->returnSet = true; }
float GetFloatReturn(NativeCall* c) { float f; std::memcpy(&f, &c->r->retD, sizeof f); return f; }
void SetFloatReturn(float v, NativeCall* c) { std::memcpy(&c->r->retD, &v, sizeof v); c->returnSet = true; }
bool OriginalCalled(NativeCall* c) { return c->originalCalled; }

bool HookNative(const std::string& symbol, asIScriptFunction* fn) {
    Script* s = Current();
    if (!s || !fn) { if (fn) fn->Release(); return false; }
    void* target = engine::Sym(symbol.c_str());
    if (!target) { fn->Release(); Throw("HookNative: symbol not found: " + symbol); return false; }
    Slot* slot = nullptr;
    for (Slot* x : gSlots) if (x->target == target) slot = x;
    if (!slot) {
        auto* fresh = new Slot;
        fresh->id = static_cast<int>(gSlots.size());
        fresh->target = target;
        fresh->symbol = symbol;
        const char* err = "mmap thunk failed";
        void* thunk = MakeThunk(fresh);
        void* orig = thunk ? hook::InlineHook(target, thunk, &err) : nullptr;
        if (!orig) { delete fresh; fn->Release(); Throw("HookNative " + symbol + ": " + err); return false; }
        // Another thread may enter the thunk right after the patch, before `original` is set:
        // InlineHook returns the trampoline only after patching, so publish it at once; until
        // then DispatchSlot waits for it (a few instructions).
        __atomic_store_n(&fresh->original, orig, __ATOMIC_RELEASE);
        gSlots.push_back(fresh);
        slot = fresh;
        LOG("script: native hook on %s", symbol.c_str());
    }
    Callback* cb = Keep(s, fn);
    fn->Release();
    slot->handlers.push_back(Handler{s, cb});
    return true;
}

}  // namespace

void DispatchSlot(Slot& slot, ArkNativeRegs* r) {
    r->retX = 0;
    r->retD = 0;
    while (!__atomic_load_n(&slot.original, __ATOMIC_ACQUIRE)) {}  // see HookNative
    int& inside = Inside(&slot);
    if (slot.handlers.empty() || inside > 0 || !dispatch::OnGameThread()) {
        ++inside;
        CallWithRegs(slot.original, r);
        --inside;
        return;
    }
    NativeCall c{r, &slot};
    std::vector<Handler> hs = slot.handlers;  // a handler may unload its mod
    ++inside;  // the function called again from inside a handler goes to the original
    for (const Handler& h : hs) {
        if (h.s->dead) continue;
        Call(h.s, h.cb->fn, [&](asIScriptContext* ctx) { ctx->SetArgAddress(0, &c); });
    }
    --inside;
    if (!c.originalCalled && !c.returnSet) CallOriginal(&c);
}

void RegisterNativeHooks(asIScriptEngine* e) {
    auto R = [](int r, const char* what) { Check(r, "register", what); };
    R(e->SetDefaultNamespace("ark"), "ns");
    R(e->RegisterObjectType("NativeCall", 0, asOBJ_REF | asOBJ_NOCOUNT), "NativeCall");
    R(e->RegisterObjectMethod("NativeCall", "uint64 Arg(uint) const", asFUNCTION(Arg), asCALL_CDECL_OBJLAST), "Arg");
    R(e->RegisterObjectMethod("NativeCall", "void SetArg(uint, uint64)", asFUNCTION(SetArg), asCALL_CDECL_OBJLAST), "SetArg");
    R(e->RegisterObjectMethod("NativeCall", "float FloatArg(uint) const", asFUNCTION(FloatArg), asCALL_CDECL_OBJLAST), "FloatArg");
    R(e->RegisterObjectMethod("NativeCall", "void SetFloatArg(uint, float)", asFUNCTION(SetFloatArg), asCALL_CDECL_OBJLAST), "SetFloatArg");
    R(e->RegisterObjectMethod("NativeCall", "double DoubleArg(uint) const", asFUNCTION(DoubleArg), asCALL_CDECL_OBJLAST), "DoubleArg");
    R(e->RegisterObjectMethod("NativeCall", "UObject@ Object(uint) const", asFUNCTION(ObjectArg), asCALL_CDECL_OBJLAST), "Object");
    R(e->RegisterObjectMethod("NativeCall", "void CallOriginal()", asFUNCTION(CallOriginal), asCALL_CDECL_OBJLAST), "CallOriginal");
    R(e->RegisterObjectMethod("NativeCall", "bool get_OriginalCalled() const property", asFUNCTION(OriginalCalled), asCALL_CDECL_OBJLAST), "OriginalCalled");
    R(e->RegisterObjectMethod("NativeCall", "uint64 get_Return() const property", asFUNCTION(GetReturn), asCALL_CDECL_OBJLAST), "Return");
    R(e->RegisterObjectMethod("NativeCall", "void SetReturn(uint64)", asFUNCTION(SetReturn), asCALL_CDECL_OBJLAST), "SetReturn");
    R(e->RegisterObjectMethod("NativeCall", "float get_FloatReturn() const property", asFUNCTION(GetFloatReturn), asCALL_CDECL_OBJLAST), "FloatReturn");
    R(e->RegisterObjectMethod("NativeCall", "void SetFloatReturn(float)", asFUNCTION(SetFloatReturn), asCALL_CDECL_OBJLAST), "SetFloatReturn");
    R(e->RegisterFuncdef("void NativeHook(NativeCall@)"), "NativeHook");
    R(e->RegisterGlobalFunction("bool HookNative(const string &in, NativeHook@)", asFUNCTION(HookNative), asCALL_CDECL), "HookNative");
    R(e->SetDefaultNamespace(""), "ns");
}

void DropNativeHooks(Script* s) {
    for (Slot* x : gSlots) {
        auto& h = x->handlers;
        h.erase(std::remove_if(h.begin(), h.end(), [&](const Handler& v) { return v.s == s; }), h.end());
    }
}

}  // namespace script

extern "C" void arkml_native_dispatch(void* slot, ArkNativeRegs* r) {
    script::DispatchSlot(*static_cast<script::Slot*>(slot), r);
}
