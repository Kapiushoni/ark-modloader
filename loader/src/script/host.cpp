#include "../crash.h"
#include "internal.h"

#include <time.h>

#include <cctype>
#include <cstdio>
#include <cstring>
#include <map>

#include "../dispatch.h"
#include "../engine.h"
#include "../log.h"
#include "scriptarray/scriptarray.h"
#include "scriptbuilder/scriptbuilder.h"
#include "scriptdictionary/scriptdictionary.h"
#include "scriptmath/scriptmath.h"
#include "scriptstdstring/scriptstdstring.h"

extern int asSoftConfigErrors;  // as_scriptengine.cpp (ArkModLoader change)

namespace script {
namespace {

asIScriptEngine* gEngine = nullptr;
int gBusy = 0;                      // nesting depth of script execution
std::string* gMessages = nullptr;   // collects compiler messages during a build
constexpr double kTimeout = 5.0;    // seconds a single call may run before it is aborted

void MessageCallback(const asSMessageInfo* msg, void*) {
    const char* kind = msg->type == asMSGTYPE_ERROR ? "error" : msg->type == asMSGTYPE_WARNING ? "warning" : "info";
    char line[1024];
    snprintf(line, sizeof line, "%s:%d:%d: %s: %s", msg->section && *msg->section ? msg->section : "?", msg->row, msg->col,
             kind, msg->message);
    if (gMessages) {
        *gMessages += line;
        *gMessages += '\n';
    } else {
        LOG("script: %s", line);
    }
}

// The section names are full paths; show them relative to the mod folder.
std::string Short(const Script* s, const char* section) {
    std::string p = section ? section : "?";
    if (s && p.compare(0, s->host.modDir.size() + 1, s->host.modDir + "/") == 0) return p.substr(s->host.modDir.size() + 1);
    return p;
}

std::string Shorten(const Script* s, std::string text) {
    if (!s) return text;
    std::string prefix = s->host.modDir + "/";
    for (size_t i; (i = text.find(prefix)) != std::string::npos;) text.erase(i, prefix.size());
    return text;
}

struct CallState {
    double start;
    bool timedOut;
};

void LineCallback(asIScriptContext* ctx, CallState* st) {
    if (Now() - st->start > kTimeout) {
        st->timedOut = true;
        ctx->Abort();
    }
}

void ReportError(Script* s, asIScriptContext* ctx, const char* what) {
    ++s->errors;
    double now = Now();
    if (now - s->lastErrorLog < 1.0) { ++s->suppressed; return; }  // a failing OnTick must not flood the log
    s->lastErrorLog = now;
    std::string where;
    for (asUINT i = 0; i < ctx->GetCallstackSize(); ++i) {
        asIScriptFunction* f = ctx->GetFunction(i);
        const char* section = nullptr;
        int col = 0;
        int line = ctx->GetLineNumber(i, &col, &section);
        if (!f) continue;
        char buf[512];
        snprintf(buf, sizeof buf, "\n\tat %s (%s:%d:%d)", f->GetDeclaration(true, true), Short(s, section).c_str(), line, col);
        where += buf;
    }
    LOGE("script %s: %s%s%s", s->host.modId.c_str(), what, where.c_str(),
         s->suppressed ? (" (+" + std::to_string(s->suppressed) + " more errors)").c_str() : "");
    s->suppressed = 0;
}

// --------------------------------------------------------------- source scan
// Identifiers used by the script files: the game types and members they name get registered.
void Tokens(const std::string& text, std::set<std::string>* out) {
    size_t i = 0, n = text.size();
    while (i < n) {
        char c = text[i];
        if (c == '/' && i + 1 < n && text[i + 1] == '/') { while (i < n && text[i] != '\n') ++i; continue; }
        if (c == '/' && i + 1 < n && text[i + 1] == '*') {
            size_t e = text.find("*/", i + 2);
            i = e == std::string::npos ? n : e + 2;
            continue;
        }
        if (c == '"' || c == '\'') {  // skip strings (heredoc """ handled as two empty + content strings: fine)
            char q = c;
            for (++i; i < n && text[i] != q; ++i) if (text[i] == '\\') ++i;
            ++i;
            continue;
        }
        if (isalpha(static_cast<unsigned char>(c)) || c == '_') {
            size_t b = i;
            while (i < n && (isalnum(static_cast<unsigned char>(text[i])) || text[i] == '_')) ++i;
            out->insert(text.substr(b, i - b));
            continue;
        }
        ++i;
    }
}

bool ReadText(const std::string& path, std::string* out) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[16384];
    for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) out->append(buf, n);
    fclose(f);
    return true;
}

// Resolves an #include relative to the including file; must stay inside the mod folder.
bool ResolveInclude(const std::string& modDir, const std::string& from, const std::string& inc, std::string* out) {
    if (inc.empty() || inc[0] == '/' || inc.find('\\') != std::string::npos) return false;
    std::string base = from.substr(0, from.rfind('/'));
    std::vector<std::string> parts;
    std::string full = base + "/" + inc;
    size_t i = 0;
    while (i <= full.size()) {
        size_t j = full.find('/', i);
        if (j == std::string::npos) j = full.size();
        std::string p = full.substr(i, j - i);
        if (p == "..") { if (parts.empty()) return false; parts.pop_back(); }
        else if (!p.empty() && p != ".") parts.push_back(p);
        i = j + 1;
    }
    std::string r;
    for (auto& p : parts) r += "/" + p;
    if (r.compare(0, modDir.size() + 1, modDir + "/") != 0) return false;
    *out = r;
    return true;
}

void ScanFiles(const std::string& modDir, const std::string& path, std::set<std::string>* seen, std::set<std::string>* tokens) {
    if (!seen->insert(path).second || seen->size() > 256) return;
    std::string text;
    if (!ReadText(path, &text)) return;
    Tokens(text, tokens);
    for (size_t pos = 0; (pos = text.find("#include", pos)) != std::string::npos; pos += 8) {
        size_t q1 = text.find('"', pos), nl = text.find('\n', pos);
        if (q1 == std::string::npos || (nl != std::string::npos && q1 > nl)) continue;
        size_t q2 = text.find('"', q1 + 1);
        if (q2 == std::string::npos) continue;
        std::string inc;
        if (ResolveInclude(modDir, path, text.substr(q1 + 1, q2 - q1 - 1), &inc)) ScanFiles(modDir, inc, seen, tokens);
    }
}

int IncludeCallback(const char* include, const char* from, CScriptBuilder* builder, void* user) {
    auto* s = static_cast<Script*>(user);
    std::string path;
    if (!ResolveInclude(s->host.modDir, from, include, &path)) {
        builder->GetEngine()->WriteMessage(from, 0, 0, asMSGTYPE_ERROR,
                                           ("#include \"" + std::string(include) + "\": must be a file inside the mod folder").c_str());
        return -1;
    }
    return builder->AddSectionFromFile(path.c_str());
}

// #pragma native "<declaration>" "<mangled symbol>"
// Binds an engine function by its symbol so scripts call it directly (native calling convention):
//   #pragma native "bool AActor::IsHidden()" "_ZNK6AActor8IsHiddenEv"      -> method (this = object)
//   #pragma native "int64 Engine::FrameCounter()" "..."                    -> function in namespace Engine
//   #pragma native "float FMath_Sqrt(float)" "..."                         -> global function
// Arguments and results: numbers, bool, handles (UObject@ ...), references (const FVector &in),
// FString / FText results. Structs by value are not supported by the native call bridge.
int PragmaCallback(const std::string& text, CScriptBuilder& builder, void* user) {
    auto* s = static_cast<Script*>(user);
    asIScriptEngine* e = builder.GetEngine();
    auto fail = [&](const std::string& msg) {
        e->WriteMessage(s->host.modId.c_str(), 0, 0, asMSGTYPE_ERROR, ("#pragma native: " + msg).c_str());
        return -1;
    };
    std::vector<std::string> q;  // quoted strings
    for (size_t i = 0; (i = text.find('"', i)) != std::string::npos;) {
        size_t j = text.find('"', i + 1);
        if (j == std::string::npos) break;
        q.push_back(text.substr(i + 1, j - i - 1));
        i = j + 1;
    }
    std::string head = text.substr(0, text.find('"'));
    while (!head.empty() && isspace(static_cast<unsigned char>(head.back()))) head.pop_back();
    while (!head.empty() && isspace(static_cast<unsigned char>(head[0]))) head.erase(0, 1);
    if (head != "native") return fail("unknown #pragma \"" + head + "\" (only \"native\" is supported)");
    if (q.size() != 2) return fail("expected #pragma native \"declaration\" \"symbol\"");
    std::string decl = q[0], sym = q[1];
    void* addr = engine::Sym(sym.c_str());
    if (!addr) return fail("symbol not found: " + sym);
    std::set<std::string> toks;
    Tokens(decl, &toks);
    PrepareUe(toks);
    // Split "ret Qual::Name(args)" into the qualifier and the declaration without it.
    size_t paren = decl.find('(');
    if (paren == std::string::npos) return fail("not a function declaration: " + decl);
    size_t nameStart = decl.find_last_of(" 	&@", paren - 1);
    nameStart = nameStart == std::string::npos ? 0 : nameStart + 1;
    std::string qualified = decl.substr(nameStart, paren - nameStart), qual, plain = decl;
    size_t sep = qualified.rfind("::");
    if (sep != std::string::npos) {
        qual = qualified.substr(0, sep);
        plain = decl.substr(0, nameStart) + qualified.substr(sep + 2) + decl.substr(paren);
    }
    asSFuncPtr fp = asFunctionPtr(reinterpret_cast<asFUNCTION_t>(addr));
    ++asSoftConfigErrors;
    int r;
    if (!qual.empty() && IsUeType(qual)) {
        asITypeInfo* ti = e->GetTypeInfoByName(qual.c_str());
        if (ti && ti->GetMethodByDecl(plain.c_str())) r = asALREADY_REGISTERED;
        else r = e->RegisterObjectMethod(qual.c_str(), plain.c_str(), fp, asCALL_CDECL_OBJFIRST);
    } else {
        e->SetDefaultNamespace(qual.c_str());
        if (e->GetGlobalFunctionByDecl(plain.c_str())) r = asALREADY_REGISTERED;
        else r = e->RegisterGlobalFunction(plain.c_str(), fp, asCALL_CDECL);
        e->SetDefaultNamespace("");
    }
    --asSoftConfigErrors;
    if (r == asALREADY_REGISTERED) return 0;  // another mod (or an earlier load) bound it
    if (r < 0) return fail("cannot bind \"" + decl + "\" (" + std::to_string(r) + ")");
    return 0;
}

void TickTramp(void* u) {
    auto* s = static_cast<Script*>(u);
    if (s->dead) return;
    RunTimers(s);
    if (s->onTick && !s->dead) {
        double now = Now();
        float dt = s->lastTick > 0 ? float(now - s->lastTick) : 0.f;
        s->lastTick = now;
        Call(s, s->onTick, [dt](asIScriptContext* c) { c->SetArgFloat(0, dt); });
    }
}

}  // namespace

double Now() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

Callback::~Callback() {
    if (fn) fn->Release();
}

Script* Current() {
    asIScriptContext* ctx = asGetActiveContext();
    if (!ctx) return nullptr;
    for (asUINT i = 0; i < ctx->GetCallstackSize(); ++i) {
        asIScriptFunction* f = ctx->GetFunction(i);
        if (f && f->GetModule()) return static_cast<Script*>(f->GetModule()->GetUserData());
    }
    return nullptr;
}

void Throw(const std::string& msg) {
    if (asIScriptContext* ctx = asGetActiveContext()) ctx->SetException(msg.c_str());
}

void Check(int r, const char* what, const std::string& decl) {
    if (r < 0) LOGE("script: %s(\"%s\") failed: %d", what, decl.c_str(), r);
}

Callback* Keep(Script* s, asIScriptFunction* fn) {
    if (!s || !fn) return nullptr;
    fn->AddRef();
    s->callbacks.push_back(std::make_unique<Callback>());
    Callback* c = s->callbacks.back().get();
    c->s = s;
    c->fn = fn;
    return c;
}

bool Call(Script* s, asIScriptFunction* fn, const std::function<void(asIScriptContext*)>& args,
          const std::function<void(asIScriptContext*)>& ret) {
    if (!s || s->dead || !fn || !gEngine) return false;
    if (!dispatch::OnGameThread()) return false;  // scripts only ever run on the game thread
    asIScriptContext* ctx = gEngine->RequestContext();
    if (!ctx) return false;
    CallState st{Now(), false};
    bool outer = gBusy == 0;
    if (outer) ctx->SetLineCallback(asFUNCTION(LineCallback), &st, asCALL_CDECL);
    bool ok = ctx->Prepare(fn) >= 0;
    if (ok && args) args(ctx);
    ++gBusy;
    crash::EnterScript(s->host.modId.c_str());  // a crash in an engine call it makes is blamed on it
    int r = ok ? ctx->Execute() : asERROR;
    crash::LeaveScript();
    --gBusy;
    if (r == asEXECUTION_FINISHED) {
        if (ret) ret(ctx);
    } else if (r == asEXECUTION_EXCEPTION) {
        ReportError(s, ctx, (std::string("exception: ") + ctx->GetExceptionString()).c_str());
    } else if (r == asEXECUTION_ABORTED) {
        ReportError(s, ctx, st.timedOut ? "aborted: ran longer than 5 s (endless loop?)" : "aborted");
    } else {
        ReportError(s, ctx, ("could not run " + std::string(fn->GetDeclaration())).c_str());
    }
    if (outer) ctx->ClearLineCallback();
    gEngine->ReturnContext(ctx);
    return r == asEXECUTION_FINISHED;
}

bool Init() {
    if (gEngine) return true;
    gEngine = asCreateScriptEngine();
    if (!gEngine) { LOGE("script: cannot create the AngelScript engine"); return false; }
    gEngine->SetMessageCallback(asFUNCTION(MessageCallback), nullptr, asCALL_CDECL);
    gEngine->SetEngineProperty(asEP_ALLOW_UNSAFE_REFERENCES, true);  // refs into game memory (struct fields)
    gEngine->SetEngineProperty(asEP_USE_CHARACTER_LITERALS, true);
    gEngine->SetEngineProperty(asEP_DISALLOW_EMPTY_LIST_ELEMENTS, true);
    RegisterStdString(gEngine);
    RegisterScriptArray(gEngine, true);  // array<T> and T[]
    RegisterStdStringUtils(gEngine);
    RegisterScriptDictionary(gEngine);
    RegisterScriptMath(gEngine);
    RegisterUeCore(gEngine);
    RegisterApi(gEngine);
    LOG("script: AngelScript %s ready (%s)", ANGELSCRIPT_VERSION_STRING, asGetLibraryOptions());
    return true;
}

asIScriptEngine* Engine() { return gEngine; }

Script* Load(const std::string& entryPath, Host host, std::string* err) {
    if (!gEngine && !Init()) { *err = "script engine unavailable"; return nullptr; }
    auto* s = new Script();
    s->host = std::move(host);

    std::set<std::string> files, tokens;
    ScanFiles(s->host.modDir, entryPath, &files, &tokens);
    if (files.empty()) { *err = "cannot read " + entryPath; delete s; return nullptr; }
    PrepareUe(tokens);

    std::string messages;
    gMessages = &messages;
    CScriptBuilder builder;
    builder.SetIncludeCallback(IncludeCallback, s);
    builder.SetPragmaCallback(PragmaCallback, s);
    int r = builder.StartNewModule(gEngine, s->host.modId.c_str());
    // Global variable initializers run during the build: they must already know their script.
    if (r >= 0) gEngine->GetModule(s->host.modId.c_str())->SetUserData(s);
    if (r >= 0) r = builder.AddSectionFromFile(entryPath.c_str());
    if (r >= 0) r = builder.BuildModule();
    gMessages = nullptr;
    asIScriptModule* mod = gEngine->GetModule(s->host.modId.c_str());
    if (r < 0) {
        *err = "compile errors:\n" + Shorten(s, messages);
        if (mod) mod->Discard();
        delete s;
        return nullptr;
    }
    if (!messages.empty()) LOG("script %s: %s", s->host.modId.c_str(), Shorten(s, messages).c_str());
    s->module = mod;
    mod->SetUserData(s);
    if (mod->GetImportedFunctionCount() > 0) {
        r = mod->BindAllImportedFunctions();
        if (r < 0) {
            std::string missing;
            for (asUINT i = 0; i < mod->GetImportedFunctionCount(); ++i)
                missing += std::string("\n\t") + mod->GetImportedFunctionDeclaration(i) + " from \"" +
                           mod->GetImportedFunctionSourceModule(i) + "\"";
            *err = "imported functions could not be bound (is the mod they come from loaded and a dependency?):" + missing;
            mod->Discard();
            delete s;
            return nullptr;
        }
    }
    s->onTick = mod->GetFunctionByDecl("void OnTick(float)");
    if (asIScriptFunction* onLoad = mod->GetFunctionByDecl("void OnLoad()")) {
        if (!Call(s, onLoad, nullptr)) {
            *err = "OnLoad() failed (see the error above)";
            s->dead = true;
            dispatch::RemoveOwner(s);
            DropScript(s);
            s->callbacks.clear();
            mod->Discard();
            return nullptr;  // the shell stays allocated, like after Unload()
        }
    }
    dispatch::AddTick(TickTramp, s, s);
    return s;
}

void Unload(Script* s) {
    if (!s || s->dead) return;
    if (asIScriptFunction* f = s->module ? s->module->GetFunctionByDecl("void OnUnload()") : nullptr) Call(s, f, nullptr);
    s->dead = true;
    dispatch::RemoveOwner(s);
    DropScript(s);
    s->timers.clear();
    s->callbacks.clear();
    if (s->module) s->module->Discard();
    s->module = nullptr;
    gEngine->GarbageCollect();
    // The Script shell is kept (never deleted): a late callback may still hold its address and
    // checks `dead` first.
}

int ErrorCount(const Script* s) { return s ? s->errors : 0; }

bool WritePredefined(const std::string& dir) {
    if (!Init()) return false;
    std::string text = Predefined();
    FILE* f = fopen((dir + "/as.predefined").c_str(), "wb");
    if (!f) return false;
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
    LOG("script: wrote %s/as.predefined (%zu KB)", dir.c_str(), text.size() / 1024);
    return true;
}

const void* CurrentOwner() { return Current(); }

int CallExternal(void* fn, void (*args)(void* ctx, void* user), void (*ret)(void* ctx, void* user), void* user) {
    auto* f = static_cast<asIScriptFunction*>(fn);
    asIScriptModule* m = f ? f->GetModule() : nullptr;
    if (!m && f && f->GetDelegateFunction()) m = f->GetDelegateFunction()->GetModule();
    Script* s = m ? static_cast<Script*>(m->GetUserData()) : nullptr;
    if (!s || s->dead) return 0;
    return Call(s, f, [&](asIScriptContext* c) { if (args) args(c, user); },
                [&](asIScriptContext* c) { if (ret) ret(c, user); }) ? 1 : 0;
}

bool AnyBusy() { return gBusy > 0; }

}  // namespace script
