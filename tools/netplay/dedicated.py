"""ArkModLoader dedicated server: the game in MuMu runs only as the server of the island.

Turns on Netplay's dedicated mode (config.ini of the netplay mod: the game hosts the island by
itself at the main menu, plays no survivor, draws no world and saves every few minutes), starts
the UDP relay for players (as netplay_relay.py) and keeps the game running: if it stops or
crashes, it is started again. The server's messages (players joining and leaving, saves) are
shown here from the loader's log.

    python dedicated.py [--map M_TheIsland] [--max-players 10] [--save-minutes 10] [--port 7777]
                        [--adb ADB] [--serial SERIAL]

Ctrl+C stops the relay and switches dedicated mode off for the next start of the game; the game
itself keeps running (its island is saved every --save-minutes; quit it from MuMu when you like).
"""
import argparse
import os
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mumu import find_adb, find_device  # noqa: E402
from netplay_relay import serve, start_tunnel  # noqa: E402

PKG = "com.studiowildcard.wardrumstudios.ark"
MODS = f"/sdcard/Android/data/{PKG}/files/ArkMods"
CONFIG = f"{MODS}/netplay/config.ini"
LOG = f"{MODS}/loader.log"


def shell(a, serial, cmd):
    return subprocess.run([a, "-s", serial, "shell", cmd], capture_output=True, text=True,
                          encoding="utf-8", errors="replace").stdout


def set_config(a, serial, values):
    """Writes key = value lines into the netplay config.ini (other lines are kept)."""
    keys = "|".join(values)
    lines = "".join(f"echo '{k} = {v}' >> {CONFIG}.tmp; " for k, v in values.items())
    shell(a, serial, f"grep -v -E '^({keys}) *=' {CONFIG} > {CONFIG}.tmp; {lines}mv {CONFIG}.tmp {CONFIG}")


def game_pid(a, serial):
    return shell(a, serial, f"pidof {PKG}").strip()


def start_game(a, serial):
    shell(a, serial, f"monkey -p {PKG} -c android.intent.category.LAUNCHER 1")


def main():
    ap = argparse.ArgumentParser(description="Run ARK Mobile in MuMu as a dedicated server.")
    ap.add_argument("--map", default="M_TheIsland")
    ap.add_argument("--max-players", type=int, default=10)
    ap.add_argument("--save-minutes", type=float, default=10)
    ap.add_argument("--port", type=int, default=7777)
    ap.add_argument("--adb")
    ap.add_argument("--serial", help="adb serial of the emulator (found automatically)")
    args = ap.parse_args()
    a = find_adb(args.adb)
    serial = find_device(a, args.serial)

    if "dedicated" not in shell(a, serial, f"cat {CONFIG} 2>/dev/null") and \
            not shell(a, serial, f"ls {MODS}/netplay/mod.json 2>/dev/null").strip():
        sys.exit("The Netplay mod is not installed in this emulator: install ArkModLoader first (install.bat).")
    set_config(a, serial, {"dedicated": "true", "map": args.map, "max_players": args.max_players,
                           "save_minutes": args.save_minutes})
    print(f"server: {args.map}, up to {args.max_players} players, saved every {args.save_minutes:g} min", flush=True)

    # A running game has read its settings already: start it again in dedicated mode.
    if game_pid(a, serial):
        print("server: restarting the game in dedicated mode", flush=True)
        shell(a, serial, f"am force-stop {PKG}")
        time.sleep(2)
    start_tunnel(a, serial)
    threading.Thread(target=serve, args=(args.port, serial), daemon=True).start()

    seen = 0      # lines of the loader's log already looked at
    pid = ""
    restarts = 0
    try:
        while True:
            now = game_pid(a, serial)
            if not now:
                if restarts:
                    print(time.strftime("%H:%M:%S") + " server: the game stopped, starting it again", flush=True)
                restarts += 1
                start_game(a, serial)
                time.sleep(20)
                continue
            if now != pid:  # a new run of the game writes a new log
                pid, seen = now, 0
            lines = shell(a, serial, f"tail -n +{seen + 1} {LOG} 2>/dev/null").splitlines()
            seen += len(lines)
            for line in lines:
                if "[netplay]" in line or " ERROR " in line or ("crash" in line.lower() and "handler installed" not in line):
                    print(line.replace("[netplay] netplay: ", ""), flush=True)
            time.sleep(5)
    except KeyboardInterrupt:
        set_config(a, serial, {"dedicated": "false"})
        print("\nserver: relay stopped; dedicated mode is off for the next start of the game", flush=True)


if __name__ == "__main__":
    main()
