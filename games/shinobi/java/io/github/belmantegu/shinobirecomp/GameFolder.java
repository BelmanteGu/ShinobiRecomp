package io.github.belmantegu.shinobirecomp;

import android.content.Context;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;

/**
 * Where the game's data is: the folder with analysis/main.bin and extract/romfs. The choice lives in
 * <files dir>/data_root.txt, which android_main reads (runtime/src/platform_android.cpp).
 */
final class GameFolder {
    static final String STORAGE = "/storage/emulated/0";
    static final String[] INSIDE = {"", "Shinobi", "data", "private/shinobi", "shinobi"};

    private final Context context;

    GameFolder(Context context) { this.context = context; }

    static boolean valid(File r) { return new File(r, "analysis/main.bin").isFile() && new File(r, "extract/romfs").isDirectory(); }

    static File resolve(File f) {
        for (String in : INSIDE) {
            File r = in.isEmpty() ? f : new File(f, in);
            if (valid(r)) return r;
        }
        return null;
    }

    /** content://.../tree/primary%3AFolder -> /storage/emulated/0/Folder */
    static File fromTreeId(String id) {
        int c = id.indexOf(':');
        String sub = c >= 0 ? id.substring(c + 1) : "";
        String vol = c >= 0 ? id.substring(0, c) : id;
        return new File(vol.equals("primary") ? STORAGE : "/storage/" + vol, sub);
    }

    /** The app's own folder (adb push / copied there), then the common places in the internal storage. */
    String autodetect() {
        File imported = ZipImport.target(context);  // the .zip import's folder
        if (valid(imported)) return imported.getPath();
        File own = context.getExternalFilesDir(null);
        if (own != null && valid(own)) return own.getPath();
        File[] places = {new File(STORAGE), new File(STORAGE, "Download"), new File(STORAGE, "Documents")};
        for (File p : places) {
            File r = resolve(p);
            if (r != null) return r.getPath();
        }
        File[] top = new File(STORAGE).listFiles();
        if (top != null)
            for (File p : top)
                if (p.isDirectory()) {
                    File r = resolve(p);
                    if (r != null) return r.getPath();
                }
        return null;
    }

    private File choiceFile() { return new File(context.getFilesDir(), "data_root.txt"); }

    /** Throws when the choice cannot be written. */
    void save(String path) throws java.io.IOException {
        try (FileOutputStream o = new FileOutputStream(choiceFile())) {
            o.write(path.getBytes("UTF-8"));
        }
    }

    String load() {
        try (BufferedReader r = new BufferedReader(new FileReader(choiceFile()))) {
            String line = r.readLine();
            return line == null || line.trim().isEmpty() ? null : line.trim();
        } catch (Exception e) {
            return null;
        }
    }
}
