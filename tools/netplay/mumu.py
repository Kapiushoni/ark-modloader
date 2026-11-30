"""Finds adb and the MuMu instance (or any adb device) that has ARK Mobile installed.

Used by netplay_relay.py and netplay_join.py. Works like the installer: MuMuManager.exe tells the
running instances and their adb ports; devices adb already knows (bridge mode, phones over USB)
and the usual MuMu ports are tried as well.
"""
import json
import os
import shutil
import subprocess
import sys

PKG = "com.studiowildcard.wardrumstudios.ark"
ROOTS = [os.path.join(os.environ.get("ProgramFiles", r"C:\Program Files"), "Netease"),
         os.path.join(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"), "Netease"),
         r"D:\Program Files\Netease", r"D:\Netease"]


def _walk_find(name, max_depth=4):
    for root in ROOTS:
        if not os.path.isdir(root):
            continue
        base = root.rstrip("\\/").count(os.sep)
        for d, dirs, files in os.walk(root):
            if d.count(os.sep) - base >= max_depth:
                dirs[:] = []
            if name in files:
                return os.path.join(d, name)
    return None


def find_manager():
    return _walk_find("MuMuManager.exe")


def find_adb(given=None):
    if given:
        return given
    mgr = find_manager()
    if mgr and os.path.exists(os.path.join(os.path.dirname(mgr), "adb.exe")):
        return os.path.join(os.path.dirname(mgr), "adb.exe")
    return _walk_find("adb.exe") or shutil.which("adb") or sys.exit(
        "adb not found. Is MuMu Player 12 installed? (or pass --adb path\\to\\adb.exe)")


def _run(args, timeout=15):
    try:
        return subprocess.run(args, capture_output=True, text=True, timeout=timeout)
    except (OSError, subprocess.TimeoutExpired):
        return None


def mumu_serials():
    """adb serials of the running MuMu instances (from MuMuManager), running first."""
    mgr = find_manager()
    if not mgr:
        return []
    r = _run([mgr, "info", "-v", "all"])
    try:
        data = json.loads(r.stdout) if r else {}
    except ValueError:
        return []
    items = [data] if "index" in data else [v for v in data.values() if isinstance(v, dict) and "index" in v]
    out = []
    for it in sorted(items, key=lambda x: (not x.get("is_android_started"), int(x["index"]))):
        if not it.get("is_android_started"):
            continue
        port = it.get("adb_port") or 16384 + 32 * int(it["index"])
        out.append((f"127.0.0.1:{port}", f"MuMu instance [{it['index']}] {it.get('name', '')}"))
    return out


def find_device(adb, given=None):
    """Returns the serial of the device that has the game, or exits with a clear message."""
    candidates = [(given, "--serial")] if given else []
    if not given:
        candidates += mumu_serials()
        r = _run([adb, "devices"])
        for line in (r.stdout.splitlines()[1:] if r else []):
            parts = line.split()
            if len(parts) >= 2 and parts[1] == "device":
                candidates.append((parts[0], "adb device"))
        candidates += [("127.0.0.1:16384", "default MuMu port"), ("127.0.0.1:7555", "old MuMu port")]
    seen, tried = set(), []
    for serial, what in candidates:
        if serial in seen:
            continue
        seen.add(serial)
        if ":" in serial:
            _run([adb, "connect", serial], timeout=8)
        st = _run([adb, "-s", serial, "get-state"], timeout=8)
        if not st or st.stdout.strip() != "device":
            tried.append(f"{serial} ({what}): no connection")
            continue
        pm = _run([adb, "-s", serial, "shell", f"pm path {PKG}"])
        if pm and "package:" in pm.stdout:
            print(f"device: {serial} ({what})", flush=True)
            return serial
        tried.append(f"{serial} ({what}): ARK is not installed there")
    msg = ["No emulator with ARK Mobile found over adb."]
    msg += ["  tried " + t for t in tried] or ["  no running MuMu instance found"]
    msg += ["Start MuMu with the game. In MuMu settings: Network bridge mode OFF.",
            "Or give the device: --serial 127.0.0.1:<adb port shown in MuMu Multi-instance Manager>"]
    sys.exit("\n".join(msg))
