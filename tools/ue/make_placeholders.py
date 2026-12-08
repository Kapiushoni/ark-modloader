"""Editor stand-ins for the game's blueprints and icons, at the game's /Game paths.

A mod blueprint can then derive from a game class (PrimalItemResource_Stone) or point at a game icon in the
editor. The stand-ins are never packed (cook_mod.py packs only Content/Mods/<mod>): the game uses its own.

  python -I tools/ue/make_placeholders.py                        # items, resources, weapons... (CoreBlueprints)
  python -I tools/ue/make_placeholders.py --prefix ShooterGame/Content/PrimalEarth/Dinos/Dodo/
  python -I tools/ue/make_placeholders.py --force                # rewrite stand-ins that already exist
  python -I tools/ue/make_placeholders.py --clean                # recreate this run's stand-ins from scratch

Steps: arkexport reads the classes, their parent chains, class defaults and icons from work/paks
(tools/ue/extract_paks.py); here the defaults are merged down each chain; then the editor's ArkPlaceholders
commandlet creates the assets. Close the editor first.
"""
import argparse
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
UE = os.environ.get("UE4_ROOT", r"C:\Program Files\Epic Games\UE_4.17")
PROJECT = os.path.join(HERE, "ShooterGame", "ShooterGame.uproject")
OUT = os.path.join(ROOT, "work", "ue", "placeholders")


def merge(base, over):
    """Child defaults over the parent's: structs merge field by field (the game stores them that way)."""
    r = dict(base)
    for k, v in over.items():
        r[k] = merge(r[k], v) if isinstance(v, dict) and isinstance(r.get(k), dict) else v
    return r


def ordered(classes):
    """Parents first; each class gets the defaults of its whole chain."""
    by_class = {c["path"] + "." + c["class"]: c for c in classes}
    done, out = {}, []

    def visit(key, stack=()):
        if key in done:
            return done[key]
        c = by_class[key]
        props = c["props"]
        if c["parent"] in by_class and c["parent"] not in stack:
            props = merge(visit(c["parent"], stack + (key,)), props)
        done[key] = props
        out.append(dict(c, props=props))
        return props

    for key in sorted(by_class):
        visit(key)
    return out


def clean(m):
    """Delete the .uasset files of a manifest's stand-ins (only those: never Content/Mods)."""
    content = os.path.join(HERE, "ShooterGame", "Content")
    n = 0
    for e in m["textures"] + m["classes"]:
        game = e["path"]
        if not game.startswith("/Game/") or game.startswith("/Game/Mods/"):
            continue
        file = os.path.join(content, *game[len("/Game/"):].split("/")) + ".uasset"
        if os.path.exists(file):
            os.remove(file)
            n += 1
    print(f"deleted {n} old stand-ins")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--prefix", default="ShooterGame/Content/PrimalEarth/CoreBlueprints/",
                    help="game paths to take (comma separated); parent classes come along")
    ap.add_argument("--paks", default=os.path.join(ROOT, "work", "paks"))
    ap.add_argument("--force", action="store_true", help="rewrite stand-ins that already exist")
    ap.add_argument("--clean", action="store_true", help="delete this run's stand-ins first, so they are made from scratch")
    ap.add_argument("--no-scan", action="store_true", help="reuse the last scan")
    a = ap.parse_args()

    raw = os.path.join(OUT, "placeholders.json")
    path = os.path.join(OUT, "manifest.json")
    if not a.no_scan:
        tool = os.path.join(HERE, "arkexport")
        subprocess.run(["dotnet", "run", "-c", "Release", "--project", tool, "--",
                        a.paks, "classes", a.prefix, OUT], check=True)
    with open(raw, encoding="utf-8") as f:
        data = json.load(f)
    manifest = {"textures": data["textures"], "classes": ordered(data["classes"])}
    with open(path, "w", encoding="utf-8") as f:
        json.dump(manifest, f, ensure_ascii=False, indent=1)
    if a.clean:
        clean(manifest)
    print(f"{len(manifest['classes'])} classes, {len(manifest['textures'])} textures -> {path}")

    exe = os.path.join(UE, "Engine", "Binaries", "Win64", "UE4Editor-Cmd.exe")
    env = dict(os.environ, OPENSSL_ia32cap="~0x20000000")  # UE 4.17's OpenSSL crashes on newer Intel CPUs
    cmd = [exe, PROJECT, "-run=ArkPlaceholders", "-manifest=" + path, "-unattended", "-nopause", "-stdout"]
    if a.force:
        cmd.append("-force")
    p = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                       encoding="utf-8", errors="replace")
    for line in p.stdout.splitlines():
        if "LogArkPlaceholders" in line or "Error:" in line:
            print(line.split("]", 2)[-1] if line.startswith("[") else line)
    sys.exit(p.returncode)


if __name__ == "__main__":
    main()
