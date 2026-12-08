#include "locres.h"

#include <cstring>
#include <vector>

namespace locres {
namespace {

// FTextLocalizationResourceVersion::LocResMagic {0x7574140E, 0xFC034A67, 0x9D90154A, 0x1B7F37C3}
const uint8_t kMagic[16] = {0x0e, 0x14, 0x74, 0x75, 0x67, 0x4a, 0x03, 0xfc,
                            0x4a, 0x15, 0x90, 0x9d, 0xc3, 0x37, 0x7f, 0x1b};

struct Reader {
    const uint8_t* d;
    size_t n, o;
    bool ok = true;

    template <typename T>
    T Get() {
        T v{};
        if (o + sizeof(T) > n) { ok = false; return v; }
        std::memcpy(&v, d + o, sizeof(T));
        o += sizeof(T);
        return v;
    }

    // FString: int32 length incl. terminator; negative = UTF-16, positive = 8-bit (Latin-1).
    std::string Str() {
        int32_t len = Get<int32_t>();
        if (!ok || len == 0) return {};
        std::string out;
        if (len < 0) {
            size_t chars = size_t(-int64_t(len));
            if (chars > (n - o) / 2) { ok = false; return {}; }
            for (size_t i = 0; i < chars; ++i) {
                uint32_t c = d[o + 2 * i] | (d[o + 2 * i + 1] << 8);
                if (c >= 0xD800 && c < 0xDC00 && i + 1 < chars) {  // surrogate pair
                    uint32_t lo = d[o + 2 * i + 2] | (d[o + 2 * i + 3] << 8);
                    if (lo >= 0xDC00 && lo < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00); ++i; }
                }
                if (c == 0) break;
                Utf8(c, &out);
            }
            o += chars * 2;
        } else {
            if (size_t(len) > n - o) { ok = false; return {}; }
            for (int32_t i = 0; i < len && d[o + i]; ++i) Utf8(d[o + i], &out);
            o += size_t(len);
        }
        return out;
    }

    static void Utf8(uint32_t c, std::string* s) {
        if (c < 0x80) s->push_back(char(c));
        else if (c < 0x800) { s->push_back(char(0xC0 | (c >> 6))); s->push_back(char(0x80 | (c & 0x3F))); }
        else if (c < 0x10000) {
            s->push_back(char(0xE0 | (c >> 12)));
            s->push_back(char(0x80 | ((c >> 6) & 0x3F)));
            s->push_back(char(0x80 | (c & 0x3F)));
        } else {
            s->push_back(char(0xF0 | (c >> 18)));
            s->push_back(char(0x80 | ((c >> 12) & 0x3F)));
            s->push_back(char(0x80 | ((c >> 6) & 0x3F)));
            s->push_back(char(0x80 | (c & 0x3F)));
        }
    }
};

}  // namespace

bool Parse(const uint8_t* data, size_t size, Table* out) {
    Reader r{data, size, 0};
    int version = 0;  // 0 = legacy: no magic, strings inline
    std::vector<std::string> strings;
    if (size >= 17 && std::memcmp(data, kMagic, 16) == 0) {
        r.o = 16;
        version = r.Get<uint8_t>();
        if (version < 1) return false;
        int64_t table = r.Get<int64_t>();  // offset of the localized string array
        if (!r.ok || table < 0 || uint64_t(table) >= size) return false;
        size_t keep = r.o;
        r.o = size_t(table);
        int32_t count = r.Get<int32_t>();
        if (!r.ok || count < 0) return false;
        strings.reserve(size_t(count));
        for (int32_t i = 0; i < count && r.ok; ++i) strings.push_back(r.Str());
        if (!r.ok) return false;
        r.o = keep;
    }
    uint32_t namespaces = r.Get<uint32_t>();
    for (uint32_t i = 0; i < namespaces && r.ok; ++i) {
        std::string ns = r.Str();
        uint32_t keys = r.Get<uint32_t>();
        for (uint32_t k = 0; k < keys && r.ok; ++k) {
            std::string key = r.Str();
            r.Get<uint32_t>();  // hash of the source string
            std::string text;
            if (version >= 1) {
                int32_t idx = r.Get<int32_t>();
                if (idx >= 0 && size_t(idx) < strings.size()) text = strings[size_t(idx)];
            } else {
                text = r.Str();
            }
            if (r.ok) (*out)[ns + '\x1f' + key] = std::move(text);
        }
    }
    return r.ok;
}

}  // namespace locres
