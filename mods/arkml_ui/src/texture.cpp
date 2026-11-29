#include "texture.h"

#include <sys/stat.h>

#include <cstring>
#include <map>

#include "engine.h"
#include "log.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_TGA
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#include "../third_party/stb_image.h"

namespace texture {
namespace {

using ue4::At;
using ue4::UObject;

// Layouts from UTexture2D::CreateTransient (UE 4.17 arm64 disassembly):
//   UTexture2D::PlatformData                      +0xF0
//   FTexturePlatformData { SizeX, SizeY, NumSlices, PixelFormat; TIndirectArray<FTexture2DMipMap> Mips @+0x10 }
//   FTexture2DMipMap     { SizeX, SizeY; FByteBulkData BulkData @+0x8 }
constexpr int kTex_PlatformData = 0xF0;
constexpr int kPlatform_Mips = 0x10;
constexpr int kMip_BulkData = 0x8;
constexpr int PF_B8G8R8A8 = 2;
constexpr uint32_t LOCK_READ_WRITE = 2;
constexpr int32_t kRootSet = 1 << 30;

UObject* (*gCreateTransient)(int, int, int) = nullptr;
void* (*gLock)(void* bulk, uint32_t flags) = nullptr;
void (*gUnlock)(void* bulk) = nullptr;
void (*gUpdateResource)(UObject* tex) = nullptr;

struct Entry { time_t mtime; off_t size; UObject* tex; };
std::map<std::string, Entry> gCache;

bool Resolve() {
    if (gCreateTransient) return true;
    gCreateTransient = reinterpret_cast<decltype(gCreateTransient)>(engine::Sym("_ZN10UTexture2D15CreateTransientEii12EPixelFormat"));
    gLock = reinterpret_cast<decltype(gLock)>(engine::Sym("_ZN16FUntypedBulkData4LockEj"));
    gUnlock = reinterpret_cast<decltype(gUnlock)>(engine::Sym("_ZNK16FUntypedBulkData6UnlockEv"));
    gUpdateResource = reinterpret_cast<decltype(gUpdateResource)>(engine::Sym("_ZN10UTexture2D14UpdateResourceEv"));
    if (!gCreateTransient || !gLock || !gUnlock || !gUpdateResource) {
        LOGE("ui: texture functions missing, no icons (%p %p %p %p)", (void*)gCreateTransient, (void*)gLock, (void*)gUnlock,
             (void*)gUpdateResource);
        gCreateTransient = nullptr;
        return false;
    }
    return true;
}

void KeepAlive(UObject* o) {
    // FUObjectItem::Flags of the object: add RootSet (same as umg::New(..., root = true)).
    auto& arr = engine::Objects()->ObjObjects;
    int i = o->InternalIndex;
    if (i >= 0 && i < arr.NumElements && arr.Objects[i].Object == o) arr.Objects[i].Flags |= kRootSet;
}

UObject* Create(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return nullptr;
    std::string data;
    char buf[16384];
    for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) data.append(buf, n);
    fclose(f);
    int w = 0, h = 0, comp = 0;
    stbi_uc* px = stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(data.data()), int(data.size()), &w, &h, &comp, 4);
    if (!px) { LOGE("ui: %s: %s", path.c_str(), stbi_failure_reason()); return nullptr; }
    if (w > 1024 || h > 1024) { LOGE("ui: %s: %dx%d is too big for an icon", path.c_str(), w, h); stbi_image_free(px); return nullptr; }
    UObject* tex = gCreateTransient(w, h, PF_B8G8R8A8);
    if (!tex) { stbi_image_free(px); return nullptr; }
    uint8_t* platform = At<uint8_t*>(tex, kTex_PlatformData);
    auto& mips = At<ue4::TArray<uint8_t*>>(platform, kPlatform_Mips);
    if (!platform || mips.Num < 1) { stbi_image_free(px); return nullptr; }
    void* bulk = mips.Data[0] + kMip_BulkData;
    auto* dst = static_cast<uint8_t*>(gLock(bulk, LOCK_READ_WRITE));
    if (dst) {
        for (int i = 0; i < w * h; ++i) {  // RGBA -> BGRA
            dst[i * 4 + 0] = px[i * 4 + 2];
            dst[i * 4 + 1] = px[i * 4 + 1];
            dst[i * 4 + 2] = px[i * 4 + 0];
            dst[i * 4 + 3] = px[i * 4 + 3];
        }
    }
    gUnlock(bulk);
    stbi_image_free(px);
    if (!dst) return nullptr;
    gUpdateResource(tex);
    KeepAlive(tex);
    return tex;
}

}  // namespace

UObject* Load(const std::string& path) {
    if (path.empty() || !Resolve()) return nullptr;
    struct stat st{};
    if (stat(path.c_str(), &st) != 0) return nullptr;
    auto it = gCache.find(path);
    if (it != gCache.end() && it->second.mtime == st.st_mtime && it->second.size == st.st_size) return it->second.tex;
    UObject* tex = Create(path);
    gCache[path] = Entry{st.st_mtime, st.st_size, tex};
    return tex;
}

}  // namespace texture
