package io.github.belmantegu.shinobirecomp;

import android.content.Context;
import android.content.res.AssetManager;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * The game imported from the player's own files, chosen on one page (LauncherActivity.importPage): the base game NSP,
 * the update NSP (v262144, the only build the port's hooks know), prod.keys and optionally title.keys. The native
 * importer writes analysis/ and extract/romfs/ into the app's own folder (ZipImport.target: no storage permission);
 * then the shaders this APK carries (assets/spirv.zip, tools/build_apk.sh) go to spirv/. analysis/main.bin is checked
 * against update v262144's: another update (or none) stops with a message saying which one is needed.
 */
final class NspImport {
    private static final String TAG = "shinobi";
    /** SHA-256 of analysis/main.bin of base v0 + update v262144 (the build every hook address of the port is for). */
    static final String MAIN_SHA256 = "f0dfb489e34ae419b02adf78837d9f9306895c23e3ef2f80f99295130df1b690";

    interface Listener {
        void progress(String phase, long done, long total);
    }

    static final class CancelledException extends IOException {
        CancelledException() {
            super("cancelled");
        }
    }

    private NspImport() {}

    /** Runs on the caller's thread (a worker). Returns the data folder. titleKeys may be null. */
    static File run(Context c, Uri base, Uri update, Uri prodKeys, Uri titleKeys, Listener l) throws IOException {
        if (!NativeImporter.load()) throw new IOException("libnximport: " + NativeImporter.loadError());
        File dest = ZipImport.target(c);
        if (!dest.isDirectory() && !dest.mkdirs()) throw new IOException(c.getString(R.string.nsp_err_folder, dest.getPath()));
        List<ParcelFileDescriptor> open = new ArrayList<>();
        List<String> names = new ArrayList<>();
        try {
            Uri[] uris = {prodKeys, titleKeys, base, update};
            String[] as = {"prod.keys", "title.keys", "base.nsp", "update.nsp"};
            for (int i = 0; i < uris.length; i++) {
                if (uris[i] == null) continue;
                ParcelFileDescriptor p = c.getContentResolver().openFileDescriptor(uris[i], "r");
                if (p == null) throw new IOException(c.getString(R.string.nsp_err_open, as[i]));
                open.add(p);
                names.add(as[i]);
            }
            int[] fds = new int[open.size()];
            for (int i = 0; i < fds.length; i++) fds[i] = open.get(i).getFd();
            int rc = NativeImporter.run(dest.getAbsolutePath(), names.toArray(new String[0]), fds, NativeImporter.TITLE_ID, false,
                    new NativeImporter.Callback() {
                        @Override
                        public void progress(String phase, long done, long total, String item) {
                            l.progress(phase, done, total);
                        }

                        @Override
                        public void log(String line) {
                            Log.i(TAG, "import: " + line);
                        }
                    });
            if (rc == 4) throw new CancelledException();
            if (rc != 0) throw new IOException(NativeImporter.lastError());
        } finally {
            for (ParcelFileDescriptor p : open) {
                try {
                    p.close();
                } catch (IOException ignored) {
                }
            }
        }
        File main = new File(dest, "analysis/main.bin");
        if (!MAIN_SHA256.equals(sha256(main))) {
            if (!main.delete()) Log.w(TAG, "import: could not remove " + main);
            throw new IOException(c.getString(R.string.nsp_err_version));
        }
        l.progress("shaders", 0, 1);
        installShaders(c.getAssets(), dest);
        return dest;
    }

    static void cancel() {
        if (NativeImporter.load()) NativeImporter.cancel();
    }

    static String sha256(File f) {
        try (InputStream in = new FileInputStream(f)) {
            MessageDigest md = MessageDigest.getInstance("SHA-256");
            byte[] buf = new byte[1 << 16];
            for (int n; (n = in.read(buf)) > 0; ) md.update(buf, 0, n);
            StringBuilder b = new StringBuilder();
            for (byte x : md.digest()) b.append(String.format("%02x", x));
            return b.toString();
        } catch (Exception e) {
            return "";
        }
    }

    /** assets/spirv.zip -> dir/spirv/ (the translated shaders), unless this APK's set is already there. */
    static void installShaders(AssetManager assets, File dir) throws IOException {
        File spirv = new File(dir, "spirv");
        File stamp = new File(spirv, ".apk-shaders");
        String version = shadersId(assets);
        if (stamp.isFile() && version.equals(read(stamp)) && new File(spirv, "results.tsv").isFile()) return;
        if (!spirv.isDirectory() && !spirv.mkdirs()) throw new IOException("cannot create " + spirv);
        String root = spirv.getCanonicalPath() + File.separator;
        byte[] buf = new byte[1 << 16];
        int n = 0;
        try (ZipInputStream zip = new ZipInputStream(assets.open("spirv.zip"))) {
            for (ZipEntry e; (e = zip.getNextEntry()) != null; ) {
                if (e.isDirectory()) continue;
                String name = e.getName();
                name = name.substring(name.lastIndexOf('/') + 1);
                File out = new File(spirv, name);
                if (name.isEmpty() || !out.getCanonicalPath().startsWith(root)) continue;
                try (OutputStream os = new FileOutputStream(out)) {
                    for (int r; (r = zip.read(buf)) > 0; ) os.write(buf, 0, r);
                }
                n++;
            }
        }
        try (OutputStream os = new FileOutputStream(stamp)) {
            os.write(version.getBytes("UTF-8"));
        }
        Log.i(TAG, "import: " + n + " shader files installed");
    }

    /** True when this APK's shaders are not (yet) in dir/spirv: an older import, a zip, an APK update. */
    static boolean shadersMissing(Context c, File dir) {
        File stamp = new File(new File(dir, "spirv"), ".apk-shaders");
        return hasShaderSet(c.getAssets()) && (!stamp.isFile() || !shadersId(c.getAssets()).equals(read(stamp)));
    }

    private static boolean hasShaderSet(AssetManager assets) {
        try (InputStream in = assets.open("spirv.id")) {
            return true;
        } catch (IOException e) {
            return false;
        }
    }

    static String shadersId(AssetManager assets) {
        try (InputStream in = assets.open("spirv.id")) {
            byte[] b = new byte[128];
            int n = in.read(b);
            return n > 0 ? new String(b, 0, n, "UTF-8").trim() : "unknown";
        } catch (IOException e) {
            return "unknown";
        }
    }

    private static String read(File f) {
        try (InputStream in = new FileInputStream(f)) {
            byte[] b = new byte[256];
            int n = in.read(b);
            return n > 0 ? new String(b, 0, n, "UTF-8").trim() : "";
        } catch (IOException e) {
            return "";
        }
    }
}
