"""UE4 .pak tool for ARK Mobile (UE 4.17, pak version 4: unencrypted, zlib or stored).

  python -I tools/pak.py list    <pak|obb> [filter]
  python -I tools/pak.py extract <pak|obb> <out_dir> [filter]      (filter = substring of the path)
  python -I tools/pak.py create  <out.pak> <src_dir> [--mount ../../../ShooterGame/Content/] [--store]

An .obb (zip with the pak stored inside, as the game ships it) is read in place.
`create` packs every file under <src_dir>; paths in the pak are relative to it and are mounted
under --mount (default: the game's content folder, so src_dir/Mods/X.uasset becomes
/Game/Mods/X). Files are zlib-compressed in 64 KB blocks unless --store is given.
"""
import hashlib
import os
import struct
import sys
import zlib

MAGIC = 0x5A6F12E1
VERSION = 4            # PakFile_Version_IndexEncryption (4.17)
COMPRESS_NONE, COMPRESS_ZLIB = 0, 1
BLOCK = 64 * 1024
FOOTER = 1 + 4 + 4 + 8 + 8 + 20


def read_fstring(d, p):
    n = struct.unpack_from("<i", d, p)[0]
    p += 4
    if n >= 0:
        return d[p:p + n - 1].decode("utf-8", "replace"), p + n
    return d[p:p - 2 * n - 2].decode("utf-16-le"), p - 2 * n


def write_fstring(s):
    try:
        b = s.encode("ascii") + b"\0"
        return struct.pack("<i", len(b)) + b
    except UnicodeEncodeError:
        b = s.encode("utf-16-le") + b"\0\0"
        return struct.pack("<i", -(len(b) // 2)) + b


class Entry:
    def __init__(self):
        self.name = ""
        self.offset = self.size = self.usize = 0
        self.method = COMPRESS_NONE
        self.sha1 = b"\0" * 20
        self.blocks = []          # (start, end), absolute offsets in the pak (version 4)
        self.encrypted = 0
        self.block_size = 0

    def serialize(self, offset_field=None):
        out = struct.pack("<qqqi", self.offset if offset_field is None else offset_field,
                          self.size, self.usize, self.method) + self.sha1
        if self.method != COMPRESS_NONE:
            out += struct.pack("<i", len(self.blocks)) + b"".join(struct.pack("<qq", a, b) for a, b in self.blocks)
        return out + struct.pack("<BI", self.encrypted, self.block_size)


class Pak:
    """A pak inside a file at byte `base` (0 for a .pak, the stored entry's offset in an .obb)."""

    def __init__(self, path):
        self.f = open(path, "rb")
        self.f.seek(0, 2)
        end = self.f.tell()
        self.base = 0
        if path.lower().endswith(".obb"):
            self.base, end = self._pak_in_zip(end)
        self.f.seek(end - FOOTER)
        enc, magic, ver, ioff, isz = struct.unpack("<BIIqq", self.f.read(25))
        if magic != MAGIC:
            sys.exit(f"{path}: not a pak (magic {magic:#x})")
        if enc:
            sys.exit(f"{path}: encrypted index is not supported")
        self.version = ver
        self.f.seek(self.base + ioff)
        d = self.f.read(isz)
        self.mount, p = read_fstring(d, 0)
        n = struct.unpack_from("<i", d, p)[0]
        p += 4
        self.entries = []
        for _ in range(n):
            e = Entry()
            e.name, p = read_fstring(d, p)
            e.offset, e.size, e.usize, e.method = struct.unpack_from("<qqqi", d, p)
            p += 28
            e.sha1 = d[p:p + 20]
            p += 20
            if ver >= 3:
                if e.method != COMPRESS_NONE:
                    nb = struct.unpack_from("<i", d, p)[0]
                    p += 4
                    e.blocks = [struct.unpack_from("<qq", d, p + 16 * i) for i in range(nb)]
                    p += 16 * nb
                e.encrypted, e.block_size = struct.unpack_from("<BI", d, p)
                p += 5
            self.entries.append(e)

    def _pak_in_zip(self, size):
        self.f.seek(max(0, size - 65536))
        tail = self.f.read()
        e = tail.rfind(b"PK\x05\x06")
        n, cdsize, cdoff = struct.unpack_from("<HII", tail, e + 10)
        self.f.seek(cdoff)
        cd = self.f.read(cdsize)
        p = 0
        for _ in range(n):
            meth, = struct.unpack_from("<H", cd, p + 10)
            csize, usize, nl, el, cl = struct.unpack_from("<IIHHH", cd, p + 20)
            lho, = struct.unpack_from("<I", cd, p + 42)
            name = cd[p + 46:p + 46 + nl].decode()
            p += 46 + nl + el + cl
            if name.endswith(".pak"):
                if meth != 0:
                    sys.exit("pak inside the obb is compressed")
                self.f.seek(lho)
                h = self.f.read(30)
                lnl, lel = struct.unpack_from("<HH", h, 26)
                start = lho + 30 + lnl + lel
                return start, start + usize
        sys.exit("no .pak inside the obb")

    def read(self, e):
        if e.encrypted:
            sys.exit(f"{e.name}: encrypted")
        if e.method == COMPRESS_NONE:
            hdr = len(e.serialize())
            self.f.seek(self.base + e.offset + hdr)
            return self.f.read(e.size)
        if e.method != COMPRESS_ZLIB:
            sys.exit(f"{e.name}: compression method {e.method} not supported")
        out = bytearray()
        for a, b in e.blocks:
            self.f.seek(self.base + a)
            out += zlib.decompress(self.f.read(b - a))
        return bytes(out[:e.usize])


def create(out_path, src, mount, compress):
    files = []
    for base, dirs, names in os.walk(src):
        dirs.sort()
        for n in sorted(names):
            full = os.path.join(base, n)
            files.append((os.path.relpath(full, src).replace(os.sep, "/"), full))
    with open(out_path, "wb") as out:
        entries = []
        for rel, full in files:
            data = open(full, "rb").read()
            e = Entry()
            e.name = rel
            e.offset = out.tell()
            e.usize = len(data)
            if compress and data:
                e.method = COMPRESS_ZLIB
                e.block_size = min(BLOCK, len(data))
                chunks = [zlib.compress(data[i:i + BLOCK], 9) for i in range(0, len(data), BLOCK)]
                payload = b"".join(chunks)
                e.blocks = [(0, 0)] * len(chunks)  # placeholder to size the header
                hdr_len = len(e.serialize())
                pos = e.offset + hdr_len
                e.blocks = []
                for c in chunks:
                    e.blocks.append((pos, pos + len(c)))
                    pos += len(c)
            else:
                e.method = COMPRESS_NONE
                payload = data
            e.size = len(payload)
            e.sha1 = hashlib.sha1(payload).digest()
            out.write(e.serialize(offset_field=0))  # the copy in front of the data has Offset 0
            out.write(payload)
            entries.append(e)
        index = write_fstring(mount) + struct.pack("<i", len(entries))
        for e in entries:
            index += write_fstring(e.name) + e.serialize()
        ioff = out.tell()
        out.write(index)
        out.write(struct.pack("<BIIqq", 0, MAGIC, VERSION, ioff, len(index)) + hashlib.sha1(index).digest())
    print(f"{out_path}: {len(entries)} file(s), mount {mount}")


def main():
    a = sys.argv[1:]
    if not a:
        sys.exit(__doc__)
    cmd = a[0]
    if cmd == "list" and len(a) >= 2:
        p = Pak(a[1])
        flt = a[2] if len(a) > 2 else ""
        print(f"version {p.version}, mount {p.mount}, {len(p.entries)} files")
        for e in p.entries:
            if flt in e.name:
                print(f"{e.usize:>10} {e.name}")
    elif cmd == "extract" and len(a) >= 3:
        p = Pak(a[1])
        flt = a[3] if len(a) > 3 else ""
        n = 0
        for e in p.entries:
            if flt not in e.name:
                continue
            dst = os.path.join(a[2], *e.name.split("/"))
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            with open(dst, "wb") as f:
                f.write(p.read(e))
            n += 1
        print(f"extracted {n} file(s) (mount {p.mount})")
    elif cmd == "create" and len(a) >= 3:
        mount = "../../../ShooterGame/Content/"
        if "--mount" in a:
            mount = a[a.index("--mount") + 1]
        create(a[1], a[2], mount, "--store" not in a)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
