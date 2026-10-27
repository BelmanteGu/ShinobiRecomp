// Launcher: one button. With the game's data found it reads "Jogar" (starts android.app.NativeActivity, libshinobi.so);
// otherwise "Abrir pasta" opens the system folder picker, the chosen folder (the one with analysis/ and extract/) goes
// to <files>/data_root.txt, which android_main reads (runtime/src/platform_android.cpp). Long press on the button picks
// another folder. All-files access is asked first (the native code reads the folder by path).
package io.github.belmantegu.shinobirecomp;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;

public class Home extends Activity {
    static final String STORAGE = "/storage/emulated/0";
    static final String[] INSIDE = {"", "Shinobi", "data", "private/shinobi", "shinobi"};
    static final int PICK = 1;

    TextView status;
    Button button;
    String root;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        LinearLayout page = new LinearLayout(this);
        page.setOrientation(LinearLayout.VERTICAL);
        page.setGravity(Gravity.CENTER);
        page.setBackgroundColor(Color.rgb(14, 14, 18));
        page.setPadding(dp(32), dp(16), dp(32), dp(16));
        TextView title = text("SHINOBI", 30, Color.WHITE);
        title.setTypeface(Typeface.DEFAULT_BOLD);
        title.setGravity(Gravity.CENTER);
        page.addView(title);
        TextView sub = text("Art of Vengeance - Switch recomp", 13, Color.rgb(160, 168, 184));
        sub.setGravity(Gravity.CENTER);
        page.addView(sub);
        status = text("", 14, Color.WHITE);
        status.setGravity(Gravity.CENTER);
        status.setPadding(0, dp(20), 0, dp(20));
        page.addView(status);
        button = new Button(this);
        button.setAllCaps(false);
        button.setTextSize(20);
        button.setOnClickListener(new View.OnClickListener() { public void onClick(View v) { act(); } });
        button.setOnLongClickListener(new View.OnLongClickListener() { public boolean onLongClick(View v) { pickFolder(); return true; } });
        page.addView(button, new LinearLayout.LayoutParams(dp(260), dp(64)));
        setContentView(page);
        root = load();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (root == null || !valid(new File(root))) root = autodetect();
        refresh();
    }

    void refresh() {
        if (!Environment.isExternalStorageManager()) {
            status.setText("Precisa de acesso a todos os arquivos.");
            button.setText("Abrir pasta");
        } else if (root != null) {
            status.setText("Dados: " + root);
            button.setText("Jogar");
        } else {
            status.setText("Escolha a pasta do jogo (a que tem analysis e extract).");
            button.setText("Abrir pasta");
        }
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
            status.setText("Nao encontrei os dados em\n" + f.getPath());
            status.setTextColor(Color.rgb(255, 170, 120));
            return;
        }
        status.setTextColor(Color.WHITE);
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
            status.setText("Nao consegui gravar a escolha: " + e);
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
