package io.github.belmantegu.shinobirecomp;

import android.content.Context;
import android.net.Uri;
import android.os.ParcelFileDescriptor;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.Enumeration;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipInputStream;

/**
 * Unpacks the game's data .zip (tools/pack_android.sh: a folder "Shinobi" with analysis/, extract/romfs and spirv/) into the
 * app's own folder, so the player does not need to unzip anything by hand or give the app access to all files. The zip is
 * bigger than 4 GB: it is read through its file descriptor with ZipFile (Zip64, random access); a source that is not a file
 * falls back to a stream.
 */
final class ZipImport {
    interface Progress { void at(long done, long total); }

    /** Where the data goes: <files dir>/gamedata. */
    static File target(Context c) { return new File(c.getFilesDir(), "gamedata"); }

    /** The entry name without a leading "Shinobi/" (or any single top folder that holds analysis/), or null to skip it. */
    static String inner(String name, String top) {
        if (name.contains("..")) return null;
        if (top != null && name.startsWith(top)) name = name.substring(top.length());
        return name.isEmpty() ? null : name;
    }

    /** Extracts into target(c); returns that folder when it holds a usable game, else throws. */
    static File run(Context c, Uri uri, Progress progress) throws java.io.IOException {
        File dest = target(c);
        dest.mkdirs();
        try (ParcelFileDescriptor pfd = c.getContentResolver().openFileDescriptor(uri, "r")) {
            if (pfd == null) throw new java.io.IOException("zip");
            long size = pfd.getStatSize();
            if (size > 0 && dest.getUsableSpace() < size + (256L << 20))
                throw new java.io.IOException("Sem espaço: precisa de " + (size >> 20) + " MB livres");
            try (ZipFile zip = new ZipFile("/proc/self/fd/" + pfd.getFd())) {
                String top = topFolder(zip);
                long total = 0, done = 0;
                for (Enumeration<? extends ZipEntry> e = zip.entries(); e.hasMoreElements(); ) total += Math.max(0, e.nextElement().getSize());
                byte[] buf = new byte[1 << 20];
                for (Enumeration<? extends ZipEntry> e = zip.entries(); e.hasMoreElements(); ) {
                    ZipEntry z = e.nextElement();
                    String name = inner(z.getName(), top);
                    if (name == null) continue;
                    File out = new File(dest, name);
                    if (z.isDirectory()) { out.mkdirs(); continue; }
                    File parent = out.getParentFile();
                    if (parent != null) parent.mkdirs();
                    try (InputStream in = zip.getInputStream(z); FileOutputStream o = new FileOutputStream(out)) {
                        for (int n; (n = in.read(buf)) > 0; ) {
                            o.write(buf, 0, n);
                            done += n;
                            if (progress != null) progress.at(done, total);
                        }
                    }
                }
            } catch (java.util.zip.ZipException notSeekable) {
                streamed(c, uri, dest, progress, size);
            }
        }
        if (!GameFolder.valid(dest)) throw new java.io.IOException("O zip não tem analysis/ e extract/romfs");
        return dest;
    }

    /** "Shinobi/" when every path starts with it. */
    private static String topFolder(ZipFile zip) {
        String top = null;
        for (Enumeration<? extends ZipEntry> e = zip.entries(); e.hasMoreElements(); ) {
            String n = e.nextElement().getName();
            int s = n.indexOf('/');
            String first = s > 0 ? n.substring(0, s + 1) : "";
            if (top == null) top = first;
            else if (!top.equals(first)) return null;
        }
        return top == null || top.isEmpty() ? null : top;
    }

    private static void streamed(Context c, Uri uri, File dest, Progress progress, long size) throws java.io.IOException {
        try (ZipInputStream zin = new ZipInputStream(c.getContentResolver().openInputStream(uri))) {
            byte[] buf = new byte[1 << 20];
            long done = 0;
            String top = null;
            boolean first = true;
            for (ZipEntry z; (z = zin.getNextEntry()) != null; ) {
                if (first) {
                    first = false;
                    int s = z.getName().indexOf('/');
                    top = s > 0 && z.getName().startsWith("Shinobi/") ? "Shinobi/" : null;
                }
                String name = inner(z.getName(), top);
                if (name == null) continue;
                File out = new File(dest, name);
                if (z.isDirectory()) { out.mkdirs(); continue; }
                File parent = out.getParentFile();
                if (parent != null) parent.mkdirs();
                try (FileOutputStream o = new FileOutputStream(out)) {
                    for (int n; (n = zin.read(buf)) > 0; ) {
                        o.write(buf, 0, n);
                        done += n;
                        if (progress != null) progress.at(done, size);
                    }
                }
            }
        }
    }
}
