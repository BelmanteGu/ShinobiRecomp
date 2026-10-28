// Launcher in the style of the other Projeto Belmante recomps (Ultra Street Fighter IV, Diablo III): key art behind, title on
// the left with the status of the game files, the menu on the right (Jogar, Opcoes, Arquivos do jogo, Sair), all reachable with
// a gamepad (D-pad moves the focus, A selects, B goes back).
//
// With the game's data found the first entry reads "Jogar" (starts android.app.NativeActivity, libshinobi.so); otherwise it asks
// for the all-files permission and then for the data folder. "Arquivos do jogo" opens the system folder picker; the chosen folder
// (the one with analysis/ and extract/) goes to <files>/data_root.txt, which android_main reads (runtime/src/platform_android.cpp).
// "Opcoes" holds two switches, "Ultra wide" (NX_DISPLAY_RES=auto|off) and "Docked" (NX_HANDHELD=0|1: 1080p instead of 720p);
// they are written to <data folder>/config.txt, whose NX_ lines the native side turns into environment variables.
package io.github.belmantegu.shinobirecomp;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.CompoundButton;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.Switch;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.util.ArrayList;
import java.util.List;

public class Home extends Activity {
    static final String STORAGE = "/storage/emulated/0";
    static final String[] INSIDE = {"", "Shinobi", "data", "private/shinobi", "shinobi"};
    static final int PICK = 1;
    static final int RED = Color.rgb(214, 40, 40), ORANGE = Color.rgb(255, 150, 30), CARD = Color.argb(215, 22, 14, 16);

    TextView statusTitle, statusLine;
    Button play;
    Switch ultrawide, docked;
    View options, firstOption;
    String root;
    boolean loading;  // the switches are being set from config.txt: not a player's change

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        FrameLayout stage = new FrameLayout(this);
        stage.setBackgroundColor(Color.BLACK);
        ImageView art = new ImageView(this);
        art.setImageResource(getResources().getIdentifier("launcher_bg", "drawable", getPackageName()));  // no R.java in this build
        art.setScaleType(ImageView.ScaleType.CENTER_CROP);
        stage.addView(art, new FrameLayout.LayoutParams(-1, -1));
        View scrim = new View(this);
        GradientDrawable fade = new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT,
                new int[] {Color.argb(235, 8, 4, 6), Color.argb(150, 8, 4, 6), Color.argb(60, 8, 4, 6), Color.argb(170, 8, 4, 6)});
        scrim.setBackground(fade);
        stage.addView(scrim, new FrameLayout.LayoutParams(-1, -1));

        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(-1, -1);
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.HORIZONTAL);
        page.setPadding(dp(56), dp(28), dp(56), dp(24));
        stage.addView(page, lp);
        page.addView(leftColumn(), new LinearLayout.LayoutParams(0, -1, 1.15f));
        page.addView(menu(), new LinearLayout.LayoutParams(0, -1, 0.85f));

        TextView hint = text("A  Selecionar     B  Voltar", 13, Color.rgb(220, 220, 225));
        FrameLayout.LayoutParams hp = new FrameLayout.LayoutParams(-2, -2, Gravity.TOP | Gravity.END);
        hp.setMargins(0, dp(14), dp(56), 0);
        stage.addView(hint, hp);
        TextView version = text("Versao 0.1", 13, Color.rgb(200, 200, 205));
        FrameLayout.LayoutParams vp = new FrameLayout.LayoutParams(-2, -2, Gravity.BOTTOM | Gravity.END);
        vp.setMargins(0, 0, dp(56), dp(14));
        stage.addView(version, vp);

        options = optionsPanel();
        options.setVisibility(View.GONE);
        stage.addView(options, new FrameLayout.LayoutParams(-1, -1));
        setContentView(stage);
        root = load();
    }

    @Override
    protected void onResume() {
        super.onResume();
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION);
        if (root == null || !valid(new File(root))) root = autodetect();
        refresh();
    }

    LinearLayout leftColumn() {
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        TextView brand = text("PROJETO BELMANTE", 13, Color.rgb(205, 205, 210));
        brand.setLetterSpacing(0.25f);
        col.addView(brand);
        ImageView logo = new ImageView(this);
        logo.setImageResource(getResources().getIdentifier("launcher_logo", "drawable", getPackageName()));
        logo.setAdjustViewBounds(true);
        logo.setScaleType(ImageView.ScaleType.FIT_START);
        LinearLayout.LayoutParams lg = new LinearLayout.LayoutParams(dp(330), -2);
        lg.topMargin = dp(14);
        col.addView(logo, lg);
        TextView tag = text("Recompilacao do jogo do Switch para Android e PC", 14, Color.rgb(200, 200, 205));
        tag.setPadding(0, dp(10), 0, 0);
        col.addView(tag);
        View push = new View(this);
        col.addView(push, new LinearLayout.LayoutParams(1, 0, 1));
        LinearLayout card = new LinearLayout(this);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setPadding(dp(18), dp(12), dp(18), dp(12));
        card.setBackground(rounded(CARD, 10));
        statusTitle = text("", 20, Color.WHITE);
        statusTitle.setTypeface(Typeface.DEFAULT_BOLD);
        statusLine = text("", 13, Color.rgb(190, 190, 196));
        card.addView(statusTitle);
        card.addView(statusLine);
        col.addView(card, new LinearLayout.LayoutParams(dp(420), -2));
        return col;
    }

    LinearLayout menu() {
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setGravity(Gravity.CENTER_VERTICAL);
        play = entry("JOGAR", true, new View.OnClickListener() { public void onClick(View v) { act(); } });
        col.addView(play, entryParams());
        col.addView(entry("OPCOES", false, new View.OnClickListener() { public void onClick(View v) { showOptions(true); } }), entryParams());
        col.addView(entry("ARQUIVOS DO JOGO", false, new View.OnClickListener() { public void onClick(View v) { pickFolder(); } }), entryParams());
        col.addView(entry("SAIR", false, new View.OnClickListener() { public void onClick(View v) { finish(); } }), entryParams());
        return col;
    }

    LinearLayout.LayoutParams entryParams() {
        LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-1, dp(52));
        p.topMargin = dp(8);
        return p;
    }

    // A menu entry: dark card, red-to-orange when it has the focus (D-pad) or is pressed.
    Button entry(String label, boolean primary, View.OnClickListener click) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setTextSize(20);
        b.setTypeface(Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD));
        b.setTextColor(Color.WHITE);
        b.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
        b.setPadding(dp(24), 0, dp(16), 0);
        b.setStateListAnimator(null);
        GradientDrawable hot = new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, new int[] {ORANGE, RED});
        hot.setCornerRadius(dp(6));
        StateListDrawable bg = new StateListDrawable();
        bg.addState(new int[] {android.R.attr.state_focused}, hot);
        bg.addState(new int[] {android.R.attr.state_pressed}, hot);
        bg.addState(new int[] {}, primary ? hotDim() : rounded(CARD, 6));
        b.setBackground(bg);
        b.setOnClickListener(click);
        if (primary) b.requestFocus();
        return b;
    }

    GradientDrawable hotDim() {
        GradientDrawable g = new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT, new int[] {Color.argb(230, 150, 90, 20), Color.argb(230, 130, 25, 25)});
        g.setCornerRadius(dp(6));
        return g;
    }

    GradientDrawable rounded(int color, int radiusDp) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(color);
        g.setCornerRadius(dp(radiusDp));
        return g;
    }

    View optionsPanel() {
        FrameLayout dim = new FrameLayout(this);
        dim.setBackgroundColor(Color.argb(200, 0, 0, 0));
        dim.setClickable(true);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(28), dp(20), dp(28), dp(20));
        box.setBackground(rounded(Color.argb(245, 24, 15, 17), 12));
        TextView t = text("OPCOES", 22, Color.WHITE);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setLetterSpacing(0.2f);
        box.addView(t);
        ultrawide = setting(box, "Ultra wide (21:9, mais cenario nas laterais)");
        docked = setting(box, "Docked (1080p). Desligado: portatil (720p, mais leve)");
        Button close = entry("VOLTAR", false, new View.OnClickListener() { public void onClick(View v) { showOptions(false); } });
        LinearLayout.LayoutParams cp = entryParams();
        cp.topMargin = dp(16);
        box.addView(close, cp);
        firstOption = ultrawide;
        dim.addView(box, new FrameLayout.LayoutParams(dp(520), -2, Gravity.CENTER));
        return dim;
    }

    // A labelled switch in the options box, saved to config.txt when the player flips it.
    Switch setting(ViewGroup into, String label) {
        Switch sw = new Switch(this);
        sw.setText(label);
        sw.setTextColor(Color.WHITE);
        sw.setTextSize(15);
        sw.setPadding(dp(4), dp(10), dp(4), dp(10));
        sw.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
            public void onCheckedChanged(CompoundButton b, boolean on) { if (!loading) saveSettings(); }
        });
        into.addView(sw, new LinearLayout.LayoutParams(-1, -2));
        return sw;
    }

    void showOptions(boolean on) {
        options.setVisibility(on ? View.VISIBLE : View.GONE);
        if (on) firstOption.requestFocus(); else play.requestFocus();
    }

    @Override
    public void onBackPressed() {
        if (options.getVisibility() == View.VISIBLE) showOptions(false); else super.onBackPressed();
    }

    @Override
    public boolean onKeyDown(int code, KeyEvent e) {
        if (code == KeyEvent.KEYCODE_BUTTON_B) {
            onBackPressed();
            return true;
        }
        return super.onKeyDown(code, e);
    }

    File configFile() { return root == null ? null : new File(root, "config.txt"); }

    // The switches from config.txt (ultra wide: NX_DISPLAY_RES set and not off; docked: NX_HANDHELD=0).
    void loadSettings() {
        loading = true;
        boolean wide = false, dock = false;
        File f = configFile();
        if (f != null && f.isFile())
            try (BufferedReader r = new BufferedReader(new FileReader(f))) {
                for (String line; (line = r.readLine()) != null; ) {
                    line = line.trim();
                    if (line.startsWith("NX_DISPLAY_RES=")) wide = !line.endsWith("=off") && !line.endsWith("=");
                    if (line.equals("NX_HANDHELD=0")) dock = true;
                }
            } catch (Exception e) {
                // no readable config: defaults
            }
        ultrawide.setChecked(wide);
        docked.setChecked(dock);
        loading = false;
    }

    // Rewrites the two keys in config.txt and keeps every other line (a player's NX_ switches stay).
    void saveSettings() {
        File f = configFile();
        if (f == null) return;
        List<String> keep = new ArrayList<>();
        if (f.isFile())
            try (BufferedReader r = new BufferedReader(new FileReader(f))) {
                for (String line; (line = r.readLine()) != null; )
                    if (!line.startsWith("NX_DISPLAY_RES=") && !line.startsWith("NX_HANDHELD=")) keep.add(line);
            } catch (Exception e) {
                // start over
            }
        keep.add("NX_DISPLAY_RES=" + (ultrawide.isChecked() ? "auto" : "off"));
        keep.add("NX_HANDHELD=" + (docked.isChecked() ? "0" : "1"));
        try (FileOutputStream o = new FileOutputStream(f)) {
            StringBuilder b = new StringBuilder();
            for (String l : keep) b.append(l).append('\n');
            o.write(b.toString().getBytes("UTF-8"));
        } catch (Exception e) {
            problem("Nao consegui gravar as opcoes: " + e);
        }
    }

    void refresh() {
        loadSettings();
        if (!Environment.isExternalStorageManager()) {
            statusTitle.setText("⚠  Falta permissao");
            statusTitle.setTextColor(Color.rgb(255, 190, 90));
            statusLine.setText("Precisa de acesso a todos os arquivos para ler o jogo.");
            play.setText("PERMITIR ACESSO");
        } else if (root != null) {
            statusTitle.setText("✔  Jogo pronto");
            statusTitle.setTextColor(Color.rgb(120, 220, 120));
            statusLine.setText(root);
            play.setText("JOGAR");
        } else {
            statusTitle.setText("⚠  Jogo nao encontrado");
            statusTitle.setTextColor(Color.rgb(255, 190, 90));
            statusLine.setText("Escolha a pasta do jogo (a que tem analysis e extract).");
            play.setText("ABRIR PASTA");
        }
    }

    void problem(String why) {
        statusTitle.setText("⚠  Algo deu errado");
        statusTitle.setTextColor(Color.rgb(255, 150, 120));
        statusLine.setText(why);
    }

    void act() {
        if (!Environment.isExternalStorageManager()) {
            startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + getPackageName())));
        } else if (root != null) {
            save(root);
            Intent i = new Intent();
            i.setClassName(this, "android.app.NativeActivity");
            startActivity(i);
            finish();
        } else {
            pickFolder();
        }
    }

    void pickFolder() { startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), PICK); }

    @Override
    protected void onActivityResult(int req, int res, Intent data) {
        if (req != PICK || res != RESULT_OK || data == null) return;
        // content://.../tree/primary%3AFolder -> /storage/emulated/0/Folder
        String id = android.provider.DocumentsContract.getTreeDocumentId(data.getData());
        int c = id.indexOf(':');
        String sub = c >= 0 ? id.substring(c + 1) : "";
        String vol = c >= 0 ? id.substring(0, c) : id;
        File f = new File(vol.equals("primary") ? STORAGE : "/storage/" + vol, sub);
        File r = resolve(f);
        if (r == null) {
            problem("Nao encontrei os dados em " + f.getPath());
            return;
        }
        root = r.getPath();
        save(root);
        refresh();
    }

    static boolean valid(File r) { return new File(r, "analysis/main.bin").isFile() && new File(r, "extract/romfs").isDirectory(); }

    static File resolve(File f) {
        for (String in : INSIDE) {
            File r = in.isEmpty() ? f : new File(f, in);
            if (valid(r)) return r;
        }
        return null;
    }

    // The app's own folder (adb push / copied there), then the common places in the internal storage.
    String autodetect() {
        File own = getExternalFilesDir(null);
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

    File choiceFile() { return new File(getFilesDir(), "data_root.txt"); }

    void save(String path) {
        try (FileOutputStream o = new FileOutputStream(choiceFile())) {
            o.write(path.getBytes("UTF-8"));
        } catch (Exception e) {
            problem("Nao consegui gravar a escolha: " + e);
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

    int dp(int v) { return (int) (v * getResources().getDisplayMetrics().density + 0.5f); }

    TextView text(String s, int sp, int color) {
        TextView t = new TextView(this);
        t.setText(s);
        t.setTextSize(sp);
        t.setTextColor(color);
        return t;
    }
}
