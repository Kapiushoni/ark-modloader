#include "json.h"

#include <cstdlib>
#include <cstring>

namespace json {
namespace {

struct Parser {
    const char* p;
    const char* begin;
    const char* end;
    std::string err;
    int depth = 0;

    bool Fail(const char* msg) {
        if (err.empty()) {
            int line = 1, col = 1;
            for (const char* q = begin; q < p && q < end; ++q) {
                if (*q == '\n') ++line, col = 1;
                else ++col;
            }
            err = "line " + std::to_string(line) + ", column " + std::to_string(col) + ": " + msg;
        }
        return false;
    }

    void Ws() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
    }

    bool Lit(const char* s) {
        size_t n = strlen(s);
        if (size_t(end - p) < n || memcmp(p, s, n) != 0) return false;
        p += n;
        return true;
    }

    static void Utf8(std::string& o, unsigned cp) {
        if (cp < 0x80) o += char(cp);
        else if (cp < 0x800) o += char(0xC0 | cp >> 6), o += char(0x80 | (cp & 0x3F));
        else if (cp < 0x10000) o += char(0xE0 | cp >> 12), o += char(0x80 | (cp >> 6 & 0x3F)), o += char(0x80 | (cp & 0x3F));
        else o += char(0xF0 | cp >> 18), o += char(0x80 | (cp >> 12 & 0x3F)), o += char(0x80 | (cp >> 6 & 0x3F)), o += char(0x80 | (cp & 0x3F));
    }

    bool Hex4(unsigned* out) {
        if (end - p < 4) return Fail("bad \\u escape");
        unsigned v = 0;
        for (int i = 0; i < 4; ++i, ++p) {
            char c = *p;
            v <<= 4;
            if (c >= '0' && c <= '9') v |= c - '0';
            else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
            else return Fail("bad \\u escape");
        }
        *out = v;
        return true;
    }

    bool Str(std::string* o) {
        ++p;  // opening quote
        while (true) {
            if (p >= end) return Fail("unterminated string");
            char c = *p++;
            if (c == '"') return true;
            if (static_cast<unsigned char>(c) < 0x20) { --p; return Fail("control character in string"); }
            if (c != '\\') { *o += c; continue; }
            if (p >= end) return Fail("unterminated string");
            switch (char e = *p++) {
            case '"': *o += '"'; break;
            case '\\': *o += '\\'; break;
            case '/': *o += '/'; break;
            case 'b': *o += '\b'; break;
            case 'f': *o += '\f'; break;
            case 'n': *o += '\n'; break;
            case 'r': *o += '\r'; break;
            case 't': *o += '\t'; break;
            case 'u': {
                unsigned cp;
                if (!Hex4(&cp)) return false;
                if (cp >= 0xD800 && cp < 0xDC00 && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                    p += 2;
                    unsigned lo;
                    if (!Hex4(&lo)) return false;
                    if (lo >= 0xDC00 && lo < 0xE000) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                }
                Utf8(*o, cp);
                break;
            }
            default: (void)e; --p; return Fail("bad escape in string");
            }
        }
    }

    bool Val(Value* v) {
        if (++depth > 64) return Fail("nested too deeply");
        Ws();
        if (p >= end) return Fail("unexpected end of file");
        bool ok;
        switch (*p) {
        case '{': ok = Obj(v); break;
        case '[': ok = Arr(v); break;
        case '"': v->type = Value::String; ok = Str(&v->str); break;
        case 't': v->type = Value::Bool; v->b = true; ok = Lit("true") || Fail("unexpected token"); break;
        case 'f': v->type = Value::Bool; ok = Lit("false") || Fail("unexpected token"); break;
        case 'n': ok = Lit("null") || Fail("unexpected token"); break;
        default: {
            if (*p != '-' && (*p < '0' || *p > '9')) { ok = Fail("unexpected character"); break; }
            std::string num;
            while (p < end && strchr("+-0123456789.eE", *p)) num += *p++;
            char* e;
            v->type = Value::Number;
            v->num = strtod(num.c_str(), &e);
            ok = *e == 0 || Fail("bad number");
        }
        }
        --depth;
        return ok;
    }

    bool Arr(Value* v) {
        v->type = Value::Array;
        ++p;
        Ws();
        if (p < end && *p == ']') { ++p; return true; }
        while (true) {
            v->arr.emplace_back();
            if (!Val(&v->arr.back())) return false;
            Ws();
            if (p < end && *p == ',') { ++p; continue; }
            if (p < end && *p == ']') { ++p; return true; }
            return Fail("expected ',' or ']'");
        }
    }

    bool Obj(Value* v) {
        v->type = Value::Object;
        ++p;
        Ws();
        if (p < end && *p == '}') { ++p; return true; }
        while (true) {
            Ws();
            if (p >= end || *p != '"') return Fail("expected a \"key\"");
            std::string key;
            if (!Str(&key)) return false;
            Ws();
            if (p >= end || *p != ':') return Fail("expected ':'");
            ++p;
            Value child;
            if (!Val(&child)) return false;
            for (auto& kv : v->obj)
                if (kv.first == key) return Fail(("duplicate key \"" + key + "\"").c_str());
            v->obj.emplace_back(std::move(key), std::move(child));
            Ws();
            if (p < end && *p == ',') { ++p; continue; }
            if (p < end && *p == '}') { ++p; return true; }
            return Fail("expected ',' or '}'");
        }
    }
};

}  // namespace

const Value& Value::operator[](const char* key) const {
    static const Value kNull;
    if (type != Object) return kNull;
    for (auto& kv : obj)
        if (kv.first == key) return kv.second;
    return kNull;
}

bool Parse(const std::string& text, Value* out, std::string* err) {
    Parser ps{text.data(), text.data(), text.data() + text.size()};
    if (text.size() >= 3 && memcmp(text.data(), "\xEF\xBB\xBF", 3) == 0) ps.p += 3;  // UTF-8 BOM (Notepad)
    *out = Value();
    bool ok = ps.Val(out);
    if (ok) {
        ps.Ws();
        if (ps.p != ps.end) ok = ps.Fail("unexpected text after the end");
    }
    if (!ok && err) *err = ps.err;
    return ok;
}

}  // namespace json
