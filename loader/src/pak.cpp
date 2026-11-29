#include "pak.h"

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>

#include "engine.h"
#include "log.h"

namespace pak {
namespace {

using engine::TCHAR;

struct IPlatformFile;

std::string gRoot;  // <files>/arkml_paks

void* (*gManagerGet)() = nullptr;
IPlatformFile* (*gFindPlatformFile)(void* mgr, const TCHAR* name) = nullptr;
bool (*gMount)(IPlatformFile*, const TCHAR* file, uint32_t order, const TCHAR* path) = nullptr;
bool (*gUnmount)(IPlatformFile*, const TCHAR* file) = nullptr;
bool (*gFileExists)(IPlatformFile*, const TCHAR* file) = nullptr;

IPlatformFile* PakFile() {
    static IPlatformFile* sPak = nullptr;
    if (sPak) return sPak;
    if (!gManagerGet) {
        gManagerGet = reinterpret_cast<decltype(gManagerGet)>(engine::Sym("_ZN20FPlatformFileManager3GetEv"));
        gFindPlatformFile = reinterpret_cast<decltype(gFindPlatformFile)>(
            engine::Sym("_ZN20FPlatformFileManager16FindPlatformFileEPKw"));
        gMount = reinterpret_cast<decltype(gMount)>(engine::Sym("_ZN16FPakPlatformFile5MountEPKwjS1_"));
        gUnmount = reinterpret_cast<decltype(gUnmount)>(engine::Sym("_ZN16FPakPlatformFile7UnmountEPKw"));
        gFileExists = reinterpret_cast<decltype(gFileExists)>(engine::Sym("_ZN16FPakPlatformFile10FileExistsEPKw"));
    }
    if (!gManagerGet || !gFindPlatformFile || !gMount) return nullptr;
    sPak = gFindPlatformFile(gManagerGet(), L"PakFile");
    if (!sPak) LOGE("pak: the game has no PakFile platform file");
    return sPak;
}

std::string Base(const std::string& path) { return path.substr(path.rfind('/') + 1); }

// Where the copy of `src` lives (absolute) and how the engine names it.
void CopyPaths(const std::string& src, const std::string& modId, std::string* abs, std::string* engineName) {
    std::string rel = "arkml_paks/" + modId + "/" + Base(src);
    *abs = gRoot.substr(0, gRoot.rfind('/') + 1) + rel;
    *engineName = "../../../" + rel;
}

bool SameFile(const struct stat& a, const struct stat& b) {
    return a.st_size == b.st_size && a.st_mtime == b.st_mtime;
}

// Copies src to dst unless dst already has its size and mtime (the copy gets src's mtime).
bool Refresh(const std::string& src, const std::string& dst, std::string* err) {
    struct stat s{}, d{};
    if (stat(src.c_str(), &s) != 0) { *err = "cannot read " + src; return false; }
    if (stat(dst.c_str(), &d) == 0 && SameFile(s, d)) return true;
    mkdir(gRoot.c_str(), 0700);
    mkdir(dst.substr(0, dst.rfind('/')).c_str(), 0700);
    std::string tmp = dst + ".tmp";
    FILE* in = fopen(src.c_str(), "rb");
    FILE* out = in ? fopen(tmp.c_str(), "wb") : nullptr;
    bool ok = in && out;
    char buf[256 * 1024];
    for (size_t n; ok && (n = fread(buf, 1, sizeof buf, in)) > 0;) ok = fwrite(buf, 1, n, out) == n;
    if (in) fclose(in);
    if (out) ok &= fclose(out) == 0;
    if (ok) {
        struct timespec times[2] = {{s.st_mtime, 0}, {s.st_mtime, 0}};
        utimensat(AT_FDCWD, tmp.c_str(), times, 0);
        ok = rename(tmp.c_str(), dst.c_str()) == 0;
    }
    if (!ok) {
        unlink(tmp.c_str());
        *err = "cannot copy the pak into the game's storage (disk full?)";
    }
    return ok;
}

void RemoveTree(const std::string& dir) {
    if (DIR* d = opendir(dir.c_str())) {
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n == "." || n == "..") continue;
            std::string p = dir + "/" + n;
            struct stat st{};
            if (lstat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode)) RemoveTree(p);
            else unlink(p.c_str());
        }
        closedir(d);
    }
    rmdir(dir.c_str());
}

}  // namespace

void Setup(const std::string& filesDir) { gRoot = filesDir + "/arkml_paks"; }

bool Available() { return PakFile() != nullptr; }

bool Mount(const std::string& src, const std::string& modId, int order, const std::string& mount, std::string* err) {
    IPlatformFile* pf = PakFile();
    if (!pf || gRoot.empty()) { *err = "pak file system not available"; return false; }
    std::string abs, name;
    CopyPaths(src, modId, &abs, &name);
    if (!Refresh(src, abs, err)) return false;
    std::wstring file = engine::FromUtf8(name.c_str()), mp = engine::FromUtf8(mount.c_str());
    if (!gMount(pf, file.c_str(), uint32_t(order), mount.empty() ? nullptr : mp.c_str())) {
        *err = "the engine refused to mount it (not a pak for this game version?)";
        return false;
    }
    return true;
}

bool Unmount(const std::string& src, const std::string& modId) {
    IPlatformFile* pf = PakFile();
    if (!pf || !gUnmount) return false;
    std::string abs, name;
    CopyPaths(src, modId, &abs, &name);
    std::wstring file = engine::FromUtf8(name.c_str());
    return gUnmount(pf, file.c_str());
}

void Prune(const std::set<std::string>& keep) {
    if (gRoot.empty()) return;
    if (DIR* d = opendir(gRoot.c_str())) {
        std::set<std::string> drop;
        while (dirent* e = readdir(d)) {
            std::string n = e->d_name;
            if (n != "." && n != ".." && !keep.count(n)) drop.insert(n);
        }
        closedir(d);
        for (const std::string& n : drop) {
            RemoveTree(gRoot + "/" + n);
            LOG("pak: removed the copy of %s/ (mod not loaded)", n.c_str());
        }
    }
}

bool FileExists(const std::string& path) {
    IPlatformFile* pf = PakFile();
    if (!pf || !gFileExists) return false;
    std::wstring file = engine::FromUtf8(path.c_str());
    return gFileExists(pf, file.c_str());
}

}  // namespace pak
