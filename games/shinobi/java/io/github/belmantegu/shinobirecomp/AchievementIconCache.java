package io.github.belmantegu.shinobirecomp;

import android.content.res.AssetManager;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.util.Log;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.LinkedHashMap;
import java.util.Map;

/**
 * The achievements' icons on the phone: every image of the list (assets/stationz/achievements.tsv of the APK: id,
 * language, title, text, https image) is put once, when the launcher opens, in icons/&lt;id&gt;.jpg (square, 256 px, JPEG:
 * far under the 256 KB the Station-Z library accepts): copied from the APK (assets/stationz/icons, made by
 * tools/shinobi_achievements.py --icons), or downloaded when the APK has none. The runtime names that file in conquistas.json as "imagem_local"
 * (games/shinobi/achievements.cpp), so the Station-Z library hands the icons to the app (AchievementIcons), and the
 * in-game notice (AchievementToast) draws it without the network. A file already there is never fetched again.
 */
final class AchievementIconCache {
    private static final String TAG = "shinobi";
    private static final int SIZE = 256;
    private static volatile boolean running;

    private AchievementIconCache() {}

    /** Where the icons live: &lt;app files&gt;/conquistas/icons (the runtime writes the same path). */
    static File dir(File appFiles) {
        return new File(appFiles, "conquistas/icons");
    }

    static File icon(File appFiles, String id) {
        return new File(dir(appFiles), id + ".jpg");
    }

    /** Puts the missing icons in place on a thread of its own; nothing when a run is going. */
    static void prefetch(final AssetManager assets, final File appFiles) {
        if (running || assets == null || appFiles == null) return;
        running = true;
        new Thread(() -> {
            try {
                run(assets, appFiles);
            } finally {
                running = false;
            }
        }, "achievement-icons").start();
    }

    private static void run(AssetManager assets, File appFiles) {
        Map<String, String> urls = new LinkedHashMap<>();
        try (BufferedReader r = new BufferedReader(new InputStreamReader(assets.open("stationz/achievements.tsv"), "UTF-8"))) {
            for (String line; (line = r.readLine()) != null; ) {
                String[] f = line.split("\t", -1);
                if (f.length >= 5 && f[0].matches("[A-Za-z0-9_.:-]{1,64}") && f[4].startsWith("https://"))
                    if (!urls.containsKey(f[0])) urls.put(f[0], f[4]);
            }
        } catch (Exception e) {
            Log.w(TAG, "achievement icons: list not read (" + e + ")");
            return;
        }
        File dir = dir(appFiles);
        if (!dir.isDirectory() && !dir.mkdirs()) return;
        int have = 0, copied = 0, got = 0, failed = 0;
        Map<String, Bitmap> byUrl = new LinkedHashMap<>();  // the same image for several ids is fetched once
        for (Map.Entry<String, String> e : urls.entrySet()) {
            File out = icon(appFiles, e.getKey());
            if (out.isFile() && out.length() > 0) {
                have++;
                continue;
            }
            File tmp = new File(dir, e.getKey() + ".tmp");
            try (InputStream in = assets.open("stationz/icons/" + e.getKey() + ".jpg");
                 FileOutputStream o = new FileOutputStream(tmp)) {
                byte[] buf = new byte[16384];
                for (int n; (n = in.read(buf)) > 0; ) o.write(buf, 0, n);
            } catch (Exception notInApk) {
                tmp.delete();
            }
            if (tmp.isFile() && tmp.length() > 0 && tmp.renameTo(out)) {
                copied++;
                continue;
            }
            try {
                Bitmap b = byUrl.get(e.getValue());
                if (b == null) {
                    b = square(fetch(e.getValue()));
                    byUrl.put(e.getValue(), b);
                }
                try (FileOutputStream o = new FileOutputStream(tmp)) {
                    b.compress(Bitmap.CompressFormat.JPEG, 90, o);
                }
                if (!tmp.renameTo(out)) throw new java.io.IOException("rename");
                got++;
            } catch (Exception ex) {
                failed++;
                Log.w(TAG, "achievement icon " + e.getKey() + " not downloaded: " + ex);
            }
        }
        Log.i(TAG, "achievement icons: " + have + " already here, " + copied + " from the APK, " + got + " downloaded, " + failed + " failed");
    }

    private static Bitmap fetch(String url) throws Exception {
        HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
        c.setConnectTimeout(8000);
        c.setReadTimeout(15000);
        try (InputStream in = c.getInputStream()) {
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            byte[] buf = new byte[16384];
            for (int n; (n = in.read(buf)) > 0; ) bytes.write(buf, 0, n);
            byte[] data = bytes.toByteArray();
            Bitmap b = BitmapFactory.decodeByteArray(data, 0, data.length);
            if (b == null) throw new java.io.IOException("not an image (" + data.length + " bytes)");
            return b;
        } finally {
            c.disconnect();
        }
    }

    /** The centre square of b, at SIZE x SIZE. */
    private static Bitmap square(Bitmap b) {
        int s = Math.min(b.getWidth(), b.getHeight());
        Bitmap c = Bitmap.createBitmap(b, (b.getWidth() - s) / 2, (b.getHeight() - s) / 2, s, s);
        return s == SIZE ? c : Bitmap.createScaledBitmap(c, SIZE, SIZE, true);
    }
}
