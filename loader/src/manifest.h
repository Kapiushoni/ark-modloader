// mod.json: what a mod folder contains and what it needs. See mods/MANIFEST.md for the format.
#pragma once
#include <string>
#include <vector>

namespace manifest {

struct Version {
    int major = 0, minor = 0, patch = 0;
    bool operator<(const Version& o) const;
    bool operator==(const Version& o) const;
    std::string Str() const;
};
bool ParseVersion(const std::string& s, Version* out);

// Version requirement: "*", "1.2.0" (exact), ">=1.2", "^1.2" (same major), "~1.2.3" (same minor),
// several space-separated comparators must all hold (">=1.0 <2.0").
bool ParseRange(const std::string& s, std::string* err);
bool Satisfies(const Version& v, const std::string& range);

struct Dependency {
    std::string id, range;
    bool optional = false;
};

struct Pak {
    std::string file;    // relative to the mod folder
    int order = 100;     // mount priority: higher wins over the game's paks and lower mods
    std::string mount;   // mount point ("" = the one stored in the pak)
};

struct Manifest {
    std::string id, name, version, description;
    Version ver;
    std::vector<std::string> authors;
    std::string loader;                 // required loader version range ("" = any)
    std::vector<Dependency> deps;       // required + optional
    std::vector<std::string> loadAfter, loadBefore;
    std::vector<std::string> native;    // libraries to dlopen, in order
    std::string script;                 // AngelScript entry point (".as")
    std::string icon;                   // picture for the MODS panel (PNG, relative path)
    std::vector<Pak> paks;
    std::vector<std::string> warnings;  // unknown keys etc.: logged, not fatal
};

// Reads and validates <dir>/mod.json. On failure returns false with a message for the log.
bool Load(const std::string& dir, Manifest* out, std::string* err);

}  // namespace manifest
