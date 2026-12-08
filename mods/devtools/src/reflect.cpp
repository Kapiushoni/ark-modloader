#include "reflect.h"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "engine.h"

namespace reflect {
namespace {

using ue4::At;

constexpr int kEnum_Names = 0x40;  // UEnum: TArray<TPair<FName, int64>> (verified by the SDK dump)

UObject* Children(UObject* s) { return At<UObject*>(s, ue4::kStruct_Children); }
UObject* Next(UObject* f) { return At<UObject*>(f, ue4::kField_Next); }
UObject* Extra(UObject* p, int off = ue4::kProp_Extra) { return At<UObject*>(p, off); }
uint64_t Flags(UObject* p) { return At<uint64_t>(p, ue4::kProp_Flags); }

std::string N(UObject* o) { return o ? engine::Name(o) : std::string("?"); }

std::string Num(double v) {
    char b[48];
    snprintf(b, sizeof b, "%.4g", v);
    return b;
}

std::string EnumName(UObject* e, int64_t v) {
    if (!e) return std::to_string(v);
    auto& names = At<ue4::TArray<uint8_t>>(e, kEnum_Names);
    for (int i = 0; i < names.Num && i < 512; ++i) {
        const uint8_t* pair = names.Data + i * 16;
        if (*reinterpret_cast<const int64_t*>(pair + 8) != v) continue;
        std::string s = engine::NameToString(*reinterpret_cast<const ue4::FName*>(pair));
        size_t c = s.rfind("::");
        return (c == std::string::npos ? s : s.substr(c + 2)) + " (" + std::to_string(v) + ")";
    }
    return std::to_string(v);
}

bool EnumValue(UObject* e, const std::string& text, int64_t* out) {
    char* end = nullptr;
    long long v = strtoll(text.c_str(), &end, 10);
    if (end && end != text.c_str() && *end == 0) { *out = v; return true; }
    if (!e) return false;
    auto& names = At<ue4::TArray<uint8_t>>(e, kEnum_Names);
    for (int i = 0; i < names.Num && i < 512; ++i) {
        const uint8_t* pair = names.Data + i * 16;
        std::string s = engine::NameToString(*reinterpret_cast<const ue4::FName*>(pair));
        size_t c = s.rfind("::");
        if ((c == std::string::npos ? s : s.substr(c + 2)) == text || s == text) {
            *out = *reinterpret_cast<const int64_t*>(pair + 8);
            return true;
        }
    }
    return false;
}

// Floats of a known math struct: count, or 0.
int FloatStruct(UObject* strct) {
    const std::string n = N(strct);
    if (n == "Vector" || n == "Rotator") return 3;
    if (n == "Vector2D") return 2;
    if (n == "LinearColor" || n == "Quat" || n == "Vector4") return 4;
    return 0;
}

bool ParseFloats(const std::string& text, float* out, int n) {
    const char* p = text.c_str();
    for (int i = 0; i < n; ++i) {
        while (*p == ' ' || *p == ',' || *p == '(' || *p == ';') ++p;
        char* end = nullptr;
        out[i] = strtof(p, &end);
        if (end == p) return false;
        p = end;
    }
    return true;
}

}  // namespace

UObject* ClassOf(UObject* o) { return o ? reinterpret_cast<UObject*>(o->ClassPrivate) : nullptr; }
UObject* Super(UObject* s) { return s ? At<UObject*>(s, ue4::kStruct_Super) : nullptr; }

std::vector<Member> Properties(UObject* cls, bool parents) {
    std::vector<Member> out;
    for (UObject* s = cls; s; s = parents ? Super(s) : nullptr)
        for (UObject* f = Children(s); f; f = Next(f))
            if (engine::IsProperty(f)) out.push_back({f, s});
    return out;
}

std::vector<Member> Functions(UObject* cls, bool parents) {
    std::vector<Member> out;
    for (UObject* s = cls; s; s = parents ? Super(s) : nullptr)
        for (UObject* f = Children(s); f; f = Next(f))
            if (engine::IsFunction(f)) out.push_back({f, s});
    return out;
}

std::string TypeName(UObject* p) {
    const std::string t = engine::TypeOf(p);
    if (t == "FloatProperty") return "float";
    if (t == "DoubleProperty") return "double";
    if (t == "IntProperty") return "int32";
    if (t == "Int8Property") return "int8";
    if (t == "Int16Property") return "int16";
    if (t == "Int64Property") return "int64";
    if (t == "ByteProperty") return Extra(p) ? N(Extra(p)) : "uint8";
    if (t == "UInt16Property") return "uint16";
    if (t == "UInt32Property") return "uint32";
    if (t == "UInt64Property") return "uint64";
    if (t == "BoolProperty") return "bool";
    if (t == "StrProperty") return "FString";
    if (t == "NameProperty") return "FName";
    if (t == "TextProperty") return "FText";
    if (t == "EnumProperty") return N(Extra(p, ue4::kProp_Extra + 8));
    if (t == "StructProperty") return "F" + N(Extra(p));
    if (t == "ObjectProperty") return N(Extra(p)) + "*";
    if (t == "ClassProperty") return "TSubclassOf<" + N(Extra(p, ue4::kProp_Extra + 8)) + ">";
    if (t == "WeakObjectProperty") return "TWeakObjectPtr<" + N(Extra(p)) + ">";
    if (t == "ArrayProperty") return Extra(p) ? "TArray<" + TypeName(Extra(p)) + ">" : "TArray";
    if (t == "MapProperty") return "TMap";
    if (t == "SetProperty") return "TSet";
    if (t == "DelegateProperty") return "delegate";
    if (t == "MulticastDelegateProperty") return "multicast delegate";
    return t;
}

UObject* ObjectValue(UObject* p, const uint8_t* v) {
    const std::string t = engine::TypeOf(p);
    UObject* o = nullptr;
    if (t == "ObjectProperty" || t == "ClassProperty") o = *reinterpret_cast<UObject* const*>(v);
    else if (t == "WeakObjectProperty") o = engine::ResolveWeak(*reinterpret_cast<const ue4::FWeakObjectPtr*>(v));
    return o && engine::IsValid(o) ? o : nullptr;
}

int ArrayNum(UObject* p, const uint8_t* v) {
    if (engine::TypeOf(p) != "ArrayProperty") return -1;
    return reinterpret_cast<const ue4::TArray<uint8_t>*>(v)->Num;
}

bool ObjectArray(UObject* p, const uint8_t* v, std::vector<UObject*>* out) {
    UObject* inner = engine::TypeOf(p) == "ArrayProperty" ? Extra(p) : nullptr;
    if (!inner) return false;
    const std::string it = engine::TypeOf(inner);
    if (it != "ObjectProperty" && it != "ClassProperty" && it != "WeakObjectProperty") return false;
    auto* arr = reinterpret_cast<const ue4::TArray<uint8_t>*>(v);
    int size = At<int32_t>(inner, ue4::kProp_ElementSize);
    for (int i = 0; i < arr->Num && i < 2000; ++i)
        if (UObject* o = ObjectValue(inner, arr->Data + i * size)) out->push_back(o);
    return true;
}

std::string Format(UObject* p, const uint8_t* v) {
    const std::string t = engine::TypeOf(p);
    if (t == "FloatProperty") return Num(*reinterpret_cast<const float*>(v));
    if (t == "DoubleProperty") return Num(*reinterpret_cast<const double*>(v));
    if (t == "IntProperty") return std::to_string(*reinterpret_cast<const int32_t*>(v));
    if (t == "Int8Property") return std::to_string(*reinterpret_cast<const int8_t*>(v));
    if (t == "Int16Property") return std::to_string(*reinterpret_cast<const int16_t*>(v));
    if (t == "Int64Property") return std::to_string(*reinterpret_cast<const int64_t*>(v));
    if (t == "UInt16Property") return std::to_string(*reinterpret_cast<const uint16_t*>(v));
    if (t == "UInt32Property") return std::to_string(*reinterpret_cast<const uint32_t*>(v));
    if (t == "UInt64Property") return std::to_string(*reinterpret_cast<const uint64_t*>(v));
    if (t == "ByteProperty") return EnumName(Extra(p), *v);
    if (t == "EnumProperty") {
        UObject* under = Extra(p);
        int size = under ? At<int32_t>(under, ue4::kProp_ElementSize) : 1;
        int64_t x = size == 1 ? *v : size == 2 ? *reinterpret_cast<const int16_t*>(v)
                                : size == 4 ? *reinterpret_cast<const int32_t*>(v) : *reinterpret_cast<const int64_t*>(v);
        return EnumName(Extra(p, ue4::kProp_Extra + 8), x);
    }
    if (t == "BoolProperty") return (v[At<uint8_t>(p, ue4::kBool_ByteOffset)] & At<uint8_t>(p, ue4::kBool_ByteMask)) ? "true" : "false";
    if (t == "StrProperty") {
        auto* s = reinterpret_cast<const ue4::FString*>(v);
        return "\"" + (s->Data ? engine::ToUtf8(s->Data) : std::string()) + "\"";
    }
    if (t == "NameProperty") return engine::NameToString(*reinterpret_cast<const ue4::FName*>(v));
    if (t == "TextProperty") return "\"" + engine::TextToUtf8(*reinterpret_cast<const ue4::FText*>(v)) + "\"";
    if (t == "ObjectProperty" || t == "ClassProperty" || t == "WeakObjectProperty") {
        UObject* o = ObjectValue(p, v);
        return o ? N(o) : "null";
    }
    if (t == "StructProperty") {
        int n = FloatStruct(Extra(p));
        if (n) {
            const float* f = reinterpret_cast<const float*>(v);
            std::string s;
            for (int i = 0; i < n; ++i) s += (i ? " " : "") + Num(f[i]);
            return s;
        }
        if (N(Extra(p)) == "Color") {
            char b[32];
            snprintf(b, sizeof b, "%u %u %u %u", v[2], v[1], v[0], v[3]);  // stored B G R A
            return b;
        }
        return "{" + N(Extra(p)) + "}";
    }
    if (t == "ArrayProperty") return "[" + std::to_string(ArrayNum(p, v)) + "]";
    return "-";
}

bool Editable(UObject* p) {
    const std::string t = engine::TypeOf(p);
    if (t == "StructProperty") return FloatStruct(Extra(p)) > 0;
    return t == "FloatProperty" || t == "DoubleProperty" || t == "IntProperty" || t == "Int8Property" ||
           t == "Int16Property" || t == "Int64Property" || t == "UInt16Property" || t == "UInt32Property" ||
           t == "UInt64Property" || t == "ByteProperty" || t == "EnumProperty" || t == "BoolProperty" ||
           t == "NameProperty" || t == "StrProperty";
}

bool Write(UObject* p, uint8_t* v, const std::string& in, std::string* err) {
    std::string text = in;
    while (!text.empty() && text.back() == ' ') text.pop_back();
    while (!text.empty() && text.front() == ' ') text.erase(0, 1);
    const std::string t = engine::TypeOf(p);
    char* end = nullptr;
    auto number = [&](double* d) {
        *d = strtod(text.c_str(), &end);
        if (end == text.c_str() || *end) { *err = "not a number: " + text; return false; }
        return true;
    };
    double d = 0;
    if (t == "FloatProperty") { if (!number(&d)) return false; *reinterpret_cast<float*>(v) = float(d); return true; }
    if (t == "DoubleProperty") { if (!number(&d)) return false; *reinterpret_cast<double*>(v) = d; return true; }
    if (t == "IntProperty") { if (!number(&d)) return false; *reinterpret_cast<int32_t*>(v) = int32_t(d); return true; }
    if (t == "Int8Property") { if (!number(&d)) return false; *reinterpret_cast<int8_t*>(v) = int8_t(d); return true; }
    if (t == "Int16Property") { if (!number(&d)) return false; *reinterpret_cast<int16_t*>(v) = int16_t(d); return true; }
    if (t == "Int64Property") { if (!number(&d)) return false; *reinterpret_cast<int64_t*>(v) = int64_t(d); return true; }
    if (t == "UInt16Property") { if (!number(&d)) return false; *reinterpret_cast<uint16_t*>(v) = uint16_t(d); return true; }
    if (t == "UInt32Property") { if (!number(&d)) return false; *reinterpret_cast<uint32_t*>(v) = uint32_t(d); return true; }
    if (t == "UInt64Property") { if (!number(&d)) return false; *reinterpret_cast<uint64_t*>(v) = uint64_t(d); return true; }
    if (t == "BoolProperty") {
        bool on = text == "1" || text == "true" || text == "on" || text == "yes";
        if (!on && text != "0" && text != "false" && text != "off" && text != "no") { *err = "true or false"; return false; }
        uint8_t& b = v[At<uint8_t>(p, ue4::kBool_ByteOffset)];
        uint8_t mask = At<uint8_t>(p, ue4::kBool_ByteMask);
        b = on ? (b | mask) : (b & ~mask);
        return true;
    }
    if (t == "ByteProperty" || t == "EnumProperty") {
        int64_t x;
        UObject* e = t == "ByteProperty" ? Extra(p) : Extra(p, ue4::kProp_Extra + 8);
        if (!EnumValue(e, text, &x)) { *err = "unknown value: " + text; return false; }
        int size = t == "ByteProperty" ? 1 : (Extra(p) ? At<int32_t>(Extra(p), ue4::kProp_ElementSize) : 1);
        std::memcpy(v, &x, size_t(size));  // little endian: the low bytes
        return true;
    }
    if (t == "NameProperty") { *reinterpret_cast<ue4::FName*>(v) = engine::MakeName(text.c_str()); return true; }
    if (t == "StrProperty") {
        if (text.size() >= 2 && text.front() == '"' && text.back() == '"') text = text.substr(1, text.size() - 2);
        std::wstring w = engine::FromUtf8(text.c_str());
        auto* s = reinterpret_cast<ue4::FString*>(v);
        auto* data = static_cast<ue4::TCHAR*>(engine::Realloc(s->Data, (w.size() + 1) * sizeof(ue4::TCHAR)));
        if (!data) { *err = "out of memory"; return false; }
        std::memcpy(data, w.c_str(), (w.size() + 1) * sizeof(ue4::TCHAR));
        s->Data = data;
        s->Num = s->Max = int32_t(w.size() + 1);
        return true;
    }
    if (t == "StructProperty") {
        int n = FloatStruct(Extra(p));
        float f[4];
        if (!n || !ParseFloats(text, f, n)) { *err = "expected " + std::to_string(n) + " numbers"; return false; }
        std::memcpy(v, f, sizeof(float) * size_t(n));
        return true;
    }
    *err = "cannot edit " + TypeName(p);
    return false;
}

std::string Signature(UObject* fn, bool* noParams) {
    std::string ret = "void", args;
    bool none = true;
    for (UObject* f = Children(fn); f; f = Next(f)) {
        if (!engine::IsProperty(f) || !(Flags(f) & ue4::CPF_Parm)) continue;
        if (Flags(f) & ue4::CPF_ReturnParm) { ret = TypeName(f); continue; }
        none = false;
        if (!args.empty()) args += ", ";
        args += ((Flags(f) & ue4::CPF_OutParm) ? "out " : "") + TypeName(f) + " " + N(f);
    }
    if (noParams) *noParams = none;
    return ret + " " + N(fn) + "(" + args + ")";
}

}  // namespace reflect
