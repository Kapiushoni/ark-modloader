#include "manifest.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <sstream>

#include "json.h"

namespace manifest {

bool Version::operator<(const Version& o) const {
    if (major != o.major) return major < o.major;
    if (minor != o.minor) return minor < o.minor;
    return patch < o.patch;
}
bool Version::operator==(const Version& o) const { return major == o.major && minor == o.minor && patch == o.patch; }
std::string Version::Str() const {
    return std::to_string(major) + "." + std::to_string(minor) + "." + std::to_string(patch);
}

// "1", "1.2", "1.2.3", optional "-pre"/"+build" suffix (ignored when comparing).
bool ParseVersion(const std::string& s, Version* out) {
    Version v;
    int* parts[3] = {&v.major, &v.minor, &v.patch};
    const char* p = s.c_str();
    for (int i = 0; i < 3; ++i) {
        if (*p < '0' || *p > '9') return false;
        char* e;
        long n = strtol(p, &e, 10);
        if (n < 0 || n > 1000000) return false;
        *parts[i] = int(n);
        p = e;
        if (*p != '.') break;
        if (i == 2) return false;
        ++p;
    }
    if (*p && *p != '-' && *p != '+') return false;
    if (out) *out = v;
    return true;
}

namespace {

struct Cmp {
    enum Op { Any, Eq, Ge, Gt, Le, Lt, Caret, Tilde } op = Any;
    Version v;
    int parts = 3;  // how many numbers were written ("^1" vs "^1.2")
};

bool ParseCmp(const std::string& tok, Cmp* c) {
    if (tok == "*" || tok == "x") { c->op = Cmp::Any; return true; }
    size_t n = 0;
    if (tok.compare(0, 2, ">=") == 0) c->op = Cmp::Ge, n = 2;
    else if (tok.compare(0, 2, "<=") == 0) c->op = Cmp::Le, n = 2;
    else if (tok[0] == '>') c->op = Cmp::Gt, n = 1;
    else if (tok[0] == '<') c->op = Cmp::Lt, n = 1;
    else if (tok[0] == '=') c->op = Cmp::Eq, n = 1;
    else if (tok[0] == '^') c->op = Cmp::Caret, n = 1;
    else if (tok[0] == '~') c->op = Cmp::Tilde, n = 1;
    else c->op = Cmp::Eq;
    std::string vs = tok.substr(n);
    c->parts = 1;
    for (char ch : vs) {
        if (ch == '-' || ch == '+') break;
        c->parts += ch == '.';
    }
    return ParseVersion(vs, &c->v);
}

bool Holds(const Cmp& c, const Version& v) {
    const Version& r = c.v;
    switch (c.op) {
    case Cmp::Any: return true;
    case Cmp::Eq:  // "1.2" = any 1.2.x
        if (c.parts == 1) return v.major == r.major;
        if (c.parts == 2) return v.major == r.major && v.minor == r.minor;
        return v == r;
    case Cmp::Ge: return !(v < r);
    case Cmp::Gt: return r < v;
    case Cmp::Le: return !(r < v);
    case Cmp::Lt: return v < r;
    case Cmp::Caret:  // compatible: same first non-zero part
        if (v < r) return false;
        if (r.major > 0 || c.parts == 1) return v.major == r.major;
        if (r.minor > 0 || c.parts == 2) return v.major == 0 && v.minor == r.minor;
        return v == r;
    case Cmp::Tilde:
        if (v < r) return false;
        if (c.parts == 1) return v.major == r.major;
        return v.major == r.major && v.minor == r.minor;
    }
    return false;
}

std::vector<std::string> Tokens(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream in(s);
    for (std::string t; in >> t;) out.push_back(t);
    return out;
}

bool ValidId(const std::string& id) {
    if (id.empty() || id.size() > 64) return false;
    for (char c : id)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.')) return false;
    return true;
}

// Relative path inside the mod folder: no "..", no leading '/', no backslashes.
bool ValidPath(const std::string& p) {
    if (p.empty() || p[0] == '/' || p.find('\\') != std::string::npos) return false;
    size_t i = 0;
    while (i <= p.size()) {
        size_t j = p.find('/', i);
        if (j == std::string::npos) j = p.size();
        std::string part = p.substr(i, j - i);
        if (part.empty() || part == "." || part == "..") return false;
        i = j + 1;
    }
    return true;
}

bool ReadAll(const std::string& path, std::string* out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[4096];
    for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) {
        out->append(buf, n);
        if (out->size() > 256 * 1024) break;  // a manifest is tiny; don't read a mistake
    }
    fclose(f);
    return true;
}

bool StringList(const json::Value& v, const char* key, std::vector<std::string>* out, std::string* err) {
    if (v.IsNull()) return true;
    if (v.IsString()) { out->push_back(v.str); return true; }
    if (!v.IsArray()) { *err = std::string("\"") + key + "\" must be a list of strings"; return false; }
    for (auto& e : v.arr) {
        if (!e.IsString()) { *err = std::string("\"") + key + "\" must be a list of strings"; return false; }
        out->push_back(e.str);
    }
    return true;
}

bool Deps(const json::Value& v, const char* key, bool optional, Manifest* m, std::string* err) {
    if (v.IsNull()) return true;
    if (!v.IsObject()) { *err = std::string("\"") + key + "\" must be an object {\"mod-id\": \"version range\"}"; return false; }
    for (auto& [id, range] : v.obj) {
        if (!ValidId(id)) { *err = std::string("\"") + key + "\": bad mod id \"" + id + "\""; return false; }
        if (!range.IsString()) { *err = std::string("\"") + key + "\": the version of \"" + id + "\" must be a string"; return false; }
        std::string e;
        if (!ParseRange(range.str, &e)) { *err = std::string("\"") + key + "\": \"" + id + "\": " + e; return false; }
        m->deps.push_back({id, range.str, optional});
    }
    return true;
}

}  // namespace

bool ParseRange(const std::string& s, std::string* err) {
    auto toks = Tokens(s);
    if (toks.empty()) { if (err) *err = "empty version range"; return false; }
    for (auto& t : toks) {
        Cmp c;
        if (!ParseCmp(t, &c)) { if (err) *err = "bad version range \"" + s + "\""; return false; }
    }
    return true;
}

bool Satisfies(const Version& v, const std::string& range) {
    auto toks = Tokens(range);
    for (auto& t : toks) {
        Cmp c;
        if (!ParseCmp(t, &c) || !Holds(c, v)) return false;
    }
    return true;
}

bool Load(const std::string& dir, Manifest* out, std::string* err) {
    std::string text;
    if (!ReadAll(dir + "/mod.json", &text)) { *err = "cannot read mod.json"; return false; }
    json::Value root;
    std::string perr;
    if (!json::Parse(text, &root, &perr)) { *err = "mod.json: " + perr; return false; }
    if (!root.IsObject()) { *err = "mod.json must be a JSON object { ... }"; return false; }

    static const std::set<std::string> kKnown = {
        "id", "name", "version", "description", "authors", "loader", "dependencies",
        "optional_dependencies", "load_after", "load_before", "native", "scripts", "paks", "icon", "$schema"};
    Manifest m;
    for (auto& kv : root.obj)
        if (!kKnown.count(kv.first)) m.warnings.push_back("unknown key \"" + kv.first + "\" ignored");

    auto str = [&](const char* key, std::string* dst, bool required) {
        const json::Value& v = root[key];
        if (v.IsNull()) {
            if (required) *err = std::string("mod.json: \"") + key + "\" is required";
            return !required;
        }
        if (!v.IsString()) { *err = std::string("mod.json: \"") + key + "\" must be a string"; return false; }
        *dst = v.str;
        return true;
    };
    if (!str("id", &m.id, true) || !str("version", &m.version, true) || !str("name", &m.name, false) ||
        !str("description", &m.description, false) || !str("loader", &m.loader, false) ||
        !str("scripts", &m.script, false) || !str("icon", &m.icon, false))
        return false;
    if (!ValidId(m.id)) { *err = "mod.json: \"id\" must be 1-64 characters of a-z 0-9 . _ -"; return false; }
    if (!ParseVersion(m.version, &m.ver)) { *err = "mod.json: \"version\" must look like 1.0.0"; return false; }
    if (m.name.empty()) m.name = m.id;
    if (!m.loader.empty() && !ParseRange(m.loader, err)) { *err = "mod.json: \"loader\": " + *err; return false; }

    std::string e;
    if (!StringList(root["authors"], "authors", &m.authors, &e) ||
        !StringList(root["load_after"], "load_after", &m.loadAfter, &e) ||
        !StringList(root["load_before"], "load_before", &m.loadBefore, &e) ||
        !StringList(root["native"], "native", &m.native, &e) ||
        !Deps(root["dependencies"], "dependencies", false, &m, &e) ||
        !Deps(root["optional_dependencies"], "optional_dependencies", true, &m, &e)) {
        *err = "mod.json: " + e;
        return false;
    }
    for (auto& d : m.deps)
        if (d.id == m.id) { *err = "mod.json: a mod cannot depend on itself"; return false; }

    const json::Value& paks = root["paks"];
    if (!paks.IsNull() && !paks.IsArray()) { *err = "mod.json: \"paks\" must be a list"; return false; }
    for (auto& p : paks.arr) {
        Pak pk;
        if (p.IsString()) {
            pk.file = p.str;
        } else if (p.IsObject()) {
            if (!p["file"].IsString()) { *err = "mod.json: each pak needs \"file\""; return false; }
            pk.file = p["file"].str;
            if (p["order"].IsNumber()) pk.order = int(p["order"].num);
            else if (!p["order"].IsNull()) { *err = "mod.json: pak \"order\" must be a number"; return false; }
            if (p["mount"].IsString()) pk.mount = p["mount"].str;
            else if (!p["mount"].IsNull()) { *err = "mod.json: pak \"mount\" must be a string"; return false; }
        } else {
            *err = "mod.json: \"paks\" entries must be \"file.pak\" or {\"file\": ...}";
            return false;
        }
        m.paks.push_back(pk);
    }

    std::vector<std::string*> paths;
    for (auto& n : m.native) paths.push_back(&n);
    for (auto& p : m.paks) paths.push_back(&p.file);
    if (!m.script.empty()) paths.push_back(&m.script);
    if (!m.icon.empty()) paths.push_back(&m.icon);
    for (std::string* p : paths)
        if (!ValidPath(*p)) { *err = "mod.json: \"" + *p + "\" must be a path inside the mod folder (like lib/x.so)"; return false; }
    if (!m.script.empty()) {
        size_t dot = m.script.rfind('.');
        std::string ext = dot == std::string::npos ? "" : m.script.substr(dot);
        if (ext != ".as") { *err = "mod.json: \"scripts\" must point to an .as file (AngelScript)"; return false; }
    }
    if (m.native.empty() && m.script.empty() && m.paks.empty())
        m.warnings.push_back("nothing to load (no \"native\", \"scripts\" or \"paks\")");
    *out = std::move(m);
    return true;
}

}  // namespace manifest
