// Host test for the JSON reader and mod.json validation: g++ -std=c++17 -Iloader/src tests/manifest_test.cpp loader/src/json.cpp loader/src/manifest.cpp
#include <cstdio>
#include <filesystem>
#include <fstream>
#include "json.h"
#include "manifest.h"

static int fails = 0;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)

static bool Sat(const char* v, const char* r) { manifest::Version x; manifest::ParseVersion(v, &x); return manifest::Satisfies(x, r); }

static bool Man(const std::string& text, manifest::Manifest* m, std::string* err) {
    auto dir = std::filesystem::temp_directory_path() / "arkml_manifest_test";
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "mod.json", std::ios::binary) << text;
    return manifest::Load(dir.string(), m, err);
}

int main() {
    json::Value v; std::string err;
    CHECK(json::Parse(R"({"a": [1, 2.5, -3e2], "b": "xé\n", "c": {"d": true, "e": null}})", &v, &err));
    CHECK(v["a"].arr.size() == 3 && v["a"].arr[2].num == -300);
    CHECK(v["b"].str == "x\xc3\xa9\n");
    CHECK(v["c"]["d"].b && v["c"]["e"].IsNull() && v["zz"].IsNull());
    CHECK(!json::Parse("{\"a\": 1,}", &v, &err)); printf("err: %s\n", err.c_str());
    CHECK(!json::Parse("{\"a\": 1, \"a\": 2}", &v, &err)); printf("err: %s\n", err.c_str());
    CHECK(!json::Parse("{\n  \"a\": tru\n}", &v, &err)); printf("err: %s\n", err.c_str());
    CHECK(json::Parse("\xEF\xBB\xBF{}", &v, &err));

    CHECK(Sat("1.2.3", "*"));       CHECK(Sat("1.2.3", ">=1.0"));     CHECK(!Sat("0.9.0", ">=1.0"));
    CHECK(Sat("1.9.0", "^1.2"));    CHECK(!Sat("2.0.0", "^1.2"));     CHECK(!Sat("1.1.0", "^1.2"));
    CHECK(Sat("0.2.5", "^0.2"));    CHECK(!Sat("0.3.0", "^0.2"));
    CHECK(Sat("1.2.9", "~1.2.3"));  CHECK(!Sat("1.3.0", "~1.2.3"));
    CHECK(Sat("1.4.0", "1.4"));     CHECK(!Sat("1.4.1", "1.4.0"));    CHECK(Sat("1.5.0", ">=1.0 <2"));
    CHECK(!manifest::ParseRange("abc", &err));  CHECK(!manifest::ParseRange("", &err));

    manifest::Manifest m;
    CHECK(Man(R"({"id":"spawner","version":"1.0.0","native":["lib/libspawner.so"],
        "dependencies":{"arkml.ui":">=1.0"},"optional_dependencies":{"rates":"*"},"load_after":["x"],
        "paks":["paks/a.pak",{"file":"paks/b.pak","order":200,"mount":"../../../ShooterGame/Content/"}],"zzz":1})", &m, &err));
    CHECK(m.name == "spawner" && m.deps.size() == 2 && m.deps[1].optional && m.paks[1].order == 200 && m.warnings.size() == 1);
    CHECK(!Man(R"({"id":"Bad Id","version":"1.0.0"})", &m, &err)); printf("err: %s\n", err.c_str());
    CHECK(!Man(R"({"id":"a","version":"one"})", &m, &err)); printf("err: %s\n", err.c_str());
    CHECK(!Man(R"({"id":"a","version":"1.0","native":["../x.so"]})", &m, &err)); printf("err: %s\n", err.c_str());
    CHECK(!Man(R"({"id":"a","version":"1.0","scripts":"main.py"})", &m, &err)); printf("err: %s\n", err.c_str());
    CHECK(!Man(R"({"id":"a","version":"1.0","dependencies":{"a":"*"}})", &m, &err)); printf("err: %s\n", err.c_str());
    CHECK(!Man(R"({"version":"1.0"})", &m, &err)); printf("err: %s\n", err.c_str());
    printf(fails ? "%d FAILED\n" : "all ok\n", fails);
    return fails != 0;
}
