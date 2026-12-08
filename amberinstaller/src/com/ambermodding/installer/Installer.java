package com.ambermodding.installer;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.os.Build;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Installs ArkModLoader from its Magisk-module zip (loader/libarkmodloader.so, mods/bundle.tar,
 * VERSION, zygisk/...), in one of two ways:
 *  - module: Magisk / KernelSU / APatch with Zygisk install the zip as a module (needs a reboot);
 *  - direct: root without Zygisk (emulators): the loader goes next to the game's libraries and the
 *    game's libgnustl_shared.so gets a DT_NEEDED on it; the bundled mods go to
 *    <game data>/files/arkml_bundle, where the loader picks them up at start.
 */
final class Installer {
    static final String GAME = "com.studiowildcard.wardrumstudios.ark";
    static final long GAME_VERSION = 152;  // ARK Mobile 2.0.29
    static final String LOADER = "libarkmodloader.so";
    static final String MODULE_ID = "arkmodloader";

    interface Log { void line(String text); }

    enum Manager { MAGISK, KERNELSU, APATCH }

    /** What is on the device. */
    static final class Status {
        boolean root;
        boolean game;
        long gameVersion;
        String libDir, dataDir;
        int gameUid;
        Manager manager;
        boolean zygisk;
        String moduleVersion;          // installed (or waiting for a reboot)
        boolean modulePending, moduleRemoving, moduleDisabled;
        boolean directPatched, directLib;
        String directVersion;          // from the bundle marker, else from loader.log
        boolean viaModule() { return manager != null && zygisk; }
        boolean installed() { return moduleVersion != null && !moduleRemoving || directPatched && directLib; }
        String installedVersion() {
            if (moduleVersion != null && !moduleRemoving) return plainVersion(moduleVersion);
            return directPatched && directLib ? directVersion : null;
        }
    }

    private final Context ctx;
    private final Log log;

    Installer(Context ctx, Log log) {
        this.ctx = ctx;
        this.log = log;
    }

    private String s(int id, Object... args) { return ctx.getString(id, args); }

    static String plainVersion(String v) {
        if (v == null) return null;
        v = v.trim();
        return v.startsWith("v") || v.startsWith("V") ? v.substring(1) : v;
    }

    /** a < b: negative. "1.10.0" > "1.9.2". */
    static int compareVersions(String a, String b) {
        String[] x = plainVersion(a).split("[.\\-]"), y = plainVersion(b).split("[.\\-]");
        for (int i = 0; i < Math.max(x.length, y.length); i++) {
            int p = i < x.length ? num(x[i]) : 0, q = i < y.length ? num(y[i]) : 0;
            if (p != q) return p < q ? -1 : 1;
        }
        return 0;
    }

    private static int num(String s) {
        try { return Integer.parseInt(s.replaceAll("[^0-9].*", "")); } catch (NumberFormatException e) { return 0; }
    }

    // ------------------------------------------------------------------ status
    Status status() {
        Status st = new Status();
        PackageManager pm = ctx.getPackageManager();
        try {
            PackageInfo pi = pm.getPackageInfo(GAME, 0);
            ApplicationInfo ai = pi.applicationInfo;
            st.game = true;
            st.gameVersion = Build.VERSION.SDK_INT >= 28 ? pi.getLongVersionCode() : pi.versionCode;
            st.libDir = ai.nativeLibraryDir;
            st.dataDir = ai.dataDir;
            st.gameUid = ai.uid;
        } catch (PackageManager.NameNotFoundException e) {
            st.game = false;
        }
        StringBuilder sh = new StringBuilder()
                .append("echo ROOT=$(id -u)\n")
                .append("command -v magisk >/dev/null 2>&1 && echo MAGISK=1\n")
                .append("[ -x /data/adb/ksud ] && echo KSU=1\n")
                .append("[ -x /data/adb/apd ] && echo APATCH=1\n")
                .append("magisk --sqlite \"SELECT value FROM settings WHERE key='zygisk'\" 2>/dev/null | grep -q 'value=1' && echo ZYGISK=1\n")
                .append("[ -d /data/adb/modules/zygisksu ] && [ ! -f /data/adb/modules/zygisksu/disable ] && echo ZYGISK=1\n")
                .append("M=/data/adb/modules/" + MODULE_ID + "; U=/data/adb/modules_update/" + MODULE_ID + "\n")
                .append("[ -f $U/module.prop ] && echo MODULE_PENDING=1 && grep -m1 '^version=' $U/module.prop | sed 's/^/MODULE_/'\n")
                .append("[ -f $U/module.prop ] || grep -m1 '^version=' $M/module.prop 2>/dev/null | sed 's/^/MODULE_/'\n")
                .append("[ -f $M/remove ] && echo MODULE_REMOVE=1\n")
                .append("[ -f $M/disable ] && echo MODULE_DISABLED=1\n");
        if (st.game) {
            sh.append("[ -f ").append(Root.q(st.libDir + "/" + LOADER)).append(" ] && echo DIRECT_LIB=1\n")
              .append("cat ").append(Root.q(st.dataDir + "/files/arkml_bundle/VERSION"))
              .append(" 2>/dev/null | head -1 | sed 's/^/DIRECT_VERSION=/'\n")
              .append("grep -m1 -o 'ArkModLoader [0-9][0-9.]* |' /sdcard/Android/data/" + GAME + "/files/ArkMods/loader.log 2>/dev/null")
              .append(" | sed 's/ArkModLoader \\([0-9.]*\\).*/LOG_VERSION=\\1/'\n");
        }
        Map<String, String> v = new HashMap<>();
        for (String line : Root.run(sh.toString()).out.split("\n")) {
            int eq = line.indexOf('=');
            if (eq > 0) v.put(line.substring(0, eq).trim(), line.substring(eq + 1).trim());
        }
        st.root = "0".equals(v.get("ROOT"));
        if (!st.root) return st;
        if (v.containsKey("KSU")) st.manager = Manager.KERNELSU;
        else if (v.containsKey("APATCH")) st.manager = Manager.APATCH;
        else if (v.containsKey("MAGISK")) st.manager = Manager.MAGISK;
        st.zygisk = v.containsKey("ZYGISK");
        st.moduleVersion = v.get("MODULE_version");
        st.modulePending = v.containsKey("MODULE_PENDING");
        st.moduleRemoving = v.containsKey("MODULE_REMOVE");
        st.moduleDisabled = v.containsKey("MODULE_DISABLED");
        st.directLib = v.containsKey("DIRECT_LIB");
        if (st.game) {  // the string may stay in the file after an uninstall: look at the dynamic section
            byte[] gnustl = Root.read(st.libDir + "/libgnustl_shared.so");
            try {
                st.directPatched = gnustl != null && ElfPatch.hasNeeded(gnustl, LOADER);
            } catch (ElfPatch.ElfException e) {
                st.directPatched = false;
            }
        }
        st.directVersion = v.containsKey("DIRECT_VERSION") ? v.get("DIRECT_VERSION") : v.get("LOG_VERSION");
        return st;
    }

    // ------------------------------------------------------------------ install
    /** Checks a release zip; returns its version. */
    static String zipVersion(File zip) throws IOException {
        try (ZipFile z = new ZipFile(zip)) {
            if (z.getEntry("loader/" + LOADER) == null) throw new IOException("loader/" + LOADER + " missing");
            return new String(entry(z, "VERSION"), StandardCharsets.UTF_8).trim();
        }
    }

    private static byte[] entry(ZipFile z, String name) throws IOException {
        ZipEntry e = z.getEntry(name);
        if (e == null) throw new IOException(name + " missing");
        try (InputStream in = z.getInputStream(e)) { return Root.readAll(in); }
    }

    void install(File zip, Status st) throws Exception {
        if (!st.root) throw new IOException(s(R.string.err_no_root));
        String ver = zipVersion(zip);
        log.line(s(R.string.log_installing, ver));
        if (st.viaModule()) {
            if (st.directPatched) uninstallDirect(st);  // never both: the loader would load twice
            installModule(zip, st);
        } else {
            if (!st.game) throw new IOException(s(R.string.err_no_game));
            installDirect(zip, ver, st);
        }
    }

    private void installModule(File zip, Status st) throws IOException {
        String cmd;
        switch (st.manager) {
            case KERNELSU: cmd = "/data/adb/ksud module install "; break;
            case APATCH: cmd = "/data/adb/apd module install "; break;
            default: cmd = "magisk --install-module "; break;
        }
        Root.Result r = Root.run(cmd + Root.q(zip.getAbsolutePath()));
        for (String l : r.out.split("\n")) if (!l.trim().isEmpty()) log.line("  " + l.trim());
        if (!r.ok()) throw new IOException(s(R.string.err_module, r.code));
        log.line(s(R.string.log_reboot_needed));
    }

    private static final class Owner {
        String ids, context;
    }

    /** Owner and SELinux context of a file, to give our copies the same. */
    private static Owner ownerOf(String path) throws IOException {
        Root.Result r = Root.run("stat -c '%u:%g' " + Root.q(path) + " && ls -Zd " + Root.q(path));
        String[] lines = r.out.split("\n");
        if (!r.ok() || lines.length < 2) throw new IOException("stat " + path + ": " + r.out);
        Owner o = new Owner();
        o.ids = lines[0].trim();
        for (String t : lines[1].trim().split("\\s+")) if (t.startsWith("u:")) o.context = t;
        if (o.context == null) throw new IOException("no SELinux context for " + path + ": " + lines[1]);
        return o;
    }

    private File stage() throws IOException {
        File dir = new File(ctx.getCacheDir(), "stage");
        if (dir.exists()) for (File f : dir.listFiles()) f.delete();
        if (!dir.exists() && !dir.mkdirs()) throw new IOException("cannot create " + dir);
        return dir;
    }

    private static void write(File f, byte[] data) throws IOException {
        File parent = f.getParentFile();
        if (parent != null && !parent.exists() && !parent.mkdirs()) throw new IOException("cannot create " + parent);
        try (FileOutputStream o = new FileOutputStream(f)) { o.write(data); }
    }

    private static byte[] readFile(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) { return Root.readAll(in); }
    }

    private File backupFile(Status st) {
        return new File(ctx.getFilesDir(), "backup/" + st.gameVersion + "/libgnustl_shared.so");
    }

    private void installDirect(File zip, String ver, Status st) throws Exception {
        byte[] loader, tar;
        try (ZipFile z = new ZipFile(zip)) {
            loader = entry(z, "loader/" + LOADER);
            tar = entry(z, "mods/bundle.tar");
        }
        Root.run("am force-stop " + GAME);
        String gnustl = st.libDir + "/libgnustl_shared.so";
        byte[] current = Root.read(gnustl);
        if (current == null || current.length == 0) throw new IOException(s(R.string.err_read_game, gnustl));
        boolean patched = ElfPatch.hasNeeded(current, LOADER);
        File backup = backupFile(st);
        if (!patched && !backup.exists()) {
            write(backup, current);
            log.line(s(R.string.log_backup));
        }
        byte[] out = ElfPatch.addNeeded(current, LOADER);

        File dir = stage();
        File loaderF = new File(dir, LOADER), gnustlF = new File(dir, "libgnustl_shared.so");
        File verF = new File(dir, "VERSION"), tarF = new File(dir, "bundle.tar");
        write(loaderF, loader);
        write(verF, (ver + "\n").getBytes(StandardCharsets.UTF_8));
        write(tarF, tar);
        if (out != current) write(gnustlF, out);

        Owner lib = ownerOf(gnustl);
        StringBuilder sh = new StringBuilder("set -e\n");
        sh.append(copy(loaderF, st.libDir + "/" + LOADER, lib, "755"));
        if (out != current) sh.append(copy(gnustlF, gnustl, lib, "755"));
        // bundled mods: <game data>/files/arkml_bundle, owned by the game
        String files = st.dataDir + "/files", bundle = files + "/arkml_bundle";
        Root.run("mkdir -p " + Root.q(files) + " && chown " + st.gameUid + ":" + st.gameUid + " " + Root.q(files));
        Owner data = ownerOf(st.dataDir);
        Owner game = new Owner();
        game.ids = st.gameUid + ":" + st.gameUid;
        game.context = data.context;
        sh.append("mkdir -p ").append(Root.q(bundle)).append('\n')
          .append(copy(verF, bundle + "/VERSION", game, "644"))
          .append(copy(tarF, bundle + "/bundle.tar", game, "644"))
          .append("chown ").append(game.ids).append(' ').append(Root.q(bundle)).append('\n')
          .append("chcon ").append(game.context).append(' ').append(Root.q(bundle)).append('\n')
          .append("chcon ").append(game.context).append(' ').append(Root.q(files)).append('\n');
        Root.Result r = Root.run(sh.toString());
        for (File f : dir.listFiles()) f.delete();
        if (!r.ok()) throw new IOException(s(R.string.err_copy, r.out));
        log.line(out != current ? s(R.string.log_game_patched) : s(R.string.log_game_already));
        log.line(s(R.string.log_done_direct));
    }

    private static String copy(File from, String to, Owner o, String mode) {
        String t = Root.q(to);
        return "cat " + Root.q(from.getAbsolutePath()) + " > " + t + "\n"
                + "chown " + o.ids + " " + t + "\nchmod " + mode + " " + t + "\nchcon " + o.context + " " + t + "\n";
    }

    // ------------------------------------------------------------------ uninstall
    void uninstall(Status st) throws Exception {
        if (!st.root) throw new IOException(s(R.string.err_no_root));
        if (st.moduleVersion != null && !st.moduleRemoving) {
            String cmd;
            if (st.manager == Manager.KERNELSU) cmd = "/data/adb/ksud module uninstall " + MODULE_ID;
            else if (st.manager == Manager.APATCH) cmd = "/data/adb/apd module uninstall " + MODULE_ID;
            else cmd = "touch /data/adb/modules/" + MODULE_ID + "/remove";
            Root.Result r = Root.run(cmd);
            if (!r.ok()) throw new IOException(s(R.string.err_module, r.code) + " " + r.out);
            log.line(s(R.string.log_module_removed));
        }
        if (st.game && (st.directPatched || st.directLib)) uninstallDirect(st);
        log.line(s(R.string.log_mods_kept));
    }

    private void uninstallDirect(Status st) throws Exception {
        Root.run("am force-stop " + GAME);
        String gnustl = st.libDir + "/libgnustl_shared.so";
        byte[] current = Root.read(gnustl);
        if (current == null || current.length == 0) throw new IOException(s(R.string.err_read_game, gnustl));
        byte[] clean;
        File backup = backupFile(st);
        boolean fromBackup = false;
        byte[] saved = backup.exists() ? readFile(backup) : null;
        if (saved != null && saved.length > 0 && !ElfPatch.hasNeeded(saved, LOADER)) {
            clean = saved;
            fromBackup = true;
        } else {
            clean = ElfPatch.removeNeeded(current, LOADER);
        }
        StringBuilder sh = new StringBuilder("set -e\n");
        if (clean != current) {
            File f = new File(stage(), "libgnustl_shared.so");
            write(f, clean);
            sh.append(copy(f, gnustl, ownerOf(gnustl), "755"));
        }
        sh.append("rm -f ").append(Root.q(st.libDir + "/" + LOADER)).append('\n')
          .append("rm -rf ").append(Root.q(st.dataDir + "/files/arkml_bundle")).append('\n');
        Root.Result r = Root.run(sh.toString());
        if (!r.ok()) throw new IOException(s(R.string.err_copy, r.out));
        log.line(fromBackup ? s(R.string.log_restored_backup) : s(R.string.log_restored_patch));
    }
}
