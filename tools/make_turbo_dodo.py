"""Builds the example pak of mods/turbo_dodo from the game's own files (nothing of the game is
shipped in this repository): the Dodo blueprint copied to /Game/Mods/TurboDodo/ with its movement
component's MaxWalkSpeed raised from 65 to 400, packed into <mod dir>/paks/turbo_dodo.pak.

usage: python -I tools/make_turbo_dodo.py <patch .obb (pakchunk1) or .pak> [<mod dir>]

(Changing the size the same way does not stick: ARK sets a dino's scale itself when it spawns.)
"""
import os
import shutil
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pak  # noqa: E402
import uasset  # noqa: E402

SRC = "Dinos/Dodo/Dodo_Character_BP"


def main():
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    mod_dir = sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(__file__), "..", "mods", "turbo_dodo")
    p = pak.Pak(sys.argv[1])
    work = tempfile.mkdtemp()
    try:
        dst = os.path.join(work, "Mods", "TurboDodo")
        os.makedirs(dst)
        found = 0
        for e in p.entries:
            for ext in (".uasset", ".uexp"):
                if e.name == SRC + ext or e.name.endswith("/PrimalEarth/" + SRC + ext):
                    open(os.path.join(dst, "Dodo_Character_BP" + ext), "wb").write(p.read(e))
                    found += 1
        if found != 2:
            sys.exit(f"{SRC} not found in {sys.argv[1]} (use the patch .obb / pakchunk1)")
        f = os.path.join(dst, "Dodo_Character_BP.uasset")
        pkg = uasset.Package(f)
        pkg.set_prop(pkg.find_export("CharMoveComp"), "MaxWalkSpeed", "400.0")
        pkg.save(f)
        os.makedirs(os.path.join(mod_dir, "paks"), exist_ok=True)
        pak.create(os.path.join(mod_dir, "paks", "turbo_dodo.pak"), work, "../../../ShooterGame/Content/", True)
    finally:
        shutil.rmtree(work)


if __name__ == "__main__":
    main()
