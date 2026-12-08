package io.github.belmantegu.shinobirecomp;

import android.app.NativeActivity;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.View;
import android.view.WindowManager;
import android.widget.FrameLayout;

/**
 * The game: android.app.NativeActivity (libshinobi.so draws, reads the pad and the touches) plus a transparent window
 * over it, never focused or touched, for the "achievement unlocked" notices (AchievementToast, Station-Z's
 * sdk/GUIA-VISUAL-CONQUISTAS.md). The notices come from the runtime (games/shinobi/achievements.cpp) through
 * nativeAchievementPoll, asked every 150 ms.
 */
public class GameActivity extends NativeActivity {
    private static final String TAG = "shinobi";

    static {
        System.loadLibrary("shinobi");
    }

    /** The next notice ("id\ttitle\ttext\timage\t1 for the all-achievements one"), else null. */
    static native String nativeAchievementPoll();

    private final Handler ui = new Handler(Looper.getMainLooper());
    private FrameLayout overlay;
    private AchievementToast toast;
    private boolean polling;

    private final Runnable tick = new Runnable() {
        @Override
        public void run() {
            if (!polling) return;
            poll();
            ui.postDelayed(this, 150L);
        }
    };

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        final View decor = getWindow().getDecorView();
        decor.post(() -> attachOverlay(decor));
    }

    private void attachOverlay(View decor) {
        if (overlay != null || isFinishing()) return;
        try {
            overlay = new FrameLayout(this);
            toast = new AchievementToast(this);
            overlay.addView(toast, new FrameLayout.LayoutParams(-1, -1));
            WindowManager.LayoutParams p = new WindowManager.LayoutParams(-1, -1,
                    WindowManager.LayoutParams.TYPE_APPLICATION_PANEL,
                    WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE | WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                            | WindowManager.LayoutParams.FLAG_HARDWARE_ACCELERATED,
                    android.graphics.PixelFormat.TRANSLUCENT);
            p.token = decor.getWindowToken();
            p.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
            p.setTitle("shinobi-overlay");
            getWindowManager().addView(overlay, p);
            polling = true;
            ui.post(tick);
            Log.i(TAG, "notice overlay attached");
        } catch (Throwable t) {
            Log.e(TAG, "notice overlay not attached: no in-game achievement notices", t);
            overlay = null;
        }
    }

    private void poll() {
        try {
            for (String n; (n = nativeAchievementPoll()) != null; ) {
                Log.i(TAG, "achievement notice: " + n.split("\t", 2)[0]);
                toast.post(n);
            }
        } catch (UnsatisfiedLinkError e) {
            polling = false;  // a library without the poll
        }
    }

    @Override
    protected void onDestroy() {
        polling = false;
        if (overlay != null) {
            try {
                getWindowManager().removeViewImmediate(overlay);
            } catch (Throwable ignored) {
            }
            overlay = null;
        }
        super.onDestroy();
    }
}
