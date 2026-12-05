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
    /**
     * option key, config.txt key, default written into config.txt (null: no line), kind: "bool" (1 / 0), "choice"
     * (the value as it is; "" removes the line: the runtime's own default), "wide" (on: auto, off: off).
     */
    private static final String[][] KEYS = {
        // Image
        {"display_res", "NX_DISPLAY_RES", "auto", "choice"},
        {"ui_stretch", "NX_UI_STRETCH", "1", "bool"},
        {"handheld", "NX_HANDHELD", "1", "choice"},
        {"render_height", "render_height", "540", "choice"},
        {"render_scale", "render_scale", null, "choice"},
        {"fxaa", "fxaa", "0", "bool"},
        {"fsr", "fsr", "0", "bool"},
        {"fsr_sharpness", "fsr_sharpness", null, "choice"},
        // Performance
        {"fps_cap", "NX_FPS_CAP", null, "choice"},
        {"frameskip", "NX_FRAMESKIP", "0", "choice"},
        {"pipelined", "NX_PIPELINED", "2", "choice"},
        {"mem_limit", "NX_MEM_LIMIT_GB", null, "choice"},
        {"affinity", "NX_AFFINITY", "3", "choice"},
        {"chunk_draws", "NX_SUBMIT_CHUNK_DRAWS", null, "choice"},
        {"pipeline_cache", "NX_PIPELINE_CACHE", null, "bool_default_on"},
        {"gpu_turbo", "NX_GPU_TURBO", "0", "bool"},
        // Controls, sound, diagnostics
        {"touch", "NX_TOUCH_OVERLAY", "1", "bool"},
        {"xbox", "NX_XBOX_LAYOUT", null, "bool"},
        {"mute", "NX_MUTE", null, "bool"},
        {"show_fps", "NX_SHOW_FPS", "0", "bool"},
        // Not an option: the game's own code always runs natively (NX_NATIVE=0 from an old config is turned back on).
        {null, "NX_NATIVE", "1", "hidden"},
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
        switch (e[3]) {
            case "choice": return v;
            case "bool_default_on": return v.equals("0") ? "0" : "1";
            default: return v.equals("1") ? "1" : "0";
        }
    }

    @Override
    public void set(String key, String value) {
        String[] e = entry(key);
        if (e == null || file() == null) return;
        String text;
        switch (e[3]) {
            case "choice": text = value == null ? "" : value; break;
            case "bool_default_on": text = "1".equals(value) ? "" : "0"; break;
            default: text = "1".equals(value) ? "1" : "0"; break;
        }
        List<String> keep = new ArrayList<>();
        for (String line : lines()) if (!line.trim().startsWith(e[1] + "=")) keep.add(line);
        if (!text.isEmpty()) keep.add(e[1] + "=" + text);  // empty: no line, the runtime's own default
        write(keep);
    }

    @Override
    public boolean resetTab(String tabKey) { return false; }
}
