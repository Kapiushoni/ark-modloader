package com.ambermodding.installer;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;

/** The newest ArkModLoader release on GitHub and its Magisk-module zip. */
final class Releases {
    static final String REPO = "Kapiushoni/ark-modloader";
    static final String PAGE = "https://github.com/" + REPO + "/releases";

    static final class Release {
        String tag, name, notes, assetUrl;
        long assetSize;
        String version() { return Installer.plainVersion(tag); }
    }

    interface Progress { void update(long done, long total); }

    private Releases() {}

    private static HttpURLConnection open(String url) throws IOException {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setConnectTimeout(15000);
        c.setReadTimeout(30000);
        c.setRequestProperty("User-Agent", "AmberInstaller");
        c.setInstanceFollowRedirects(true);
        return c;
    }

    static Release latest() throws Exception {
        HttpURLConnection c = open("https://api.github.com/repos/" + REPO + "/releases/latest");
        c.setRequestProperty("Accept", "application/vnd.github+json");
        if (c.getResponseCode() != 200) throw new IOException("GitHub: HTTP " + c.getResponseCode());
        JSONObject j = new JSONObject(new String(Root.readAll(c.getInputStream()), StandardCharsets.UTF_8));
        Release r = new Release();
        r.tag = j.optString("tag_name");
        r.name = j.optString("name", r.tag);
        r.notes = j.optString("body", "");
        JSONArray assets = j.optJSONArray("assets");
        for (int i = 0; assets != null && i < assets.length(); i++) {
            JSONObject a = assets.getJSONObject(i);
            if (a.optString("name").endsWith("-magisk.zip")) {
                r.assetUrl = a.optString("browser_download_url");
                r.assetSize = a.optLong("size");
            }
        }
        if (r.assetUrl == null) throw new IOException("the release " + r.tag + " has no -magisk.zip");
        return r;
    }

    static void download(String url, File to, Progress p) throws IOException {
        HttpURLConnection c = open(url);
        if (c.getResponseCode() != 200) throw new IOException("HTTP " + c.getResponseCode());
        long total = c.getContentLength();
        File part = new File(to.getPath() + ".part");
        try (InputStream in = c.getInputStream(); OutputStream out = new FileOutputStream(part)) {
            byte[] buf = new byte[65536];
            long done = 0, shown = 0;
            for (int n; (n = in.read(buf)) > 0; ) {
                out.write(buf, 0, n);
                done += n;
                if (done - shown > 128 * 1024) { p.update(done, total); shown = done; }
            }
            p.update(done, total);
        }
        if (!part.renameTo(to)) throw new IOException("cannot save " + to);
    }
}
