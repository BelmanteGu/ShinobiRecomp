package io.github.belmantegu.shinobirecomp;

import io.github.belmantegu.ds.core.ValueStore;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.util.ArrayList;
import java.util.List;

/**
 * The Options values over <game folder>/config.txt. NX_ lines become environment variables on the native side; other
 * keys (render_height) are read with plat::setting. Every other line of the file is kept as it is.
 *
 * Defaults from the Galaxy A32 (docs/PROGRESS.md): native ARM64 code (always: no option), the frame at 540 lines as
 * wide as the phone, pipelined submits, the game's
 * main thread and the replay thread on one big core each. They are written into config.txt the first time the folder
 * is known, so the native side sees them without the Options ever being opened.
 */
final class ConfigStore implements ValueStore {
    /** option key, config.txt key, default value in config.txt (null: nothing written) */
    private static final String[][] KEYS = {
        {"ultrawide", "NX_DISPLAY_RES", "auto"},
        {"docked", "NX_HANDHELD", "1"},
        {"xbox", "NX_XBOX_LAYOUT", null},
        {"ui_stretch", "NX_UI_STRETCH", "1"},
        {"touch", "NX_TOUCH_OVERLAY", "1"},
        {"render_height", "render_height", "540"},
        {"fps_cap", "NX_FPS_CAP", null},
        {"show_fps", "NX_SHOW_FPS", "0"},
        {"frameskip", "NX_FRAMESKIP", "0"},
        {null, "NX_NATIVE", "1"},
        {null, "NX_PIPELINED", "2"},
        {null, "NX_AFFINITY", "3"},
    };

    private File dir;

    void setFolder(String root) {
        dir = root == null ? null : new File(root);
        if (dir != null) writeDefaults();
    }

    boolean hasFolder() { return dir != null; }

    private File file() { return dir == null ? null : new File(dir, "config.txt"); }

    private static String[] entry(String key) {
        for (String[] k : KEYS) if (key.equals(k[0])) return k;
        return null;
    }

    private List<String> lines() {
        List<String> out = new ArrayList<>();
        File f = file();
        if (f != null && f.isFile())
            try (BufferedReader r = new BufferedReader(new FileReader(f))) {
                for (String line; (line = r.readLine()) != null; ) out.add(line);
            } catch (Exception e) {
                out.clear();
            }
        return out;
    }

    /** The raw value of a config.txt key, null when the file has no line for it. The first line wins (native side). */
    private String raw(String name) {
        for (String line : lines()) {
            String t = line.trim();
            if (t.startsWith(name + "=")) return t.substring(name.length() + 1);
        }
        return null;
    }

    private void write(List<String> keep) {
        File f = file();
        if (f == null) return;
        try (FileOutputStream o = new FileOutputStream(f)) {
            StringBuilder b = new StringBuilder();
            for (String l : keep) b.append(l).append('\n');
            o.write(b.toString().getBytes("UTF-8"));
        } catch (Exception e) {
            // the next change tries again
        }
    }

    private void writeDefaults() {
        List<String> all = lines();
        boolean changed = false;
        // Native ARM64 only: an older config's NX_NATIVE=0 (the recompiled code) is turned back on.
        if ("0".equals(raw("NX_NATIVE"))) {
            List<String> keep = new ArrayList<>();
            for (String line : all) if (!line.trim().startsWith("NX_NATIVE=")) keep.add(line);
            all = keep;
            changed = true;
        }
        for (String[] k : KEYS) {
            if (k[2] == null) continue;
            boolean present = false;
            for (String line : all) present |= line.trim().startsWith(k[1] + "=");
            if (!present) {
                all.add(k[1] + "=" + k[2]);
                changed = true;
            }
        }
        if (changed) write(all);
    }

    @Override
    public String get(String key) {
        String[] e = entry(key);
        if (e == null) return "0";
        String v = raw(e[1]);
        if (v == null) v = e[2] == null ? "" : e[2];
        switch (key) {
            case "ultrawide": return !v.isEmpty() && !v.equals("off") && !v.equals("0") ? "1" : "0";
            case "docked": return v.equals("0") ? "1" : "0";
            case "render_height": case "fps_cap": return v;
            case "frameskip": return v.isEmpty() ? "0" : v;
            default: return v.equals("1") ? "1" : "0";
        }
    }

    @Override
    public void set(String key, String value) {
        String[] e = entry(key);
        if (e == null || file() == null) return;
        boolean on = "1".equals(value);
        String text;
        switch (key) {
            case "ultrawide": text = on ? "auto" : "off"; break;
            case "docked": text = on ? "0" : "1"; break;
            case "render_height": case "frameskip": case "fps_cap": text = value; break;
            default: text = on ? "1" : "0"; break;
        }
        List<String> keep = new ArrayList<>();
        for (String line : lines()) if (!line.trim().startsWith(e[1] + "=")) keep.add(line);
        if (!text.isEmpty()) keep.add(e[1] + "=" + text);  // empty: no line, the game's own
        write(keep);
    }

    @Override
    public boolean resetTab(String tabKey) { return false; }
}
