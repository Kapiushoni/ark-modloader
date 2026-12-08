package com.ambermodding.installer;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/** One screen: what is installed, the newest release, and the buttons. */
public class MainActivity extends Activity {
    private static final int BG = 0xFF11151B, CARD = 0xFF1B222B, AMBER = 0xFFFFB020, TEXT = 0xFFE8EDF2,
            DIM = 0xFF8A96A3, GOOD = 0xFF5BD18B, BAD = 0xFFFF6B6B, BUTTON = 0xFF2A3440;
    private static final int PICK_ZIP = 1;

    private final ExecutorService worker = Executors.newSingleThreadExecutor();
    private final Handler ui = new Handler(Looper.getMainLooper());
    private Installer installer;
    private Installer.Status status;
    private Releases.Release release;
    private String releaseError;
    private boolean busy, rebootNeeded;

    private TextView rootV, gameV, methodV, installedV, latestV, notesV, logV;
    private Button installB, fileB, uninstallB, rebootB, launchB, refreshB;
    private ProgressBar progress;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        getWindow().setStatusBarColor(BG);
        installer = new Installer(this, this::log);
        buildUi();
    }

    @Override
    protected void onResume() {
        super.onResume();
        refresh();  // also after the root manager's dialog or the game closes
    }

    @Override
    protected void onDestroy() {
        worker.shutdownNow();
        super.onDestroy();
    }

    // ------------------------------------------------------------------ layout
    private int dp(float v) {
        return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics());
    }

    private TextView text(String s, float sp, int color) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        return t;
    }

    private GradientDrawable rounded(int color) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setCornerRadius(dp(10));
        return d;
    }

    private Button button(int label, int color, int textColor, View.OnClickListener l) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(16);
        b.setTextColor(textColor);
        b.setBackground(rounded(color));
        b.setOnClickListener(l);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, dp(50));
        lp.topMargin = dp(10);
        b.setLayoutParams(lp);
        return b;
    }

    private TextView row(LinearLayout card, int label) {
        LinearLayout r = new LinearLayout(this);
        r.setOrientation(LinearLayout.HORIZONTAL);
        r.setPadding(0, dp(6), 0, dp(6));
        TextView l = text(getString(label), 15, DIM);
        r.addView(l, new LinearLayout.LayoutParams(0, -2, 0.4f));
        TextView v = text("…", 15, TEXT);
        v.setGravity(Gravity.END);
        r.addView(v, new LinearLayout.LayoutParams(0, -2, 0.6f));
        card.addView(r);
        return v;
    }

    private void buildUi() {
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(BG);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(18), dp(22), dp(18), dp(22));
        scroll.addView(root);

        TextView title = text("AmberInstaller", 28, AMBER);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(title);
        root.addView(text(getString(R.string.subtitle), 14, DIM));

        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setBackground(rounded(CARD));
        card.setPadding(dp(16), dp(10), dp(16), dp(10));
        LinearLayout.LayoutParams cp = new LinearLayout.LayoutParams(-1, -2);
        cp.topMargin = dp(18);
        root.addView(card, cp);
        rootV = row(card, R.string.row_root);
        gameV = row(card, R.string.row_game);
        methodV = row(card, R.string.row_method);
        installedV = row(card, R.string.row_installed);
        latestV = row(card, R.string.row_latest);

        notesV = text("", 13, DIM);
        notesV.setPadding(dp(4), dp(8), dp(4), 0);
        root.addView(notesV);

        installB = button(R.string.btn_install, AMBER, 0xFF1A1205, v -> onInstall());
        installB.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(installB);
        progress = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        progress.setVisibility(View.GONE);
        progress.setMax(1000);
        root.addView(progress, new LinearLayout.LayoutParams(-1, dp(12)));
        rebootB = button(R.string.btn_reboot, AMBER, 0xFF1A1205, v -> onReboot());
        root.addView(rebootB);
        launchB = button(R.string.btn_launch, BUTTON, TEXT, v -> onLaunch());
        root.addView(launchB);
        fileB = button(R.string.btn_file, BUTTON, TEXT, v -> onPickFile());
        root.addView(fileB);
        uninstallB = button(R.string.btn_uninstall, BUTTON, BAD, v -> onUninstall());
        root.addView(uninstallB);
        refreshB = button(R.string.btn_refresh, BUTTON, TEXT, v -> refresh());
        root.addView(refreshB);

        TextView logTitle = text(getString(R.string.log_title), 13, DIM);
        logTitle.setPadding(dp(4), dp(18), 0, dp(4));
        root.addView(logTitle);
        logV = text("", 12, TEXT);
        logV.setTypeface(Typeface.MONOSPACE);
        logV.setBackground(rounded(CARD));
        logV.setPadding(dp(12), dp(10), dp(12), dp(10));
        logV.setTextIsSelectable(true);
        root.addView(logV, new LinearLayout.LayoutParams(-1, -2));

        TextView foot = text(getString(R.string.footer), 12, DIM);
        foot.setPadding(dp(4), dp(14), dp(4), 0);
        foot.setOnClickListener(v -> startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(Releases.PAGE))));
        root.addView(foot);
        setContentView(scroll);
    }

    // ------------------------------------------------------------------ state
    private void log(String line) {
        ui.post(() -> logV.append(logV.length() == 0 ? line : "\n" + line));
    }

    private void setBusy(boolean b) {
        busy = b;
        show();
    }

    private void refresh() {
        if (busy) return;
        setBusy(true);
        worker.execute(() -> {
            Installer.Status st = installer.status();
            Releases.Release rel = null;
            String err = null;
            try {
                rel = Releases.latest();
            } catch (Exception e) {
                err = e.getMessage();
            }
            Releases.Release r = rel;
            String e = err;
            ui.post(() -> {
                status = st;
                release = r;
                releaseError = e;
                setBusy(false);
            });
        });
    }

    private void value(TextView v, String s, int color) {
        v.setText(s);
        v.setTextColor(color);
    }

    private void show() {
        Installer.Status st = status;
        boolean ready = st != null && !busy;
        if (st != null) {
            value(rootV, st.root ? getString(R.string.yes) : getString(R.string.root_no), st.root ? GOOD : BAD);
            if (!st.game) value(gameV, getString(R.string.game_missing), BAD);
            else if (st.gameVersion == Installer.GAME_VERSION) value(gameV, "2.0.29", GOOD);
            else value(gameV, getString(R.string.game_other, st.gameVersion), BAD);
            String manager = st.manager == null ? null
                    : st.manager == Installer.Manager.MAGISK ? "Magisk" : st.manager == Installer.Manager.KERNELSU ? "KernelSU" : "APatch";
            if (!st.root) value(methodV, "-", DIM);
            else if (st.viaModule()) value(methodV, getString(R.string.method_module, manager), TEXT);
            else if (manager != null) value(methodV, getString(R.string.method_direct_nozygisk, manager), TEXT);
            else value(methodV, getString(R.string.method_direct), TEXT);
            value(installedV, installedText(st), st.installed() ? GOOD : DIM);
        }
        if (release != null) {
            value(latestV, release.version(), TEXT);
            notesV.setText(release.name);
        } else if (releaseError != null) {
            value(latestV, getString(R.string.latest_failed), BAD);
            notesV.setText(releaseError);
        }

        String have = st == null ? null : st.installedVersion();
        if (release == null) installB.setText(R.string.btn_install);
        else if (st == null || !st.installed()) installB.setText(getString(R.string.btn_install_v, release.version()));
        else if (have != null && Installer.compareVersions(have, release.version()) > 0)
            installB.setText(getString(R.string.btn_downgrade_v, release.version()));
        else if (have != null && Installer.compareVersions(have, release.version()) == 0)
            installB.setText(getString(R.string.btn_reinstall_v, release.version()));
        else installB.setText(getString(R.string.btn_update_v, release.version()));
        boolean canInstall = ready && st.root && (st.game || st.viaModule());
        installB.setEnabled(canInstall && release != null);
        installB.setAlpha(installB.isEnabled() ? 1f : 0.4f);
        fileB.setEnabled(canInstall);
        fileB.setAlpha(fileB.isEnabled() ? 1f : 0.4f);
        uninstallB.setVisibility(st != null && (st.installed() || st.directPatched || st.directLib
                || st.moduleVersion != null && !st.moduleRemoving) ? View.VISIBLE : View.GONE);
        uninstallB.setEnabled(ready);
        rebootB.setVisibility(st != null && st.root && (rebootNeeded || st.viaModule() && (st.modulePending || st.moduleRemoving))
                ? View.VISIBLE : View.GONE);
        launchB.setEnabled(st != null && st.game && !busy);
        launchB.setAlpha(launchB.isEnabled() ? 1f : 0.4f);
        refreshB.setEnabled(!busy);
        refreshB.setText(busy ? R.string.busy : R.string.btn_refresh);
    }

    private String installedText(Installer.Status st) {
        if (st.moduleVersion != null) {
            String v = Installer.plainVersion(st.moduleVersion);
            if (st.moduleRemoving) return getString(R.string.inst_removing);
            if (st.modulePending) return getString(R.string.inst_pending, v);
            if (st.moduleDisabled) return getString(R.string.inst_disabled, v);
            return getString(R.string.inst_module, v);
        }
        if (st.directPatched && st.directLib)
            return st.directVersion != null ? getString(R.string.inst_direct, st.directVersion) : getString(R.string.inst_unknown);
        if (st.directPatched || st.directLib) return getString(R.string.inst_broken);
        return getString(R.string.inst_none);
    }

    // ------------------------------------------------------------------ actions
    private void runInstall(File zip, boolean download) {
        Installer.Status st = status;
        setBusy(true);
        if (download) {
            progress.setProgress(0);
            progress.setVisibility(View.VISIBLE);
        }
        worker.execute(() -> {
            try {
                if (download) {
                    log(getString(R.string.log_download, release.name));
                    Releases.download(release.assetUrl, zip, (done, total) -> ui.post(() ->
                            progress.setProgress(total > 0 ? (int) (done * 1000 / total) : 0)));
                }
                installer.install(zip, st);
                if (st.viaModule()) rebootNeeded = true;
            } catch (Exception e) {
                log(getString(R.string.log_error, e.getMessage()));
            } finally {
                zip.delete();
            }
            ui.post(() -> {
                progress.setVisibility(View.GONE);
                busy = false;
                refresh();
            });
        });
    }

    private void onInstall() {
        if (release == null || status == null) return;
        if (status.game && status.gameVersion != Installer.GAME_VERSION) {
            new AlertDialog.Builder(this)
                    .setMessage(getString(R.string.ask_other_version, status.gameVersion))
                    .setPositiveButton(R.string.continue_anyway, (d, w) -> runInstall(cacheZip(), true))
                    .setNegativeButton(android.R.string.cancel, null).show();
            return;
        }
        runInstall(cacheZip(), true);
    }

    private File cacheZip() {
        return new File(getCacheDir(), "ArkModLoader-magisk.zip");
    }

    private void onPickFile() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        i.putExtra(Intent.EXTRA_MIME_TYPES, new String[]{"application/zip", "application/x-zip-compressed", "application/octet-stream"});
        startActivityForResult(i, PICK_ZIP);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != PICK_ZIP || result != RESULT_OK || data == null || data.getData() == null) return;
        Uri uri = data.getData();
        File zip = cacheZip();
        try (InputStream in = getContentResolver().openInputStream(uri); OutputStream out = new FileOutputStream(zip)) {
            byte[] buf = new byte[65536];
            for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
            log(getString(R.string.log_from_file, Installer.zipVersion(zip)));
        } catch (Exception e) {
            log(getString(R.string.log_bad_zip, e.getMessage()));
            zip.delete();
            return;
        }
        runInstall(zip, false);
    }

    private void onUninstall() {
        new AlertDialog.Builder(this)
                .setMessage(R.string.ask_uninstall)
                .setPositiveButton(R.string.btn_uninstall, (d, w) -> {
                    Installer.Status st = status;
                    setBusy(true);
                    worker.execute(() -> {
                        try {
                            installer.uninstall(st);
                            if (st.moduleVersion != null) rebootNeeded = true;
                        } catch (Exception e) {
                            log(getString(R.string.log_error, e.getMessage()));
                        }
                        ui.post(() -> {
                            busy = false;
                            refresh();
                        });
                    });
                })
                .setNegativeButton(android.R.string.cancel, null).show();
    }

    private void onReboot() {
        new AlertDialog.Builder(this)
                .setMessage(R.string.ask_reboot)
                .setPositiveButton(R.string.btn_reboot, (d, w) -> worker.execute(() -> Root.run("reboot")))
                .setNegativeButton(android.R.string.cancel, null).show();
    }

    private void onLaunch() {
        Intent i = getPackageManager().getLaunchIntentForPackage(Installer.GAME);
        if (i != null) startActivity(i);
    }
}
