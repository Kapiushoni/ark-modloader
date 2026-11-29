"""Assembles installable mod folders from mods/<name>/ (sources + mod.json) and the build output.

usage: python -I tools/stage_mods.py <out_dir> [mod ...]      (default: every mod with a mod.json)

<out_dir>/<id>/ gets mod.json, every file of the source folder that is not source code
(scripts, assets, paks, ...), and each "native" library from loader/build/mods/<file name>.
"""
import json
import os
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE_EXT = {".cpp", ".c", ".h", ".hpp", ".cc", ".md"}


def stage(src, out_root):
    with open(os.path.join(src, "mod.json"), encoding="utf-8-sig") as f:
        man = json.load(f)
    out = os.path.join(out_root, man["id"])
    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(out)
    for base, dirs, files in os.walk(src):
        dirs[:] = [d for d in dirs if not d.startswith(".") and d not in ("src", "third_party")]
        for n in files:
            if n.startswith(".") or os.path.splitext(n)[1].lower() in SOURCE_EXT:
                continue
            rel = os.path.relpath(os.path.join(base, n), src)
            os.makedirs(os.path.dirname(os.path.join(out, rel)) or out, exist_ok=True)
            shutil.copy2(os.path.join(base, n), os.path.join(out, rel))
    for lib in man.get("native", []):
        built = os.path.join(ROOT, "loader", "build", "mods", os.path.basename(lib))
        if not os.path.isfile(built):
            sys.exit(f"{man['id']}: {built} not built")
        dst = os.path.join(out, *lib.split("/"))
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copy2(built, dst)
    return man["id"]


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    out_root = sys.argv[1]
    os.makedirs(out_root, exist_ok=True)
    names = sys.argv[2:] or sorted(
        d for d in os.listdir(os.path.join(ROOT, "mods"))
        if os.path.isfile(os.path.join(ROOT, "mods", d, "mod.json")))
    for n in names:
        print(stage(os.path.join(ROOT, "mods", n), out_root))


if __name__ == "__main__":
    main()
