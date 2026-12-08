package com.ambermodding.installer;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;

/**
 * Adds or removes a DT_NEEDED entry of a 64-bit little-endian ELF shared library (the game's
 * libgnustl_shared.so), so the system linker loads the mod loader together with it.
 *
 * Adding: the string table is copied to the end of the file with the new name appended and
 * mapped by a new PT_LOAD segment (the PT_NOTE program header is reused for it: the linker does not
 * need notes); DT_STRTAB / DT_STRSZ point at the copy and the DT_NEEDED goes first in the dynamic
 * section (the entries move down into a spare DT_NULL).
 * Removing takes the entry out and leaves the rest as it is (also for files patched with LIEF by the
 * PC installer).
 */
public final class ElfPatch {
    private static final int PT_LOAD = 1, PT_DYNAMIC = 2, PT_NOTE = 4;
    private static final long DT_NULL = 0, DT_NEEDED = 1, DT_STRTAB = 5, DT_STRSZ = 10;
    private static final long ALIGN = 0x10000;  // fine for 4 KB and 16 KB pages

    public static final class ElfException extends Exception {
        ElfException(String m) { super(m); }
    }

    private static final class Phdr {
        int index, type;
        long offset, vaddr, filesz, memsz;
    }

    private final byte[] data;
    private final ByteBuffer b;
    private Phdr[] phdrs;
    private Phdr dynamic;
    private long phoff;
    private int phentsize;

    private ElfPatch(byte[] data) throws ElfException {
        this.data = data;
        b = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN);
        if (data.length < 64 || data[0] != 0x7f || data[1] != 'E' || data[2] != 'L' || data[3] != 'F')
            throw new ElfException("not an ELF file");
        if (data[4] != 2 || data[5] != 1) throw new ElfException("not a 64-bit little-endian ELF");
        phoff = b.getLong(0x20);
        phentsize = b.getShort(0x36) & 0xffff;
        int phnum = b.getShort(0x38) & 0xffff;
        if (phentsize < 56 || phoff + (long) phnum * phentsize > data.length) throw new ElfException("bad program headers");
        phdrs = new Phdr[phnum];
        for (int i = 0; i < phnum; i++) {
            int o = (int) (phoff + (long) i * phentsize);
            Phdr p = new Phdr();
            p.index = i;
            p.type = b.getInt(o);
            p.offset = b.getLong(o + 8);
            p.vaddr = b.getLong(o + 16);
            p.filesz = b.getLong(o + 32);
            p.memsz = b.getLong(o + 40);
            phdrs[i] = p;
            if (p.type == PT_DYNAMIC) dynamic = p;
        }
        if (dynamic == null || dynamic.offset + dynamic.filesz > data.length) throw new ElfException("no dynamic section");
    }

    private int dynCount() { return (int) (dynamic.filesz / 16); }
    private long dynTag(int i) { return b.getLong((int) dynamic.offset + i * 16); }
    private long dynVal(int i) { return b.getLong((int) dynamic.offset + i * 16 + 8); }
    private void setDyn(int i, long tag, long val) {
        b.putLong((int) dynamic.offset + i * 16, tag);
        b.putLong((int) dynamic.offset + i * 16 + 8, val);
    }

    private long dynFind(long tag) throws ElfException {
        for (int i = 0; i < dynCount() && dynTag(i) != DT_NULL; i++)
            if (dynTag(i) == tag) return dynVal(i);
        throw new ElfException("dynamic tag " + tag + " missing");
    }

    private long fileOffset(long vaddr) throws ElfException {
        for (Phdr p : phdrs)
            if (p.type == PT_LOAD && vaddr >= p.vaddr && vaddr < p.vaddr + p.filesz) return p.offset + (vaddr - p.vaddr);
        throw new ElfException("address 0x" + Long.toHexString(vaddr) + " is not in the file");
    }

    private String string(long strtabOff, long strsz, long index) {
        if (index < 0 || index >= strsz) return "";
        int start = (int) (strtabOff + index), end = start;
        while (end < data.length && data[end] != 0) end++;
        return new String(data, start, end - start, StandardCharsets.UTF_8);
    }

    private int findNeeded(String lib) throws ElfException {
        long strOff = fileOffset(dynFind(DT_STRTAB)), strsz = dynFind(DT_STRSZ);
        for (int i = 0; i < dynCount() && dynTag(i) != DT_NULL; i++)
            if (dynTag(i) == DT_NEEDED && string(strOff, strsz, dynVal(i)).equals(lib)) return i;
        return -1;
    }

    public static boolean hasNeeded(byte[] elf, String lib) throws ElfException {
        return new ElfPatch(elf).findNeeded(lib) >= 0;
    }

    /** A patched copy, or the same array if the library is already needed. */
    public static byte[] addNeeded(byte[] elf, String lib) throws ElfException {
        ElfPatch in = new ElfPatch(elf);
        if (in.findNeeded(lib) >= 0) return elf;
        // a DT_NULL to turn into the new entry, and one more to end the list
        int used = 0;
        while (used < in.dynCount() && in.dynTag(used) != DT_NULL) used++;
        if (used + 2 > in.dynCount()) throw new ElfException("no free dynamic entry");
        Phdr note = null;
        for (Phdr p : in.phdrs) if (p.type == PT_NOTE) { note = p; break; }
        if (note == null) throw new ElfException("no free program header");

        long oldStrVaddr = in.dynFind(DT_STRTAB), oldStrsz = in.dynFind(DT_STRSZ);
        long oldStrOff = in.fileOffset(oldStrVaddr);
        byte[] name = lib.getBytes(StandardCharsets.UTF_8);
        long newStrsz = oldStrsz + name.length + 1;

        long end = 0, fileEnd = 0;
        for (Phdr p : in.phdrs)
            if (p.type == PT_LOAD) {
                end = Math.max(end, p.vaddr + p.memsz);
                fileEnd = Math.max(fileEnd, p.offset + p.filesz);
            }
        // The copy goes right after the loaded part of the file, page-aligned; what follows (symbols,
        // section headers) moves down by whole pages. Intel's ARM translator on emulators refuses a
        // segment placed after the section headers, and an unaligned one.
        long newOff = (fileEnd + 0xfffL) & ~0xfffL;
        long newVaddr = ((end + ALIGN - 1) & ~(ALIGN - 1)) + (newOff % ALIGN);
        long tail = ((newOff + newStrsz + 0xfffL) & ~0xfffL) + (fileEnd & 0xfffL);
        long delta = tail - fileEnd;

        byte[] out = new byte[(int) (elf.length + delta)];
        System.arraycopy(elf, 0, out, 0, (int) fileEnd);
        System.arraycopy(elf, (int) oldStrOff, out, (int) newOff, (int) oldStrsz);
        System.arraycopy(name, 0, out, (int) (newOff + oldStrsz), name.length);  // the final 0 is already there
        System.arraycopy(elf, (int) fileEnd, out, (int) tail, (int) (elf.length - fileEnd));
        shiftTail(out, fileEnd, delta);

        ElfPatch o = new ElfPatch(out);
        // The new PT_LOAD goes right after the last one (the PT_NOTE's slot is freed by moving the
        // headers between them): Intel's ARM translator on emulators wants the loads together.
        int lastLoad = -1;
        for (Phdr p : in.phdrs) if (p.type == PT_LOAD) lastLoad = p.index;
        int slot = note.index;
        if (note.index > lastLoad + 1) {
            for (int i = note.index; i > lastLoad + 1; i--)
                System.arraycopy(out, (int) (o.phoff + (long) (i - 1) * o.phentsize), out, (int) (o.phoff + (long) i * o.phentsize), o.phentsize);
            slot = lastLoad + 1;
        } else if (note.index < lastLoad) {
            for (int i = note.index; i < lastLoad; i++)
                System.arraycopy(out, (int) (o.phoff + (long) (i + 1) * o.phentsize), out, (int) (o.phoff + (long) i * o.phentsize), o.phentsize);
            slot = lastLoad;
        }
        int ph = (int) (o.phoff + (long) slot * o.phentsize);
        o.b.putInt(ph, PT_LOAD);
        o.b.putInt(ph + 4, 4);             // PF_R
        o.b.putLong(ph + 8, newOff);
        o.b.putLong(ph + 16, newVaddr);
        o.b.putLong(ph + 24, newVaddr);
        o.b.putLong(ph + 32, newStrsz);
        o.b.putLong(ph + 40, newStrsz);
        o.b.putLong(ph + 48, ALIGN);
        for (int i = 0; i < used; i++) {
            if (o.dynTag(i) == DT_STRTAB) o.setDyn(i, DT_STRTAB, newVaddr);
            else if (o.dynTag(i) == DT_STRSZ) o.setDyn(i, DT_STRSZ, newStrsz);
        }
        o.moveDynstrSection(newOff, newVaddr, newStrsz);
        // first in the list, like LIEF does: the loader is loaded before the C runtime libraries
        // (Intel's ARM translator on emulators fails to load the library otherwise)
        for (int i = used; i > 0; i--) o.setDyn(i, o.dynTag(i - 1), o.dynVal(i - 1));
        o.setDyn(0, DT_NEEDED, oldStrsz);
        return out;
    }

    /** File offsets at or after `from` (section headers, sections, other program headers) move by delta. */
    private static void shiftTail(byte[] out, long from, long delta) throws ElfException {
        ByteBuffer b = ByteBuffer.wrap(out).order(ByteOrder.LITTLE_ENDIAN);
        long phoff = b.getLong(0x20);
        int phentsize = b.getShort(0x36) & 0xffff, phnum = b.getShort(0x38) & 0xffff;
        for (int i = 0; i < phnum; i++) {
            int ph = (int) (phoff + (long) i * phentsize);
            if (b.getInt(ph) != PT_LOAD && b.getLong(ph + 8) >= from && b.getLong(ph + 32) > 0)
                b.putLong(ph + 8, b.getLong(ph + 8) + delta);
        }
        long shoff = b.getLong(0x28);
        if (shoff == 0) return;
        if (shoff >= from) b.putLong(0x28, shoff += delta);
        int shentsize = b.getShort(0x3a) & 0xffff, shnum = b.getShort(0x3c) & 0xffff;
        if (shentsize < 64 || shoff + (long) shnum * shentsize > out.length) throw new ElfException("bad section headers");
        for (int i = 0; i < shnum; i++) {
            int sh = (int) (shoff + (long) i * shentsize);
            if (b.getInt(sh + 4) == 8) continue;  // SHT_NOBITS: no file data
            if (b.getLong(sh + 24) >= from) b.putLong(sh + 24, b.getLong(sh + 24) + delta);
        }
    }

    /**
     * Android's linker (10+) reads the names of DT_NEEDED through the section headers: the string
     * table section of .dynamic (its sh_link) must describe the new copy too.
     */
    private void moveDynstrSection(long off, long addr, long size) throws ElfException {
        long shoff = b.getLong(0x28);
        int shentsize = b.getShort(0x3a) & 0xffff, shnum = b.getShort(0x3c) & 0xffff;
        if (shoff == 0 || shnum == 0) return;  // no section headers: nothing reads them
        if (shentsize < 64 || shoff + (long) shnum * shentsize > data.length) throw new ElfException("bad section headers");
        for (int i = 0; i < shnum; i++) {
            int sh = (int) (shoff + (long) i * shentsize);
            if (b.getInt(sh + 4) != 6) continue;  // SHT_DYNAMIC
            int link = b.getInt(sh + 40);
            if (link <= 0 || link >= shnum) throw new ElfException("bad .dynamic link");
            int str = (int) (shoff + (long) link * shentsize);
            b.putLong(str + 16, addr);
            b.putLong(str + 24, off);
            b.putLong(str + 32, size);
            return;
        }
    }

    /** A copy without the DT_NEEDED entry, or the same array if there is none. */
    public static byte[] removeNeeded(byte[] elf, String lib) throws ElfException {
        ElfPatch in = new ElfPatch(elf);
        int at = in.findNeeded(lib);
        if (at < 0) return elf;
        byte[] out = elf.clone();
        ElfPatch o = new ElfPatch(out);
        int n = o.dynCount();
        for (int i = at; i + 1 < n; i++) o.setDyn(i, o.dynTag(i + 1), o.dynVal(i + 1));
        o.setDyn(n - 1, DT_NULL, 0);
        return out;
    }
}
