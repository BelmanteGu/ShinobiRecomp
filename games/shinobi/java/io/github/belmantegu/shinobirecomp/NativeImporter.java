package io.github.belmantegu.shinobirecomp;

/**
 * The on-device importer (android/importer, libnximport.so; the same code as CastlevaniaRecomp's): the player's own
 * prod.keys (+ title.keys) and NSPs (base game + update) -> analysis/*.bin and extract/romfs/ in the data folder.
 * Streams, checks every block against the NCA's own hashes, resumes where it stopped, never logs key values.
 */
final class NativeImporter {
    /** SHINOBI: Art of Vengeance, the application (base) title; its update is 010046701B488800. */
    static final String TITLE_ID = "010046701B488000";

    interface Callback {
        void progress(String phase, long done, long total, String item);

        void log(String line);
    }

    private static boolean loaded;
    private static String loadError;

    static synchronized boolean load() {
        if (!loaded && loadError == null) {
            try {
                System.loadLibrary("nximport");
                loaded = true;
            } catch (Throwable t) {
                loadError = String.valueOf(t);
            }
        }
        return loaded;
    }

    static String loadError() {
        return loadError;
    }

    /** 0 on success, else see lastError(); 4 = cancelled. The fds stay open (the caller closes them). */
    static native int run(String outDir, String[] names, int[] fds, String titleId, boolean verify, Callback cb);

    static native void cancel();

    static native String lastError();

    private NativeImporter() {}
}
