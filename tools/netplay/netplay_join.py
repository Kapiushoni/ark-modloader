"""Sets the server address of the Netplay mod in a MuMu instance (ArkMods/netplay/config.ini).

    python netplay_join.py [IP] [--serial SERIAL]

Without IP it asks for it. In the game: MODS -> Netplay -> JOIN.
"""
import argparse
import ipaddress
import os
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mumu import find_adb, find_device  # noqa: E402

CONFIG = "/sdcard/Android/data/com.studiowildcard.wardrumstudios.ark/files/ArkMods/netplay/config.ini"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("ip", nargs="?")
    ap.add_argument("--adb")
    ap.add_argument("--serial", help="adb serial of the emulator (found automatically)")
    args = ap.parse_args()
    ip = (args.ip or input("Server IP (e.g. 26.12.34.56): ")).strip()
    host = ip.rsplit(":", 1)[0] if ip.count(":") == 1 else ip
    try:
        ipaddress.ip_address(host)
    except ValueError:
        sys.exit(f"not an IP address: {ip}")

    adb = find_adb(args.adb)
    args.serial = find_device(adb, args.serial)
    run = lambda *a: subprocess.run([adb, "-s", args.serial, *a], capture_output=True, text=True)
    if run("shell", f"ls {os.path.dirname(CONFIG)}").returncode != 0:
        sys.exit("The game is there but the Netplay mod is not (ArkMods/netplay): run install.bat of ArkModLoader 1.1.3 or newer.")
    text = run("shell", f"cat {CONFIG} 2>/dev/null").stdout.replace("\r", "")
    line = f"server = {ip}"
    text = re.sub(r"(?m)^server\s*=.*$", line, text) if re.search(r"(?m)^server\s*=", text) else text + ("" if text.endswith("\n") or not text else "\n") + line + "\n"
    # a player is not a server (e.g. a copy of an emulator that ran dedicated.py)
    text = re.sub(r"(?m)^dedicated\s*=.*$", "dedicated = false", text)
    with tempfile.NamedTemporaryFile("w", delete=False, suffix=".ini", newline="\n") as f:
        f.write(text)
    # adb cannot write into Android/data directly on Android 11+: go through /data/local/tmp.
    run("push", f.name, "/data/local/tmp/arkml_netplay.ini")
    run("shell", f"cp /data/local/tmp/arkml_netplay.ini {CONFIG} && rm /data/local/tmp/arkml_netplay.ini")
    os.unlink(f.name)
    print(f"Server set to {ip}. In the game: MODS -> Netplay -> JOIN.")


if __name__ == "__main__":
    main()
