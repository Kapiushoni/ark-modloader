"""PC side of the ArkModLoader netplay tunnel.

The game hosting the session runs inside MuMu, behind the emulator's NAT, so other players cannot
reach its UDP port. This script listens on UDP <port> on every network card of the PC (LAN, Radmin
VPN, ZeroTier, ...) and carries each player's datagrams over its own TCP connection through
`adb forward` to udptun inside the emulator, which hands them to the game on UDP 7777.

    python netplay_relay.py [--adb ADB] [--serial SERIAL] [--port 7777]
"""
import argparse
import os
import socket
import struct
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from mumu import find_adb, find_device  # noqa: E402

TUN_PORT = 7778
DEVICE_TUN = "/data/local/tmp/arkml_udptun"


def adb(a, serial, *args, check=True):
    return subprocess.run([a, "-s", serial, *args], capture_output=True, text=True, check=check)


def start_tunnel(a, serial):
    here = os.path.dirname(os.path.abspath(__file__))
    abi = adb(a, serial, "shell", "getprop ro.product.cpu.abi").stdout.strip()
    binary = os.path.join(here, "udptun-x86_64" if abi.startswith("x86") else "udptun-arm64")
    # The island save is changed by hosting (new player entries; the host's own single-player
    # character is not recognised in a network session): keep a copy of it on every start.
    stamp = time.strftime("%Y%m%d-%H%M%S")
    pkg = "com.studiowildcard.wardrumstudios.ark"
    r = adb(a, serial, "shell", f"su -c 'mkdir -p /sdcard/ArkSaveBackups && cp -r /data/data/{pkg}/files/ShooterGame/Saved/SavedArksLocal /sdcard/ArkSaveBackups/{stamp}'", check=False)
    print(f"save backup: /sdcard/ArkSaveBackups/{stamp}" if r.returncode == 0 else "save backup FAILED (root?)", flush=True)
    adb(a, serial, "push", binary, DEVICE_TUN)
    adb(a, serial, "shell", f"chmod 755 {DEVICE_TUN}; pkill -f arkml_udptun", check=False)
    # nohup + background so it outlives this adb shell
    adb(a, serial, "shell", f"nohup {DEVICE_TUN} {TUN_PORT} 7777 >/data/local/tmp/arkml_udptun.log 2>&1 &")
    adb(a, serial, "forward", f"tcp:{TUN_PORT}", f"tcp:{TUN_PORT}")
    time.sleep(0.5)


class Client:
    def __init__(self, addr, udp):
        self.addr, self.udp, self.last = addr, udp, time.time()
        self.tcp = socket.create_connection(("127.0.0.1", TUN_PORT))
        self.tcp.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.alive = True
        threading.Thread(target=self.pump, daemon=True).start()

    def send(self, data):
        self.last = time.time()
        self.tcp.sendall(struct.pack(">H", len(data)) + data)

    def pump(self):  # game -> player
        buf = b""
        try:
            while True:
                chunk = self.tcp.recv(65536)
                if not chunk:
                    break
                buf += chunk
                while len(buf) >= 2:
                    n = struct.unpack(">H", buf[:2])[0]
                    if len(buf) < 2 + n:
                        break
                    self.udp.sendto(buf[2:2 + n], self.addr)
                    buf = buf[2 + n:]
        except OSError:
            pass
        self.alive = False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--adb")
    ap.add_argument("--serial", help="adb serial of the emulator (found automatically)")
    ap.add_argument("--port", type=int, default=7777)
    args = ap.parse_args()
    a = find_adb(args.adb)
    args.serial = find_device(a, args.serial)
    start_tunnel(a, args.serial)
    serve(args.port, args.serial)


def serve(port, serial):
    """Carries players' datagrams between UDP `port` on this PC and the tunnel; never returns."""
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    udp.bind(("0.0.0.0", port))
    print(f"relay: UDP {port} on this PC -> game in {serial}. Keep this window open while hosting.", flush=True)
    for name, ips in host_ips():
        print(f"  friends connect to {ips}  ({name})", flush=True)
    clients = {}
    while True:
        data, addr = udp.recvfrom(65535)
        c = clients.get(addr)
        if c is None or not c.alive:
            try:
                c = clients[addr] = Client(addr, udp)
                print(f"relay: player {addr[0]}:{addr[1]} connected", flush=True)
            except OSError as e:
                print(f"relay: tunnel not reachable ({e}); is the emulator running?")
                continue
        try:
            c.send(data)
        except OSError:
            c.alive = False
        for k in [k for k, v in clients.items() if not v.alive or time.time() - v.last > 60]:
            clients.pop(k).tcp.close()
            print(f"relay: player {k[0]}:{k[1]} gone", flush=True)


def host_ips():
    out = []
    try:
        for ip in socket.gethostbyname_ex(socket.gethostname())[2]:
            if not ip.startswith("127."):
                out.append(("Radmin VPN" if ip.startswith("26.") else "network", ip))
    except OSError:
        pass
    return out


if __name__ == "__main__":
    main()
