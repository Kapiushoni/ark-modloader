"""Cooked UE 4.17 package reader / editor (.uasset + .uexp), for making mod assets without the editor.

  python -I tools/uasset.py info   <file.uasset>                 summary, names, imports, exports
  python -I tools/uasset.py props  <file.uasset> <export>        tagged properties of an export
  python -I tools/uasset.py set    <file.uasset> <export> <Property> <value> [<out.uasset>]

<export> is an export's object name (e.g. Default__Dodo_Character_BP_C, CharMoveComp) or its
1-based index. `set` changes a property of the export in place or adds it when the export does not
have it yet (Float/Int/Bool, and Struct Vector/Rotator values as "x,y,z"); the export map offsets
and sizes are fixed up. Writes <out> (+ .uexp), default: overwrite.
"""
import struct
import sys

TAG = 0x9E2A83C1


def _crc_tables():
    msb, refl = [], []
    for i in range(256):
        c = i << 24
        for _ in range(8):
            c = ((c << 1) ^ 0x04C11DB7) & 0xFFFFFFFF if c & 0x80000000 else (c << 1) & 0xFFFFFFFF
        msb.append(c)
        c = i
        for _ in range(8):
            c = (c >> 1) ^ 0xEDB88320 if c & 1 else c >> 1
        refl.append(c)
    return msb, refl


CRC_MSB, CRC_REFL = _crc_tables()


def strihash(s):  # FCrc::Strihash_DEPRECATED (name map: non case preserving hash)
    h = 0
    for ch in s:
        h = ((h >> 8) & 0x00FFFFFF) ^ CRC_MSB[(h ^ (ord(ch.upper()) & 0xFF)) & 0xFF]
    return h


def strcrc32(s):  # FCrc::StrCrc32 over 4-byte characters (name map: case preserving hash)
    c = 0xFFFFFFFF
    for ch in s:
        v = ord(ch)
        for _ in range(4):
            c = (c >> 8) ^ CRC_REFL[(c ^ v) & 0xFF]
            v >>= 8
    return c ^ 0xFFFFFFFF


class R:
    def __init__(self, data, pos=0):
        self.d = data
        self.p = pos

    def i32(self):
        v = struct.unpack_from("<i", self.d, self.p)[0]; self.p += 4; return v

    def u32(self):
        v = struct.unpack_from("<I", self.d, self.p)[0]; self.p += 4; return v

    def i64(self):
        v = struct.unpack_from("<q", self.d, self.p)[0]; self.p += 8; return v

    def u16(self):
        v = struct.unpack_from("<H", self.d, self.p)[0]; self.p += 2; return v

    def u8(self):
        v = self.d[self.p]; self.p += 1; return v

    def raw(self, n):
        v = self.d[self.p:self.p + n]; self.p += n; return v

    def fstr(self):
        n = self.i32()
        if n == 0:
            return ""
        if n > 0:
            s = self.d[self.p:self.p + n - 1].decode("latin1"); self.p += n; return s
        s = self.d[self.p:self.p - 2 * n - 2].decode("utf-16-le"); self.p += -2 * n; return s


class Package:
    def __init__(self, path):
        self.path = path
        self.head = bytearray(open(path, "rb").read())
        uexp = path[:-len(".uasset")] + ".uexp"
        self.uexp_path = uexp
        self.exp = bytearray(open(uexp, "rb").read())
        self.parse()

    # -------------------------------------------------------------- summary
    def parse(self):
        r = R(self.head)
        if r.u32() != TAG:
            sys.exit("not a package")
        self.legacy = r.i32()
        if self.legacy != -4:
            r.i32()  # LegacyUE3Version
        self.ver = r.i32()
        self.licensee = r.i32()
        if self.ver == 0:  # cooked "unversioned": the engine's own version (UE 4.17)
            self.ver = 513
        ncustom = r.i32()
        r.raw(ncustom * 20)
        self.total_header_off = r.p
        self.total_header = r.i32()
        r.fstr()  # FolderName
        self.flags = r.u32()
        # Positions of the summary's int32 offset fields (fixed up when the header grows).
        self.offset_fields = []
        self.name_count_pos = r.p
        self.name_count = r.i32(); self.offset_fields.append(r.p); self.name_off = r.i32()
        if self.ver >= 459:
            r.i32(); self.offset_fields.append(r.p); r.i32()  # gatherable text
        self.export_count = r.i32(); self.offset_fields.append(r.p); self.export_off = r.i32()
        self.import_count = r.i32(); self.offset_fields.append(r.p); self.import_off = r.i32()
        self.offset_fields.append(r.p); self.depends_off = r.i32()
        if self.ver >= 384:
            r.i32(); self.offset_fields.append(r.p); r.i32()  # soft package references
        if self.ver >= 510:
            self.offset_fields.append(r.p); r.i32()  # searchable names
        self.offset_fields.append(r.p); r.i32()  # thumbnail table
        r.raw(16)  # guid
        ngen = r.i32()
        r.raw(ngen * 8)
        if self.ver >= 336:
            r.u16(); r.u16(); r.u16(); r.u32(); r.fstr()
        if self.ver >= 444:
            r.u16(); r.u16(); r.u16(); r.u32(); r.fstr()
        r.u32()  # compression flags
        nchunks = r.i32()
        r.raw(nchunks * 16)
        r.u32()  # package source
        for _ in range(r.i32()):
            r.fstr()
        if self.legacy > -7:
            r.i32()
        self.offset_fields.append(r.p); r.i32()  # asset registry data
        self.bulk_off_pos = r.p
        self.bulk_off = r.i64()
        self.offset_fields.append(r.p); r.i32()  # world tile info
        if self.ver >= 278:
            r.raw(4 * r.i32())  # chunk ids
        if self.ver >= 507:
            r.i32(); self.offset_fields.append(r.p); r.i32()  # preload dependencies
        # names
        r.p = self.name_off
        self.names = []
        for _ in range(self.name_count):
            self.names.append(r.fstr())
            if self.ver >= 504:
                r.u32()
        self.names_end = r.p
        # imports
        r.p = self.import_off
        self.imports = []
        for _ in range(self.import_count):
            cp = self.name(r); cn = self.name(r); outer = r.i32(); on = self.name(r)
            self.imports.append((cp, cn, outer, on))
        # exports
        r.p = self.export_off
        self.exports = []
        for _ in range(self.export_count):
            e = {"pos": r.p}
            e["class"] = r.i32(); e["super"] = r.i32()
            if self.ver >= 508:
                e["template"] = r.i32()
            e["outer"] = r.i32()
            e["name"] = self.name(r)
            e["flags"] = r.u32()
            e["size_pos"] = r.p
            e["size"] = r.i64() if self.ver >= 511 else r.i32()
            e["off_pos"] = r.p
            e["off"] = r.i64() if self.ver >= 511 else r.i32()
            r.i32(); r.i32(); r.i32(); r.raw(16); r.u32()
            if self.ver >= 365:
                r.i32()
            if self.ver >= 485:
                r.i32()
            if self.ver >= 507:
                r.raw(20)
            self.exports.append(e)

    def name(self, r):
        i = r.i32(); n = r.i32()
        s = self.names[i] if 0 <= i < len(self.names) else f"<bad name {i}>"
        return s if n == 0 else f"{s}_{n - 1}"

    def name_index(self, s):
        if s not in self.names:
            self.add_name(s)
        return self.names.index(s)

    def add_name(self, s):
        """Appends a name to the name map; everything after it in the header moves."""
        b = s.encode("ascii") + b"\0"
        entry = struct.pack("<i", len(b)) + b + struct.pack("<HH", strihash(s) & 0xFFFF, strcrc32(s) & 0xFFFF)
        at, n = self.names_end, len(entry)
        self.head[at:at] = entry
        struct.pack_into("<i", self.head, self.name_count_pos, self.name_count + 1)
        for pos in self.offset_fields:
            v = struct.unpack_from("<i", self.head, pos)[0]
            if v >= at:
                struct.pack_into("<i", self.head, pos, v + n)
        struct.pack_into("<i", self.head, self.total_header_off, self.total_header + n)
        if self.bulk_off > 0:
            struct.pack_into("<q", self.head, self.bulk_off_pos, self.bulk_off + n)
        self.parse()  # re-read: export table positions moved
        fmt = "<q" if self.ver >= 511 else "<i"
        for e in self.exports:  # serial offsets count the header
            e["off"] += n
            struct.pack_into(fmt, self.head, e["off_pos"], e["off"])

    def obj(self, idx):
        if idx == 0:
            return "None"
        if idx < 0:
            return "Import:" + self.imports[-idx - 1][3]
        return "Export:" + self.exports[idx - 1]["name"]

    def data(self, e):
        start = e["off"] - self.total_header
        return start, start + e["size"]

    # -------------------------------------------------------------- tagged properties
    def props(self, e):
        start, end = self.data(e)
        r = R(self.exp, start)
        out = []
        none_pos = end
        while r.p < end:
            tag_pos = r.p
            n = self.name(r)
            if n == "None":
                none_pos = tag_pos
                break
            t = self.name(r)
            size = r.i32(); idx = r.i32()
            extra = None
            if t == "StructProperty":
                extra = self.name(r); r.raw(16)
            elif t == "BoolProperty":
                extra = r.u8()
            elif t in ("ByteProperty", "EnumProperty"):
                extra = self.name(r)
            elif t in ("ArrayProperty", "SetProperty"):
                extra = self.name(r)
            elif t == "MapProperty":
                extra = (self.name(r), self.name(r))
            if r.u8():
                r.raw(16)
            val_pos = r.p
            out.append({"name": n, "type": t, "size": size, "index": idx, "extra": extra,
                        "tag_pos": tag_pos, "val_pos": val_pos})
            r.p += size
        return out, none_pos  # where the "None" terminator starts (new tags go before it)

    def find_export(self, key):
        if key.isdigit():
            return self.exports[int(key) - 1]
        for e in self.exports:
            if e["name"] == key:
                return e
        sys.exit(f"no export named {key}")

    # -------------------------------------------------------------- editing
    def set_prop(self, e, pname, value):
        props, none_pos = self.props(e)
        for p in props:
            if p["name"] == pname and p["index"] == 0:
                self.exp[p["val_pos"]:p["val_pos"] + p["size"]] = self.encode(p["type"], p["extra"], value, p["size"])
                if p["type"] == "BoolProperty":
                    self.exp[p["val_pos"] - 2] = 1 if value.lower() in ("1", "true") else 0
                return "changed"
        key = e["name"]
        tag = self.make_tag(pname, value)  # may add names: the header moves, so look the export up again
        e = self.find_export(key)
        _, none_pos = self.props(e)
        self.exp[none_pos:none_pos] = tag
        self.grow(e, len(tag))
        return "added"

    def encode(self, t, extra, value, size):
        if t == "FloatProperty":
            return struct.pack("<f", float(value))
        if t == "IntProperty":
            return struct.pack("<i", int(value))
        if t == "BoolProperty":
            return b""
        if t == "StructProperty" and extra in ("Vector", "Rotator") and size == 12:
            return struct.pack("<3f", *[float(x) for x in value.split(",")])
        sys.exit(f"cannot set a {t} ({extra})")

    def fname(self, s):
        return struct.pack("<ii", self.name_index(s), 0)

    def make_tag(self, pname, value):
        # Type from the value's shape: "x,y,z" = Vector, true/false = Bool, '.' = Float, else Int.
        if "," in value:
            body = struct.pack("<3f", *[float(x) for x in value.split(",")])
            return (self.fname(pname) + self.fname("StructProperty") + struct.pack("<ii", len(body), 0) +
                    self.fname("Vector") + b"\0" * 16 + b"\0" + body)
        if value.lower() in ("true", "false"):
            return (self.fname(pname) + self.fname("BoolProperty") + struct.pack("<ii", 0, 0) +
                    bytes([value.lower() == "true"]) + b"\0")
        if "." in value:
            return self.fname(pname) + self.fname("FloatProperty") + struct.pack("<ii", 4, 0) + b"\0" + struct.pack("<f", float(value))
        return self.fname(pname) + self.fname("IntProperty") + struct.pack("<ii", 4, 0) + b"\0" + struct.pack("<i", int(value))

    def grow(self, e, n):
        """Export `e` became n bytes longer: fix its size, later exports' offsets and the bulk offset."""
        fmt = "<q" if self.ver >= 511 else "<i"
        e["size"] += n
        struct.pack_into(fmt, self.head, e["size_pos"], e["size"])
        for o in self.exports:
            if o["off"] > e["off"]:
                o["off"] += n
                struct.pack_into(fmt, self.head, o["off_pos"], o["off"])
        if self.bulk_off > 0:
            self.bulk_off += n
            struct.pack_into("<q", self.head, self.bulk_off_pos, self.bulk_off)

    def save(self, out):
        open(out, "wb").write(self.head)
        open(out[:-len(".uasset")] + ".uexp", "wb").write(self.exp)


def main():
    a = sys.argv[1:]
    if len(a) < 2:
        sys.exit(__doc__)
    pkg = Package(a[1])
    if a[0] == "info":
        print(f"legacy {pkg.legacy} ue4 {pkg.ver} header {pkg.total_header} names {pkg.name_count} "
              f"imports {pkg.import_count} exports {pkg.export_count} bulk {pkg.bulk_off}")
        for i, e in enumerate(pkg.exports, 1):
            print(f"  export {i:3} {e['name']:50} class {pkg.obj(e['class']):40} outer {pkg.obj(e['outer'])} size {e['size']}")
    elif a[0] == "props" and len(a) >= 3:
        e = pkg.find_export(a[2])
        props, _ = pkg.props(e)
        for p in props:
            v = ""
            if p["type"] == "FloatProperty":
                v = struct.unpack_from("<f", pkg.exp, p["val_pos"])[0]
            elif p["type"] == "IntProperty":
                v = struct.unpack_from("<i", pkg.exp, p["val_pos"])[0]
            elif p["type"] == "BoolProperty":
                v = bool(p["extra"])
            elif p["type"] == "StructProperty" and p["size"] == 12:
                v = struct.unpack_from("<3f", pkg.exp, p["val_pos"])
            elif p["type"] == "ObjectProperty":
                v = pkg.obj(struct.unpack_from("<i", pkg.exp, p["val_pos"])[0])
            print(f"  {p['name']}[{p['index']}] {p['type']}{'(' + str(p['extra']) + ')' if p['extra'] not in (None, 0, 1) else ''} = {v}")
    elif a[0] == "set" and len(a) >= 5:
        e = pkg.find_export(a[2])
        what = pkg.set_prop(e, a[3], a[4])
        out = a[5] if len(a) > 5 else a[1]
        pkg.save(out)
        print(f"{a[3]} {what} on {e['name']} -> {out}")
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
