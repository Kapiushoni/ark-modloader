"""Build the ARK Mobile Dev Kit for modders: dist/ArkDevKit + dist/ArkDevKit-<version>.zip.

  python -I tools/ue/make_devkit.py [version]

Needs the stubs built (tools/ue/build_stubs.ps1) and the .NET 10 SDK. Takes nothing from the game:
the stand-ins are made by each modder from their own game files (setup.bat).

  ArkDevKit/
    README.md  setup.bat  open_editor.bat  build_mod.bat
    Game/                    the modder's .obb files go here
    ModSources/<Folder>/     mod.json + scripts of each mod (examples: HelloUI, TestItem, TestDino, TestStructure)
    Mods/                    built mods
    ShooterGame/             the editor project: prebuilt stubs (no Source: no compiler needed), Config,
                             Content/Mods (the examples' blueprints)
    Tools/arkdevkit/         arkdevkit.exe (self-contained .NET)
"""
import os
import shutil
import subprocess
import sys
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(HERE, "ShooterGame")
DIST = os.path.join(ROOT, "dist")


def main():
    version = sys.argv[1] if len(sys.argv) > 1 else "0.1.0"
    kit = os.path.join(DIST, "ArkDevKit")
    if os.path.isdir(kit):
        shutil.rmtree(kit)
    os.makedirs(kit)

    # scripts, guide, examples' sources
    src = os.path.join(HERE, "devkit")
    shutil.copytree(src, kit, dirs_exist_ok=True)
    os.makedirs(os.path.join(kit, "Mods"), exist_ok=True)

    # editor project: binaries instead of Source, so the editor does not ask to compile
    p = os.path.join(kit, "ShooterGame")
    os.makedirs(os.path.join(p, "Binaries", "Win64"))
    shutil.copy2(os.path.join(PROJ, "ShooterGame.uproject"), p)
    shutil.copytree(os.path.join(PROJ, "Config"), os.path.join(p, "Config"))
    for f in ("UE4Editor-ShooterGame.dll", "UE4Editor-ArkPlaceholders.dll", "UE4Editor.modules"):
        shutil.copy2(os.path.join(PROJ, "Binaries", "Win64", f), os.path.join(p, "Binaries", "Win64"))
    shutil.copytree(os.path.join(PROJ, "Content", "Mods"), os.path.join(p, "Content", "Mods"))

    # the tool, with its own .NET runtime
    tool = os.path.join(HERE, "arkexport")
    subprocess.run(["dotnet", "publish", tool, "-c", "Release", "-r", "win-x64", "--self-contained", "true",
                    "-p:DebugType=none", "-o", os.path.join(kit, "Tools", "arkdevkit")], check=True,
                   stdout=subprocess.DEVNULL)

    size = sum(os.path.getsize(os.path.join(b, f)) for b, _, fs in os.walk(kit) for f in fs)
    out = os.path.join(DIST, "ArkDevKit-%s.zip" % version)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for b, _, fs in os.walk(kit):
            for f in fs:
                full = os.path.join(b, f)
                z.write(full, os.path.relpath(full, DIST))
    print("%s: %.0f MB, %s: %.0f MB" % (kit, size / 2**20, out, os.path.getsize(out) / 2**20))


if __name__ == "__main__":
    main()
