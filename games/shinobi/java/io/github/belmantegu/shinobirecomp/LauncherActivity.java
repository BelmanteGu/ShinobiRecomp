package io.github.belmantegu.shinobirecomp;

import android.app.Activity;
import android.content.Intent;
import android.content.res.Resources;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.view.Gravity;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.FrameLayout;

import io.github.belmantegu.ds.android.DsConfig;
import io.github.belmantegu.ds.android.DsDialog;
import io.github.belmantegu.ds.android.DsKit;
import io.github.belmantegu.ds.android.HomeScreen;
import io.github.belmantegu.ds.android.HomeUi;
import io.github.belmantegu.ds.android.Notice;
import io.github.belmantegu.ds.android.OptionsPanel;
import io.github.belmantegu.ds.core.DsMetrics;
import io.github.belmantegu.ds.core.GameTheme;
import io.github.belmantegu.ds.core.HomeSpec;
import io.github.belmantegu.ds.core.OptionSpec;
import io.github.belmantegu.ds.core.OptionsEngine;
import io.github.belmantegu.ds.core.OptionsEnv;
import io.github.belmantegu.ds.core.TabSpec;

import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * The home screen in the family's design system (the split layout, like Ultra Street Fighter IV and Diablo III):
 * logo and the state of the game files on the left, Play / Options / Game files / Quit on the right, over
 * the key art. Play starts GameActivity (a NativeActivity: libshinobi.so). Without the all-files permission it asks for
 * it; without the data it asks for the folder (ACTION_OPEN_DOCUMENT_TREE). The chosen folder is saved to
 * <files>/data_root.txt (GameFolder) and the Options go to <folder>/config.txt (ConfigStore).
 */
public class LauncherActivity extends Activity {
    private static final int PICK_FOLDER = 1, PICK_ZIP = 2;
    private volatile boolean importing;

    private HomeUi ui;
    private HomeScreen screen;
    private OptionsPanel options;
    private VideoBackground background;
    private Notice toast;
    private GameFolder folder;
    private final ConfigStore config = new ConfigStore();
    private String root;
    private boolean permitted;
    private int lastStick;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        DsConfig.install(GameTheme.shinobi(), new DsConfig.Fonts() {
            @Override public Typeface title(android.content.Context c) { return c.getResources().getFont(R.font.anton); }

            @Override public Typeface body(android.content.Context c) { return c.getResources().getFont(R.font.barlow_semi_condensed_semibold); }
        });
        ui = new HomeUi(this);
        folder = new GameFolder(this);
        root = folder.load();
        // The achievements' icons in place for Station-Z and the in-game notice (from the APK, else the network).
        AchievementIconCache.prefetch(getAssets(), getExternalFilesDir(null));

        FrameLayout base = new FrameLayout(this);
        base.setBackgroundColor(ui.theme.bg);
        background = new VideoBackground(this, ui);
        background.addTo(base, true);
        FrameLayout stage = ui.stage(base);

        HomeSpec spec = new HomeSpec();
        spec.kicker = getString(R.string.home_presents);
        spec.subtitle = getString(R.string.home_subtitle);
        spec.title = getString(R.string.home_title);
        spec.logoAsset = "launcher/logo.png";
        spec.version = getString(R.string.version, versionName());
        spec.hintSelect = getString(R.string.ds_hint_select);
        spec.hintBack = getString(R.string.ds_hint_back);
        spec.details = getString(R.string.ds_details);
        spec.menuRight = true;
        spec.item("play", "play", getString(R.string.menu_play), "")
                .item("options", "sliders-horizontal", getString(R.string.menu_options), "")
                .item("files", "folder-open", getString(R.string.menu_files), "NSP + keys")
                .item("quit", "log-out", getString(R.string.menu_quit), "");
        screen = new HomeScreen(ui, stage, spec, new HomeScreen.Listener() {
            @Override public void onItem(int index) { activate(index); }
            @Override public void onDetails() { showDetails(); }
            @Override public void onPrimary() { primaryAction(); }
        });

        options = new OptionsPanel(ui, new OptionsEngine(tabs(), config, new Env()), getString(R.string.version, versionName()), new OptionsPanel.Host() {
            @Override public void onAction(String key) {}
            @Override public void onChanged(String key) { if (!config.hasFolder()) say(getString(R.string.card_missing)); }
            @Override public void onClosed() {}
            @Override public void say(String message) { LauncherActivity.this.say(message); }
            @Override public boolean restartNeeded() { return false; }
        });
        base.addView(options, new FrameLayout.LayoutParams(-1, -1));
        toast = new Notice(DsKit.of(ui), ui, Notice.Variant.INFO).compact();
        toast.setAlpha(0);
        FrameLayout.LayoutParams toastLp = new FrameLayout.LayoutParams(-2, -2, Gravity.BOTTOM | Gravity.CENTER_HORIZONTAL);
        toastLp.bottomMargin = ui.gap.bottom + ui.px(DsMetrics.MARGIN);
        base.addView(toast, toastLp);

        setContentView(base);
        hideSystemBars(base);
    }

    /** The Options tabs: the values that become lines in config.txt (ConfigStore). */
    private static List<TabSpec> tabs() {
        return Arrays.asList(
            new TabSpec("image", "monitor",
                OptionSpec.choice("display_res", new OptionSpec.Choice("auto", "@dr_auto"), new OptionSpec.Choice("off", "@dr_off"),
                    new OptionSpec.Choice("2560x1080", "21:9")).icon("monitor"),
                OptionSpec.bool("ui_stretch").def("1").icon("layout-grid"),
                OptionSpec.choice("handheld", new OptionSpec.Choice("1", "@hh_handheld"), new OptionSpec.Choice("0", "@hh_docked")).icon("monitor"),
                OptionSpec.choice("render_height", new OptionSpec.Choice("540", "540p"), new OptionSpec.Choice("360", "360p"), new OptionSpec.Choice("480", "480p"),
                    new OptionSpec.Choice("720", "720p"), new OptionSpec.Choice("900", "900p"), new OptionSpec.Choice("1080", "1080p"), new OptionSpec.Choice("", "@rh_game")).icon("scale"),
                OptionSpec.choice("render_scale", new OptionSpec.Choice("", "@rs_gpu"), new OptionSpec.Choice("0.5", "0,5x"), new OptionSpec.Choice("0.67", "0,67x"),
                    new OptionSpec.Choice("0.75", "0,75x"), new OptionSpec.Choice("1", "1x")).icon("scale"),
                OptionSpec.bool("fxaa").def("0").icon("sparkles"),
                OptionSpec.bool("fsr").def("0").icon("sparkles"),
                OptionSpec.choice("fsr_sharpness", new OptionSpec.Choice("", "@fs_default"), new OptionSpec.Choice("0", "@fs_max"), new OptionSpec.Choice("0.5", "@fs_high"),
                    new OptionSpec.Choice("1", "@fs_mid"), new OptionSpec.Choice("2", "@fs_soft"), new OptionSpec.Choice("off", "@fs_none")).icon("eye")),
            new TabSpec("perf", "gauge",
                OptionSpec.choice("fps_cap", new OptionSpec.Choice("", "@cap_none"), new OptionSpec.Choice("30", "30"), new OptionSpec.Choice("40", "40"), new OptionSpec.Choice("45", "45"),
                    new OptionSpec.Choice("60", "60")).icon("gauge"),
                OptionSpec.choice("frameskip", new OptionSpec.Choice("0", "@skip_off"), new OptionSpec.Choice("1", "@skip_1"), new OptionSpec.Choice("2", "@skip_2")).icon("gauge"),
                OptionSpec.choice("pipelined", new OptionSpec.Choice("2", "@pl_2"), new OptionSpec.Choice("0", "@pl_0"), new OptionSpec.Choice("3", "3"), new OptionSpec.Choice("4", "4")).icon("activity"),
                OptionSpec.choice("mem_limit", new OptionSpec.Choice("", "@mem_auto"), new OptionSpec.Choice("2", "2 GB"), new OptionSpec.Choice("2.5", "2,5 GB"), new OptionSpec.Choice("3", "3 GB"),
                    new OptionSpec.Choice("4", "4 GB"), new OptionSpec.Choice("6", "6 GB")).icon("memory-stick"),
                OptionSpec.choice("affinity", new OptionSpec.Choice("3", "@aff_3"), new OptionSpec.Choice("0", "@aff_0"), new OptionSpec.Choice("1", "1"),
                    new OptionSpec.Choice("2", "@aff_2")).icon("cpu"),
                OptionSpec.choice("chunk_draws", new OptionSpec.Choice("", "@chunk_def"), new OptionSpec.Choice("0", "@chunk_0"), new OptionSpec.Choice("400", "400")).icon("layout-grid"),
                OptionSpec.bool("pipeline_cache").def("1").icon("database-backup"),
                OptionSpec.bool("gpu_turbo").def("0").icon("flask-conical")),
            new TabSpec("controls", "gamepad-2",
                OptionSpec.bool("touch").def("1").icon("gamepad-2"),
                OptionSpec.bool("xbox").def("0").icon("gamepad-2")),
            new TabSpec("audio", "sliders-horizontal",
                OptionSpec.bool("mute").def("0").icon("sliders-horizontal")),
            new TabSpec("diag", "activity",
                OptionSpec.bool("show_fps").def("0").icon("activity")));
    }

    private static final class Env implements OptionsEnv {
        @Override public boolean flag(String name) { return true; }
        @Override public String external(String key) { return null; }
        @Override public boolean restartPending(String key) { return false; }
        @Override public List<OptionSpec.Choice> choices(String key) { return new ArrayList<>(); }
        @Override public String disabledReason(String key) { return null; }
        @Override public String cardSub(String key, int index) { return ""; }
    }

    private String versionName() {
        try {
            return getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (android.content.pm.PackageManager.NameNotFoundException e) {
            return "?";
        }
    }

    // ---- Menu ----

    private static final String[] ITEMS = {"play", "options", "files", "quit"};

    private void activate(int item) {
        switch (ITEMS[item]) {
            case "play":
                if (permitted && root != null) startGame();
                else primaryAction();
                break;
            case "options":
                if (options.isOpen()) options.dismiss();
                else options.show();
                break;
            case "files": filesMenu(); break;
            case "quit": finishAffinity(); break;
            default: break;
        }
    }

    private void say(String message) {
        toast.set(message, "");
        toast.bringToFront();
        toast.animate().cancel();
        toast.setAlpha(1);
        toast.animate().alpha(0).setStartDelay(1600).setDuration(300).start();
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        if (options.isOpen()) return options.onKey(keyCode, event.getRepeatCount() > 0);
        switch (keyCode) {
            case KeyEvent.KEYCODE_DPAD_UP: screen.select(screen.selected() - 1); return true;
            case KeyEvent.KEYCODE_DPAD_DOWN: screen.select(screen.selected() + 1); return true;
            case KeyEvent.KEYCODE_BUTTON_A:
            case KeyEvent.KEYCODE_ENTER:
            case KeyEvent.KEYCODE_DPAD_CENTER:
            case KeyEvent.KEYCODE_SPACE:
                activate(screen.selected());
                return true;
            default: return super.onKeyDown(keyCode, event);
        }
    }

    @Override
    public boolean onGenericMotionEvent(MotionEvent e) {
        if (options.isOpen() && options.onMotion(e)) return true;
        if ((e.getSource() & InputDevice.SOURCE_JOYSTICK) != 0 && e.getAction() == MotionEvent.ACTION_MOVE) {
            float y = e.getAxisValue(MotionEvent.AXIS_Y), hat = e.getAxisValue(MotionEvent.AXIS_HAT_Y);
            int dir = (y < -.6f || hat < -.5f) ? -1 : (y > .6f || hat > .5f) ? 1 : 0;
            if (dir != lastStick && dir != 0) screen.select(screen.selected() + dir);
            lastStick = dir;
            return true;
        }
        return super.onGenericMotionEvent(e);
    }

    private void hideSystemBars(View v) {
        WindowInsetsController c = v.getWindowInsetsController();
        if (c != null) {
            c.hide(WindowInsets.Type.systemBars());
            c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
    }

    @Override
    public void onBackPressed() {
        if (options.isOpen()) options.onKey(KeyEvent.KEYCODE_BACK, false);
        else super.onBackPressed();
    }

    @Override
    protected void onResume() {
        super.onResume();
        background.resume();
        if (root == null || !GameFolder.valid(new File(root))) root = folder.autodetect();
        refresh();
    }

    @Override
    protected void onPause() {
        background.pause();
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        background.release();
        super.onDestroy();
    }

    // ---- State of the game files ----

    private void refresh() {
        // Data imported from the .zip sits in the app's own folder: no all-files access needed.
        permitted = Environment.isExternalStorageManager() || (root != null && root.startsWith(getFilesDir().getPath()));
        if (importing) return;
        config.setFolder(permitted ? root : null);
        screen.setLocked(0, permitted && root != null ? null : getString(R.string.play_locked));
        if (!permitted) {
            screen.setCard("lock", Notice.Variant.WARN, getString(R.string.state_perm), getString(R.string.card_perm),
                    "shield-check", getString(R.string.allow_access));
        } else if (root == null) {
            screen.setCard("folder-search", Notice.Variant.WARN, getString(R.string.state_missing), getString(R.string.card_missing),
                    "folder-open", getString(R.string.choose_folder));
        } else {
            screen.setBar(Notice.Variant.OK, getString(R.string.state_ready), root, null);
        }
        options.refresh();
    }

    private void primaryAction() {
        if (!permitted) {
            startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + getPackageName())));
        } else if (root == null) {
            filesMenu();
        } else {
            showDetails();
        }
    }

    private void showDetails() {
        GameTheme t = screen.theme();
        boolean ok = permitted && root != null;
        DsDialog.Builder d = DsDialog.with(this).icon(ok ? "info" : "triangle-alert").title(getString(R.string.ds_details)).wide();
        d.row(getString(R.string.detail_files), getString(ok ? R.string.state_ready : permitted ? R.string.state_missing : R.string.state_perm), ok ? t.ok : t.warn);
        if (root != null) {
            final String path = root;
            d.rowAction(getString(R.string.detail_folder), path, "copy", getString(R.string.ds_copy), () -> {
                android.content.ClipboardManager cm = (android.content.ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
                if (cm != null) cm.setPrimaryClip(android.content.ClipData.newPlainText("game folder", path));
                say(getString(R.string.copied));
            });
        }
        d.button("folder-open", getString(R.string.choose_folder), this::pickFolder);
        d.button("x", getString(R.string.ds_close), null).show();
    }

    // ---- Starting the game ----

    private static final int REQ_CLOUD = 0x5701;

    private void startGame() {
        try {
            folder.save(root);
        } catch (java.io.IOException e) {
            DsDialog.alert(this, getString(R.string.error_save, e.getMessage()));
            return;
        }
        // This APK's shaders not in the game folder yet (an older import, the data .zip, an APK update): put them there
        // first (a few seconds), then play.
        if (NspImport.shadersMissing(this, new File(root))) {
            importing = true;
            screen.setBar(Notice.Variant.INFO, getString(R.string.nsp_phase_shaders), "", null);
            final File dir = new File(root);
            new Thread(() -> {
                String err = null;
                try {
                    NspImport.installShaders(getAssets(), dir);
                } catch (Exception e) {
                    err = String.valueOf(e.getMessage());
                }
                final String error = err;
                runOnUiThread(() -> {
                    importing = false;
                    refresh();
                    if (error != null) DsDialog.alert(this, getString(R.string.import_failed, error));
                    else startGame();
                });
            }, "shaders").start();
            return;
        }
        // Station-Z first: it asks the cloud before the game reads the save (without the app, a login or a plan it
        // comes straight back), then the game opens from onActivityResult.
        try {
            startActivityForResult(br.com.stationz.cloud.StationCloudGate.intent(this), REQ_CLOUD);
        } catch (Exception e) {
            openGame();
        }
    }

    private void openGame() {
        Intent i = new Intent();
        i.setClass(this, GameActivity.class);
        startActivity(i);
        finish();
    }

    /**
     * After a cloud save replaced the one on the phone: the achievements unlocked here (the save's
     * stationz_conquistas.txt in the backup the library made first) are added to the restored ones, the earliest date
     * of each kept, so restoring an older save never locks an achievement again.
     */
    private void mergeAchievements() {
        File backup = br.com.stationz.cloud.StationCloud.lastBackup(this);
        File ext = getExternalFilesDir(null);
        if (backup == null || ext == null) return;
        File state = new File(ext, "save/stationz_conquistas.txt");
        java.util.TreeMap<String, String> dates = new java.util.TreeMap<>();
        readDates(state, dates);
        try (java.util.zip.ZipInputStream z = new java.util.zip.ZipInputStream(new java.io.FileInputStream(backup))) {
            for (java.util.zip.ZipEntry e; (e = z.getNextEntry()) != null; ) {
                if (!e.getName().endsWith("stationz_conquistas.txt")) continue;
                java.io.BufferedReader r = new java.io.BufferedReader(new java.io.InputStreamReader(z, "UTF-8"));
                for (String line; (line = r.readLine()) != null; ) addDate(line, dates);
            }
        } catch (Exception ignored) {
            return;
        }
        StringBuilder b = new StringBuilder();
        for (java.util.Map.Entry<String, String> e : dates.entrySet()) b.append(e.getKey()).append(' ').append(e.getValue()).append('\n');
        try (java.io.FileOutputStream o = new java.io.FileOutputStream(state)) {
            o.write(b.toString().getBytes("UTF-8"));
        } catch (Exception ignored) {
        }
    }

    private static void readDates(File f, java.util.Map<String, String> dates) {
        if (!f.isFile()) return;
        try (java.io.BufferedReader r = new java.io.BufferedReader(new java.io.FileReader(f))) {
            for (String line; (line = r.readLine()) != null; ) addDate(line, dates);
        } catch (Exception ignored) {
        }
    }

    private static void addDate(String line, java.util.Map<String, String> dates) {
        String[] p = line.trim().split(" ");
        if (p.length != 2) return;
        String old = dates.get(p[0]);
        if (old == null || p[1].compareTo(old) < 0) dates.put(p[0], p[1]);  // ISO 8601 UTC: text order is time order
    }

    /**
     * "Arquivos do jogo": the game imported from the player's NSPs and keys (one page, NspImport), the data .zip
     * imported into the app (no permission needed), or a folder picked.
     */
    private void filesMenu() {
        if (importing) return;
        DsDialog.with(this).icon("folder-open").title(getString(R.string.menu_files))
                .button("download", getString(R.string.nsp_menu), this::importPage)
                .button("archive", getString(R.string.import_zip), this::pickZip)
                .button("folder-open", getString(R.string.choose_folder), this::pickFolder)
                .button("x", getString(R.string.ds_close), null).show();
    }

    private void pickZip() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        i.putExtra(Intent.EXTRA_MIME_TYPES, new String[] {"application/zip", "application/x-zip-compressed", "application/octet-stream"});
        startActivityForResult(i, PICK_ZIP);
    }

    private void importZip(Uri uri) {
        importing = true;
        screen.setBar(Notice.Variant.INFO, getString(R.string.importing), "0%", null);
        new Thread(() -> {
            final long[] last = {0};
            try {
                File dest = ZipImport.run(this, uri, (done, total) -> {
                    long now = System.currentTimeMillis();
                    if (now - last[0] < 500) return;
                    last[0] = now;
                    final String text = total > 0 ? (done * 100 / total) + "%  (" + (done >> 20) + " / " + (total >> 20) + " MB)" : (done >> 20) + " MB";
                    runOnUiThread(() -> screen.setBar(Notice.Variant.INFO, getString(R.string.importing), text, null));
                });
                runOnUiThread(() -> {
                    root = dest.getPath();
                    try { folder.save(root); } catch (java.io.IOException e) { DsDialog.alert(this, getString(R.string.error_save, e.getMessage())); }
                    importing = false;
                    refresh();
                    say(getString(R.string.import_done));
                });
            } catch (Exception e) {
                runOnUiThread(() -> {
                    importing = false;
                    refresh();
                    DsDialog.alert(this, getString(R.string.import_failed, String.valueOf(e.getMessage())));
                });
            }
        }, "zip-import").start();
    }

    private void pickFolder() { startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK_FOLDER); }

    // ---- Importing the game from the player's NSPs and keys (one page) ----

    private static final int PICK_BASE = 0x5711, PICK_UPDATE = 0x5712, PICK_PROD = 0x5713, PICK_TITLE = 0x5714;
    private final Uri[] nspUris = new Uri[4];        // base, update, prod.keys, title.keys (optional)
    private final String[] nspNames = new String[4];
    private DsDialog.Handle importDialog;

    /** The page: the base game, the update v262144, prod.keys and (optional) title.keys, then Import. */
    private void importPage() {
        if (importing) return;
        DsDialog.Builder d = DsDialog.with(this).icon("download").title(getString(R.string.nsp_title)).wide();
        d.text(getString(R.string.nsp_intro));
        int[] labels = {R.string.nsp_base, R.string.nsp_update, R.string.nsp_prod, R.string.nsp_titlekeys};
        int[] codes = {PICK_BASE, PICK_UPDATE, PICK_PROD, PICK_TITLE};
        for (int k = 0; k < 4; k++) {
            final int code = codes[k];
            String value = nspNames[k] != null ? nspNames[k] : getString(k == 3 ? R.string.nsp_optional : R.string.nsp_none);
            d.rowAction(getString(labels[k]), value, nspUris[k] != null ? "check" : "file-text", getString(R.string.nsp_choose),
                    () -> pickNspFile(code));
        }
        d.note(getString(R.string.nsp_note));
        if (nspUris[0] != null && nspUris[1] != null && nspUris[2] != null)
            d.button("download", getString(R.string.nsp_start), this::importNsp);
        d.button("x", getString(R.string.ds_close), null);
        importDialog = d.show();
    }

    private void pickNspFile(int code) {
        if (importDialog != null) importDialog.dismiss();
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("*/*");
        startActivityForResult(i, code);
    }

    private String displayName(Uri uri) {
        try (android.database.Cursor c = getContentResolver().query(uri,
                new String[] {android.provider.OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getString(0);
        } catch (RuntimeException ignored) {
        }
        return uri.getLastPathSegment();
    }

    private void importNsp() {
        importing = true;
        screen.setBar(Notice.Variant.INFO, getString(R.string.nsp_importing), "0%", null);
        final Uri base = nspUris[0], update = nspUris[1], prod = nspUris[2], title = nspUris[3];
        new Thread(() -> {
            final long[] last = {0};
            try {
                File dest = NspImport.run(this, base, update, prod, title, (phase, done, total) -> {
                    long now = System.currentTimeMillis();
                    if (now - last[0] < 500) return;
                    last[0] = now;
                    String what = "romfs".equals(phase) ? getString(R.string.nsp_phase_romfs)
                            : "shaders".equals(phase) ? getString(R.string.nsp_phase_shaders) : getString(R.string.nsp_phase_scan);
                    final String text = total > 0 ? what + "  " + (done * 100 / total) + "%  (" + (done >> 20) + " / " + (total >> 20) + " MB)" : what;
                    runOnUiThread(() -> screen.setBar(Notice.Variant.INFO, getString(R.string.nsp_importing), text, null));
                });
                runOnUiThread(() -> {
                    root = dest.getPath();
                    try { folder.save(root); } catch (java.io.IOException e) { DsDialog.alert(this, getString(R.string.error_save, e.getMessage())); }
                    importing = false;
                    java.util.Arrays.fill(nspUris, null);
                    java.util.Arrays.fill(nspNames, null);
                    refresh();
                    say(getString(R.string.import_done));
                });
            } catch (Exception e) {
                runOnUiThread(() -> {
                    importing = false;
                    refresh();
                    DsDialog.alert(this, getString(R.string.import_failed, String.valueOf(e.getMessage())));
                });
            }
        }, "nsp-import").start();
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == REQ_CLOUD) {
            if (data != null && data.getBooleanExtra(br.com.stationz.cloud.StationCloudGate.EXTRA_RESTORED, false)) mergeAchievements();
            openGame();
            return;
        }
        if (request >= PICK_BASE && request <= PICK_TITLE) {
            int k = request - PICK_BASE;
            if (result == RESULT_OK && data != null && data.getData() != null) {
                nspUris[k] = data.getData();
                nspNames[k] = displayName(data.getData());
            }
            importPage();
            return;
        }
        if (request == PICK_ZIP && result == RESULT_OK && data != null && data.getData() != null) {
            importZip(data.getData());
            return;
        }
        if (request != PICK_FOLDER || result != RESULT_OK || data == null || data.getData() == null) return;
        File picked = GameFolder.fromTreeId(DocumentsContract.getTreeDocumentId(data.getData()));
        File r = GameFolder.resolve(picked);
        if (r == null) {
            DsDialog.alert(this, getString(R.string.error_folder, picked.getPath()));
            return;
        }
        root = r.getPath();
        try {
            folder.save(root);
        } catch (java.io.IOException e) {
            DsDialog.alert(this, getString(R.string.error_save, e.getMessage()));
        }
        refresh();
    }
}
