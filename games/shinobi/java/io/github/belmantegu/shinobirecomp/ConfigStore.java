package io.github.belmantegu.shinobirecomp;

import io.github.belmantegu.ds.core.ValueStore;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.util.ArrayList;
import java.util.List;

/**
 * The Options values over <game folder>/config.txt, whose NX_ lines the native side turns into environment
 * variables: ultrawide (NX_DISPLAY_RES=auto|off), docked (NX_HANDHELD=0 docked 1080p, 1 handheld 720p) and
 * xbox (NX_XBOX_LAYOUT=1|0). Every other line of the file is kept as it is.
 */
final class ConfigStore implements ValueStore {
    private static final String[][] KEYS = {{"ultrawide", "NX_DISPLAY_RES"}, {"docked", "NX_HANDHELD"}, {"xbox", "NX_XBOX_LAYOUT"}};

    private File dir;

    void setFolder(String root) { dir = root == null ? null : new File(root); }

    boolean hasFolder() { return dir != null; }

    private File file() { return dir == null ? null : new File(dir, "config.txt"); }

    private static String nx(String key) {
        for (String[] k : KEYS) if (k[0].equals(key)) return k[1];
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

    @Override
    public String get(String key) {
        String nx = nx(key);
        if (nx == null) return "0";
        String v = null;
        for (String line : lines()) if (line.trim().startsWith(nx + "=")) v = line.trim().substring(nx.length() + 1);
        if (v == null) return "0";
        switch (key) {
            case "ultrawide": return !v.isEmpty() && !v.equals("off") ? "1" : "0";
            case "docked": return v.equals("0") ? "1" : "0";
            default: return v.equals("1") ? "1" : "0";
        }
    }

    @Override
    public void set(String key, String value) {
        String nx = nx(key);
        File f = file();
        if (nx == null || f == null) return;
        boolean on = "1".equals(value);
        String text;
        switch (key) {
            case "ultrawide": text = on ? "auto" : "off"; break;
            case "docked": text = on ? "0" : "1"; break;
            default: text = on ? "1" : "0"; break;
        }
        List<String> keep = new ArrayList<>();
        for (String line : lines()) if (!line.trim().startsWith(nx + "=")) keep.add(line);
        keep.add(nx + "=" + text);
        try (FileOutputStream o = new FileOutputStream(f)) {
            StringBuilder b = new StringBuilder();
            for (String l : keep) b.append(l).append('\n');
            o.write(b.toString().getBytes("UTF-8"));
        } catch (Exception e) {
            // the next change tries again
        }
    }

    @Override
    public boolean resetTab(String tabKey) { return false; }
}
