#include "crash.h"

#include <android/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <link.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/ucontext.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "dispatch.h"
#include "engine.h"
#include "log.h"

namespace crash {
namespace {

// ------------------------------------------------------------------ state
std::string gDir;          // ArkMods/crashes
std::string gBlamed;       // previous run's verdict
std::string gLastReport;
bool gSafeMode = false;
bool gBlamedTwice = false;
double gStart = 0;         // CLOCK_MONOTONIC at process start

char gDirC[512];           // gDir for the handler (no std::string there)

// Address ranges of every loaded library: named in backtraces, mod libraries blamed.
struct Module {
    uintptr_t start, end;
    char name[64];
    char mod[64];          // "" = not a mod library
};
constexpr int kMaxModules = 768;
Module gModules[kMaxModules];
std::atomic<int> gModuleCount{0};

// Script being run on the game thread (innermost), for crashes inside engine calls it made.
constexpr int kMaxDepth = 16;
const char* gScriptStack[kMaxDepth];
std::atomic<int> gScriptDepth{0};

constexpr int kSignals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT, SIGTRAP};
struct sigaction gOld[32];
std::atomic<int> gInHandler{0};

double Now() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec * 1e-9;
}

std::string ReadFile(const std::string& path) {
    std::string out;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        char buf[1024];
        for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) out.append(buf, n);
        fclose(f);
    }
    return out;
}

std::string Field(const std::string& text, const std::string& key) {  // "key=value" lines
    size_t p = text.find(key + "=");
    if (p == std::string::npos) return "";
    size_t e = text.find('\n', p);
    return text.substr(p + key.size() + 1, e == std::string::npos ? std::string::npos : e - p - key.size() - 1);
}

void Copy(char* dst, size_t n, const char* src) {
    size_t i = 0;
    for (; src && src[i] && i + 1 < n; ++i) dst[i] = src[i];
    dst[i] = 0;
}

void AddRange(uintptr_t start, uintptr_t end, const char* path, const char* mod) {
    int i = gModuleCount.load();
    for (int k = 0; k < i; ++k)  // already known (a mod library that was registered before)
        if (gModules[k].start == start) {
            if (mod && *mod) Copy(gModules[k].mod, sizeof gModules[k].mod, mod);
            return;
        }
    if (i >= kMaxModules) return;
    Module& m = gModules[i];
    m.start = start;
    m.end = end;
    const char* slash = path ? strrchr(path, '/') : nullptr;
    Copy(m.name, sizeof m.name, slash ? slash + 1 : path ? path : "?");
    Copy(m.mod, sizeof m.mod, mod ? mod : "");
    gModuleCount.store(i + 1);
}

// Range of the library loaded at `base` (or every library when base is null).
struct RangeQuery { uintptr_t base; const char* mod; bool found; };
int OnPhdr(dl_phdr_info* info, size_t, void* data) {
    auto* q = static_cast<RangeQuery*>(data);
    if (!info->dlpi_phdr || !info->dlpi_phnum) return 0;
    uintptr_t lo = UINTPTR_MAX, hi = 0;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        const auto& ph = info->dlpi_phdr[i];
        if (ph.p_type != PT_LOAD) continue;
        uintptr_t a = info->dlpi_addr + ph.p_vaddr;
        if (a < lo) lo = a;
        if (a + ph.p_memsz > hi) hi = a + ph.p_memsz;
    }
    if (hi <= lo) return 0;
    if (q->base && lo != q->base && info->dlpi_addr != q->base) return 0;
    AddRange(lo, hi, info->dlpi_name, q->mod);
    q->found = true;
    return q->base ? 1 : 0;
}

const Module* Find(uintptr_t pc) {
    int n = gModuleCount.load();
    for (int i = 0; i < n; ++i)
        if (pc >= gModules[i].start && pc < gModules[i].end) return &gModules[i];
    return nullptr;
}

// ------------------------------------------------------------------ async-signal-safe text
template <size_t N>
struct OutT {
    char buf[N];
    size_t n = 0;
    void S(const char* s) { while (s && *s && n + 1 < sizeof buf) buf[n++] = *s++; }
    void C(char c) { if (n + 1 < sizeof buf) buf[n++] = c; }
    void Hex(uint64_t v, int width = 0) {
        char t[17];
        int i = 16;
        t[i] = 0;
        do { t[--i] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v || 16 - i < width);
        S("0x");
        S(t + i);
    }
    void Dec(int64_t v) {
        char t[24];
        int i = 23;
        t[i] = 0;
        bool neg = v < 0;
        uint64_t u = neg ? uint64_t(-v) : uint64_t(v);
        do { t[--i] = char('0' + u % 10); u /= 10; } while (u);
        if (neg) t[--i] = '-';
        S(t + i);
    }
    void Addr(uintptr_t a) {  // 0x... libfoo.so+0x123 [mod id]
        Hex(a);
        if (const Module* m = Find(a)) {
            C(' ');
            S(m->name);
            S("+");
            Hex(a - m->start);
            if (m->mod[0]) { S(" [mod "); S(m->mod); S("]"); }
        }
    }
};
using Out = OutT<24 * 1024>;  // the report
using Small = OutT<640>;      // names, paths, one-line messages
Out gOut;  // static: the crashing thread's stack may be nearly full

const char* SigName(int sig) {
    switch (sig) {
        case SIGSEGV: return "SIGSEGV (bad memory access)";
        case SIGBUS: return "SIGBUS (bad memory access)";
        case SIGILL: return "SIGILL (illegal instruction)";
        case SIGFPE: return "SIGFPE (arithmetic error)";
        case SIGABRT: return "SIGABRT (abort)";
        case SIGTRAP: return "SIGTRAP (trap / failed check)";
    }
    return "signal";
}

void WriteFile(const char* path, const char* data, size_t n) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0660);
    if (fd < 0) return;
    while (n > 0) {
        ssize_t w = write(fd, data, n);
        if (w <= 0) break;
        data += w;
        n -= size_t(w);
    }
    close(fd);
}

void Report(int sig, siginfo_t* info, void* ucv) {
    auto* uc = static_cast<ucontext_t*>(ucv);
    const auto& mc = uc->uc_mcontext;
    uintptr_t pc = mc.pc, lr = mc.regs[30], fp = mc.regs[29], sp = mc.sp;
    time_t now = time(nullptr);
    double uptime = Now() - gStart;
    pid_t tid = pid_t(syscall(SYS_gettid));

    // Backtrace: pc, lr, then the frame-pointer chain (frame record = {previous fp, return address}).
    uintptr_t frames[40];
    int nf = 0;
    frames[nf++] = pc;
    if (lr) frames[nf++] = lr;
    for (uintptr_t f = fp; nf < 40 && f && (f & 7) == 0 && f >= sp && f < sp + (16u << 20);) {
        auto* rec = reinterpret_cast<const uintptr_t*>(f);
        uintptr_t next = rec[0], ret = rec[1];
        if (!ret) break;
        if (ret != frames[nf - 1]) frames[nf++] = ret;
        if (next <= f) break;
        f = next;
    }

    // Who is to blame: the innermost mod library in the stack, else the script that was running.
    const char* blamed = "";
    const char* why = "";
    for (int i = 0; i < nf && !*blamed; ++i)
        if (const Module* m = Find(frames[i]); m && m->mod[0]) { blamed = m->mod; why = "its native code is in the crash stack"; }
    int depth = gScriptDepth.load();
    const char* script = depth > 0 && depth <= kMaxDepth ? gScriptStack[depth - 1] : nullptr;
    if (!*blamed && script) { blamed = script; why = "its script was running (the crash is in a call it made)"; }

    Out& o = gOut;
    o.n = 0;
    o.S("ArkModLoader crash report\n\n");
    o.S("signal:   "); o.S(SigName(sig)); o.S(", code "); o.Dec(info ? info->si_code : 0);
    o.S("\nfault at: "); o.Hex(info ? uintptr_t(info->si_addr) : 0);
    o.S("\ntime:     "); o.Dec(int64_t(now)); o.S(" (unix), "); o.Dec(int64_t(uptime)); o.S(" s after the game started");
    o.S("\nthread:   "); o.Dec(tid);
    char comm[32] = {};
    {
        Small p;  // /proc/self/task/<tid>/comm = the thread's name
        p.n = 0;
        p.S("/proc/self/task/"); p.Dec(tid); p.S("/comm"); p.C(0);
        int fd = open(p.buf, O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            ssize_t r = read(fd, comm, sizeof comm - 1);
            comm[r > 0 ? r : 0] = 0;
            close(fd);
        }
        for (char& c : comm) if (c == '\n') c = 0;
    }
    o.S(" ("); o.S(comm); o.S(uint32_t(tid) == engine::GameThreadId() ? ", game thread)" : ")");
    o.S("\n\nblamed mod: ");
    if (*blamed) { o.S(blamed); o.S(" - "); o.S(why); }
    else o.S("none found (the crash is in the game or the loader itself)");
    if (script) { o.S("\nscript running: "); o.S(script); }
    o.S("\n\nbacktrace:\n");
    for (int i = 0; i < nf; ++i) {
        o.S("  #"); if (i < 10) o.C('0'); o.Dec(i); o.C(' ');
        o.Addr(frames[i]);
        o.C('\n');
    }
    o.S("\nregisters:\n");
    for (int i = 0; i < 31; ++i) {
        o.S(i < 10 ? "  x" : " x"); o.Dec(i); o.S(" "); o.Hex(mc.regs[i], 16);
        o.S((i % 4) == 3 ? "\n" : " ");
    }
    o.S(" sp "); o.Hex(sp, 16); o.S("  pc "); o.Hex(pc, 16); o.S("  pstate "); o.Hex(mc.pstate, 8); o.C('\n');
    o.S("\nlast loader.log lines:\n");
    for (int i = 0; i < logx::kRecent; ++i) {
        const char* l = logx::Recent(i);
        if (l && l[0]) { o.S("  "); o.S(l); o.C('\n'); }
    }

    // ArkMods/crashes/crash-<unix time>.txt, and last.txt with the verdict for the next start.
    Small name;
    name.S("crash-"); name.Dec(int64_t(now)); name.S(".txt"); name.C(0);
    Small path;
    path.S(gDirC); path.C('/'); path.S(name.buf); path.C(0);
    WriteFile(path.buf, o.buf, o.n);
    Small last;
    last.S("mod="); last.S(blamed); last.S("\nfile="); last.S(name.buf);
    last.S("\nuptime="); last.Dec(int64_t(uptime)); last.C('\n');
    Small lastPath;
    lastPath.S(gDirC); lastPath.S("/last.txt"); lastPath.C(0);
    WriteFile(lastPath.buf, last.buf, last.n);

    Small msg;
    msg.S("crashed: "); msg.S(SigName(sig)); msg.S(", report "); msg.S(path.buf);
    if (*blamed) { msg.S(", blamed on "); msg.S(blamed); }
    msg.C(0);
    __android_log_write(ANDROID_LOG_FATAL, "ArkModLoader", msg.buf);
}

void Handler(int sig, siginfo_t* info, void* uc) {
    if (gInHandler.exchange(1) == 0) Report(sig, info, uc);
    // The game's own handler can hang (seen on MuMu: the game thread asleep on a lock forever, the
    // game frozen instead of closed): if the process is still there in 8 s, SIGALRM ends it (its
    // default action; another thread, which does not block it, takes it).
    signal(SIGALRM, SIG_DFL);
    alarm(8);
    // Let the game's previous handler (UE4 -> debuggerd) do its work.
    const struct sigaction& old = gOld[sig];
    if ((old.sa_flags & SA_SIGINFO) && old.sa_sigaction) {
        old.sa_sigaction(sig, info, uc);
    } else if (old.sa_handler != SIG_DFL && old.sa_handler != SIG_IGN && old.sa_handler) {
        old.sa_handler(sig);
    }
    // It returned (or there was none): die the default way.
    signal(sig, SIG_DFL);
    if (sig == SIGABRT || sig == SIGTRAP) raise(sig);
    // SIGSEGV & co.: returning re-runs the faulting instruction, which now kills the process.
}

// A small alternate stack for the game thread, so even a stack overflow there gets a report.
void InstallAltStack(void*) {
    static char stack[64 * 1024];
    stack_t ss{};
    ss.ss_sp = stack;
    ss.ss_size = sizeof stack;
    if (sigaltstack(&ss, nullptr) != 0) LOGE("crash: sigaltstack failed");
}

}  // namespace

void Startup(const std::string& modsDir) {
    gStart = Now();
    gDir = modsDir + "/crashes";
    mkdir(gDir.c_str(), 0770);
    Copy(gDirC, sizeof gDirC, gDir.c_str());

    std::string last = ReadFile(gDir + "/last.txt");
    std::string streakText = ReadFile(gDir + "/early_crashes");
    int streak = atoi(streakText.c_str());
    // "<mod> <n>": the same mod crashed the game at start n runs in a row
    std::string modStreak = ReadFile(gDir + "/early_mod_crashes");
    std::string streakMod = modStreak.substr(0, modStreak.find(' '));
    int modRuns = modStreak.find(' ') == std::string::npos ? 0 : atoi(modStreak.c_str() + modStreak.find(' ') + 1);
    std::string newModStreak;
    if (!last.empty()) {
        gBlamed = Field(last, "mod");
        gLastReport = Field(last, "file");
        int uptime = atoi(Field(last, "uptime").c_str());
        // A crash at start that no mod could be blamed for: two in a row -> safe mode.
        streak = gBlamed.empty() && uptime < 90 ? streak + 1 : 0;
        if (!gBlamed.empty() && uptime < 90) {
            int runs = gBlamed == streakMod ? modRuns + 1 : 1;
            gBlamedTwice = runs >= 2;
            if (!gBlamedTwice) newModStreak = gBlamed + " " + std::to_string(runs) + "\n";
        }
        unlink((gDir + "/last.txt").c_str());
        LOG("crash: the last run crashed (%s)%s%s", gLastReport.c_str(), gBlamed.empty() ? "" : ", blamed on ",
            gBlamed.c_str());
    }
    if (FILE* f = fopen((gDir + "/early_mod_crashes").c_str(), "w")) {
        fputs(newModStreak.c_str(), f);
        fclose(f);
    }
    gSafeMode = streak >= 2;
    if (gSafeMode) streak = 0;  // one run in safe mode; the next start tries the mods again
    if (FILE* f = fopen((gDir + "/early_crashes").c_str(), "w")) {
        fprintf(f, "%d\n", streak);
        fclose(f);
    }
    if (gSafeMode) LOGE("crash: the game crashed at start twice in a row - SAFE MODE for this run, only arkml.* mods load");
}

const std::string& BlamedMod() { return gBlamed; }
const std::string& LastReport() { return gLastReport; }
bool SafeMode() { return gSafeMode; }
bool BlamedAtStartTwice() { return gBlamedTwice; }

namespace {

// "AShooterHUD::CanShowMultiUseUIFor(AActor*, TArray<...>&)" -> without the parameter list.
std::string ShortName(const char* mangled) {
    using Demangle = char* (*)(const char*, char*, size_t*, int*);
    static auto demangle = reinterpret_cast<Demangle>(dlsym(RTLD_DEFAULT, "__cxa_demangle"));
    std::string out = mangled;
    if (demangle && mangled[0] == '_' && mangled[1] == 'Z') {
        int status = 0;
        if (char* d = demangle(mangled, nullptr, nullptr, &status)) {
            if (status == 0) out = d;
            free(d);
        }
    }
    // cut the parameters: the '(' that closes the name at nesting depth 0
    int depth = 0;
    for (size_t i = 0; i < out.size(); ++i) {
        char c = out[i];
        if (c == '<') ++depth;
        else if (c == '>') --depth;
        else if (c == '(' && depth == 0 && i > 0 && out.compare(0, 11, "(anonymous ") != 0) {
            std::string tail = out.substr(out.rfind(')') + 1);  // " const"
            out = out.substr(0, i) + "()" + tail;
            break;
        }
    }
    if (out.size() > 160) out = out.substr(0, 157) + "...";
    return out;
}

// Load address of the loaded library whose file name is `name` (libUE4.so), 0 if none.
uintptr_t BaseOf(const std::string& name) {
    int n = gModuleCount.load();
    for (int i = 0; i < n; ++i)
        if (name == gModules[i].name) return gModules[i].start;
    return 0;
}

// The previous run's report: every backtrace line "#NN 0x... libX.so+0xOFF" gets the function name
// (nearest exported symbol before the address; the crash handler itself cannot look names up).
void Symbolize(const std::string& path) {
    std::string text = ReadFile(path);
    if (text.empty() || text.find("\nfunctions named:") != std::string::npos) return;
    size_t bt = text.find("\nbacktrace:\n");
    size_t end = text.find("\n\n", bt == std::string::npos ? 0 : bt + 1);
    if (bt == std::string::npos || end == std::string::npos) return;
    std::string out = text.substr(0, bt + 12);
    int named = 0;
    for (size_t p = bt + 12; p < end;) {
        size_t e = text.find('\n', p);
        if (e == std::string::npos || e > end) e = end;
        std::string line = text.substr(p, e - p);
        p = e + 1;
        size_t plus = line.find(".so+0x");
        size_t sp = line.rfind(' ', plus);
        if (plus != std::string::npos && sp != std::string::npos) {
            std::string lib = line.substr(sp + 1, plus + 3 - sp - 1);
            uintptr_t off = strtoull(line.c_str() + plus + 4, nullptr, 16);
            Dl_info info{};
            if (uintptr_t base = BaseOf(lib); base && off &&
                dladdr(reinterpret_cast<void*>(base + off), &info) && info.dli_sname && info.dli_saddr) {
                char tail[32];
                snprintf(tail, sizeof tail, "+0x%zx", size_t(base + off - reinterpret_cast<uintptr_t>(info.dli_saddr)));
                line += "  " + ShortName(info.dli_sname) + tail;
                ++named;
            }
        }
        out += line + "\n";
    }
    if (!named) return;
    out += text.substr(end);
    out += "\nfunctions named: on the next start of the game (nearest exported symbol before each address)\n";
    if (FILE* f = fopen(path.c_str(), "wb")) {
        fwrite(out.data(), 1, out.size(), f);
        fclose(f);
        LOG("crash: function names added to %s (%d frames)", path.c_str(), named);
    }
}

}  // namespace

void Install() {
    RangeQuery all{0, nullptr, false};
    dl_iterate_phdr(OnPhdr, &all);  // every library loaded so far (game, engine, loader, system)
    if (!gLastReport.empty()) Symbolize(gDir + "/" + gLastReport);
    struct sigaction sa{};
    sa.sa_sigaction = Handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    int n = 0;
    for (int sig : kSignals)
        if (sigaction(sig, &sa, &gOld[sig]) == 0) ++n;
    dispatch::Post(InstallAltStack, nullptr, nullptr);
    LOG("crash: handler installed (%d signals, %d libraries), reports go to %s", n, gModuleCount.load(), gDir.c_str());
}

void RegisterModule(const char* modId, const char* path, const void* base) {
    RangeQuery q{reinterpret_cast<uintptr_t>(base), modId, false};
    dl_iterate_phdr(OnPhdr, &q);
    if (!q.found) LOGE("crash: no address range for %s", path ? path : "?");
}

void EnterScript(const char* modId) {
    int d = gScriptDepth.load();
    if (d < kMaxDepth) gScriptStack[d] = modId;
    gScriptDepth.store(d + 1);
}

void LeaveScript() {
    int d = gScriptDepth.load();
    if (d > 0) gScriptDepth.store(d - 1);
}

void MarkHealthy() {
    if (FILE* f = fopen((gDir + "/early_crashes").c_str(), "w")) {
        fprintf(f, "0\n");
        fclose(f);
    }
}

}  // namespace crash
