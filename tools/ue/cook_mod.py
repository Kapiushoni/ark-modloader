"""Cook a mod folder of the editor project for ARK Mobile and pack it into a mod pak.

  python -I tools/ue/cook_mod.py HelloUI mods/ui_editor_test/paks/ui_editor_test.pak [--no-cook]

Cooks tools/ue/ShooterGame for Android_ASTC (unversioned, like the game's paks), then packs
Saved/Cooked/.../ShooterGame/Content/Mods/<folder> so that it mounts at /Game/Mods/<folder>/.
Only the mod's own files go into the pak: engine content is already in the game.
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import pak  # noqa: E402  (tools/pak.py)

UE = os.environ.get("UE4_ROOT", r"C:\Program Files\Epic Games\UE_4.17")
PROJECT = os.path.join(HERE, "ShooterGame", "ShooterGame.uproject")
COOKED = os.path.join(HERE, "ShooterGame", "Saved", "Cooked", "Android_ASTC", "ShooterGame", "Content")


def cook(folder):
    exe = os.path.join(UE, "Engine", "Binaries", "Win64", "UE4Editor-Cmd.exe")
    env = dict(os.environ, OPENSSL_ia32cap="~0x20000000")  # UE 4.17's OpenSSL crashes on newer Intel CPUs
    cmd = [exe, PROJECT, "-run=Cook", "-targetplatform=Android_ASTC", "-unversioned",
           "-iterate", "-nop4", "-unattended", "-NoSplash", "-stdout",
           # only the mod and what it uses: not the whole project (game stand-ins, other mods)
           "-cookdir=" + os.path.join(HERE, "ShooterGame", "Content", "Mods", folder)]
    print("cooking (first run is long, later ones reuse the cache)...")
    r = subprocess.run(cmd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace")
    errors = [l for l in r.stdout.splitlines() if "Error:" in l]
    for l in errors[-20:]:
        print(l)
    if r.returncode != 0:
        sys.exit(f"cook failed (exit 0x{r.returncode & 0xFFFFFFFF:08X})")


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    if len(args) != 2:
        sys.exit(__doc__)
    folder, out = args
    if "--no-cook" not in sys.argv:
        cook(folder)
    src = os.path.join(COOKED, "Mods", folder)
    if not os.path.isdir(src):
        sys.exit(f"nothing cooked in {src}: is Content/Mods/{folder} saved in the editor?")
    with tempfile.TemporaryDirectory() as tmp:
        shutil.copytree(src, os.path.join(tmp, "Mods", folder))
        os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
        pak.create(out, tmp, "../../../ShooterGame/Content/", True)


if __name__ == "__main__":
    main()
