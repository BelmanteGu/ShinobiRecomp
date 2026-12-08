package io.github.belmantegu.shinobirecomp;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.BitmapShader;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import android.provider.Settings;
import android.text.Layout;
import android.text.StaticLayout;
import android.text.TextPaint;
import android.text.TextUtils;
import android.util.Log;
import android.view.View;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * The "achievement unlocked" notice over the game, as Station-Z's sdk/GUIA-VISUAL-CONQUISTAS.md draws it: a card in the
 * top right corner (3% of the width from the right, 3.5% of the height from the top), measures given at 720 lines and
 * scaled by the view's height, the icon loaded before the card shows (the launcher's copy on the phone, else the
 * link within 1 s, else the trophy), slide in / icon pop /
 * 4 s time bar / fade out, up to 3 cards (500 ms apart, 10 apart vertically), the rest in one compact "+N" card, the
 * 100% card in gold. It never takes touches (not clickable: the touch controls under it keep them).
 * Fed by GameActivity with GameActivity.nativeAchievementPoll() (games/shinobi/achievements.cpp).
 */
final class AchievementToast extends View {
    private static final String TAG = "shinobi";
    private static final int PURPLE = 0xFFC000C0, GOLD = 0xFFF2C14E, GLASS = 0xE00E0A14, ICON_BG = 0xFF2A1F33;
    private static final long ENTER = 320, POP_AT = 120, POP = 420, BAR_AT = 320, BAR = 4000, EXIT_AT = 4400, EXIT = 240;
    private static final long GAP_MS = 500;
    private static final int MAX_CARDS = 3;

    /** One notice. */
    private static final class Card {
        String title, text;
        Bitmap icon;
        boolean gold, compact;
        int extra;     // compact: how many were left out
        long start;    // uptime ms it entered
    }

    private final Handler ui = new Handler(Looper.getMainLooper());
    private final List<Card> cards = new ArrayList<>();
    private final List<Card> waiting = new ArrayList<>();
    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final TextPaint label = new TextPaint(Paint.ANTI_ALIAS_FLAG), title = new TextPaint(Paint.ANTI_ALIAS_FLAG),
            body = new TextPaint(Paint.ANTI_ALIAS_FLAG);
    private final boolean reducedMotion;
    private final File iconCache;
    private volatile int footer = -1;  // StationCloud.FOOTER_*; -1 until asked
    private long lastStart;
    private Card compactCard;

    AchievementToast(Context context) {
        super(context);
        setClickable(false);
        setFocusable(false);
        float anim = 1f;
        try {
            anim = Settings.Global.getFloat(context.getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 1f);
        } catch (Throwable ignored) {
        }
        reducedMotion = anim == 0f;
        iconCache = new File(context.getCacheDir(), "achievement_icons");
        Typeface semi = Typeface.create("sans-serif-medium", Typeface.NORMAL);
        label.setTypeface(semi);
        title.setTypeface(semi);
        body.setTypeface(Typeface.create("sans-serif", Typeface.NORMAL));
        // The footer: asked once, off the UI thread (the guide's section 8).
        final Context app = context.getApplicationContext();
        new Thread(() -> {
            try {
                footer = br.com.stationz.cloud.StationCloud.footerMode(app);
            } catch (Throwable t) {
                footer = br.com.stationz.cloud.StationCloud.FOOTER_NONE;
            }
            Log.i(TAG, "achievement notice footer: " + footer);
        }, "achievement-footer").start();
    }

    @Override
    public boolean onTouchEvent(android.view.MotionEvent e) {
        return false;
    }

    /** "id \t title \t text \t image \t 1 if 100%" from the runtime: the icon is loaded first, then the card queued. */
    void post(String notice) {
        final String[] f = notice.split("\t", -1);
        if (f.length < 5) return;
        new Thread(() -> {
            final Bitmap icon = loadIcon(f[0], f[3]);
            ui.post(() -> {
                Card c = new Card();
                c.title = f[1];
                c.text = f[2];
                c.icon = icon;
                c.gold = "1".equals(f[4]);
                enqueue(c);
            });
        }, "achievement-icon").start();
    }

    private void enqueue(Card c) {
        long now = SystemClock.uptimeMillis();
        prune(now);
        int live = cards.size() + waiting.size();
        if (live >= MAX_CARDS && !c.gold) {  // the 4th on: one compact card counts them
            if (compactCard == null || now - compactCard.start > EXIT_AT) {
                compactCard = new Card();
                compactCard.compact = true;
                compactCard.extra = 0;
                schedule(compactCard, now);
            }
            compactCard.extra++;
        } else {
            schedule(c, now);
        }
        invalidate();
    }

    private void schedule(Card c, long now) {
        c.start = Math.max(now, lastStart + GAP_MS);
        lastStart = c.start;
        waiting.add(c);
    }

    private void prune(long now) {
        for (int k = cards.size() - 1; k >= 0; k--)
            if (now - cards.get(k).start > EXIT_AT + EXIT) cards.remove(k);
        for (int k = waiting.size() - 1; k >= 0; k--) {
            Card c = waiting.get(k);
            if (now >= c.start) {
                waiting.remove(k);
                cards.add(c);
            }
        }
    }

    // ---- icons: the conquistas.json image (https), cached; 1 s at most, else the trophy --------------------------

    private Bitmap loadIcon(String id, String url) {
        // The launcher's copy first (AchievementIconCache: no network needed), then the link.
        File local = AchievementIconCache.icon(getContext().getExternalFilesDir(null), id);
        if (local.isFile()) {
            Bitmap b = BitmapFactory.decodeFile(local.getPath());
            if (b != null) return b;
        }
        if (url == null || !url.startsWith("https://")) return null;
        File f = new File(iconCache, Integer.toHexString(url.hashCode()) + ".img");
        try {
            if (f.isFile()) {
                try (InputStream in = new FileInputStream(f)) {
                    Bitmap b = BitmapFactory.decodeStream(in);
                    if (b != null) return b;
                }
            }
            HttpURLConnection c = (HttpURLConnection) new URL(url).openConnection();
            c.setConnectTimeout(1000);
            c.setReadTimeout(1000);
            try (InputStream in = c.getInputStream()) {
                ByteArrayOutputStream bytes = new ByteArrayOutputStream();
                byte[] buf = new byte[16384];
                for (int r; (r = in.read(buf)) > 0; ) bytes.write(buf, 0, r);
                byte[] data = bytes.toByteArray();
                Bitmap b = BitmapFactory.decodeByteArray(data, 0, data.length);
                if (b != null && (iconCache.isDirectory() || iconCache.mkdirs())) {
                    try (FileOutputStream out = new FileOutputStream(f)) {
                        out.write(data);
                    }
                }
                return b;
            } finally {
                c.disconnect();
            }
        } catch (Exception e) {
            Log.w(TAG, "achievement icon not loaded (" + e + "): the trophy instead");
            return null;
        }
    }

    // ---- drawing ---------------------------------------------------------------------------------------------

    @Override
    protected void onDraw(Canvas canvas) {
        long now = SystemClock.uptimeMillis();
        prune(now);
        if (cards.isEmpty() && waiting.isEmpty()) return;
        float s = getHeight() / 720f;
        float right = getWidth() - getWidth() * 0.03f, y = getHeight() * 0.035f;
        for (Card c : cards) {
            float h = drawCard(canvas, c, now - c.start, right, y, s);
            y += h + 10 * s;
        }
        postInvalidateOnAnimation();
    }

    private String[] texts() {
        String lang = Locale.getDefault().getLanguage();
        if ("pt".equals(lang))
            return new String[]{"CONQUISTA DESBLOQUEADA", "TODAS AS CONQUISTAS · 100%", "Salva na nuvem do Station-Z",
                    "Só neste celular", "+%d conquistas desbloqueadas"};
        if ("es".equals(lang))
            return new String[]{"LOGRO DESBLOQUEADO", "TODOS LOS LOGROS · 100%", "Guardado en la nube de Station-Z",
                    "Solo en este teléfono", "+%d logros desbloqueados"};
        return new String[]{"ACHIEVEMENT UNLOCKED", "ALL ACHIEVEMENTS · 100%", "Saved to the Station-Z cloud",
                "Only on this phone", "+%d achievements unlocked"};
    }

    /** Draws one card whose right edge is at `right`, top at `top`; returns its height (scaled). */
    private float drawCard(Canvas cv, Card c, long t, float right, float top, float s) {
        String[] tx = texts();
        int accent = c.gold ? GOLD : PURPLE;
        // Animation state (section 6).
        float alpha, dx = 0, dy = 0, pop = 1;
        if (reducedMotion) {
            alpha = t < 200 ? t / 200f : t > EXIT_AT ? Math.max(0, 1 - (t - EXIT_AT) / 200f) : 1;
        } else {
            float in = Math.min(1, t / (float) ENTER);
            alpha = in;
            dx = 40 * s * (1 - bezier(0.2f, 0.9f, 0.3f, 1.2f, in));
            float p = Math.max(0, Math.min(1, (t - POP_AT) / (float) POP));
            pop = 0.6f + 0.4f * bezier(0.3f, 1.6f, 0.5f, 1.0f, p);
            if (t > EXIT_AT) {
                float out = Math.min(1, (t - EXIT_AT) / (float) EXIT);
                out = out * out;  // ease-in
                alpha *= 1 - out;
                dy = -8 * s * out;
            }
        }
        float bar = 1 - Math.max(0, Math.min(1, (t - BAR_AT) / (float) BAR));

        int footerMode = footer;
        boolean hasFooter = !c.compact && footerMode != br.com.stationz.cloud.StationCloud.FOOTER_NONE && footerMode >= 0;
        // Layout (section 2): width 420, padding 12 16 12 12, icon 64, 14 to the text.
        float padT = 12 * s, padR = 16 * s, padB = 12 * s, padL = 12 * s;
        float iconSize = (c.compact ? 36 : 64) * s, gapIcon = 14 * s;
        label.setTextSize(11 * s);
        label.setLetterSpacing(0.1f);
        title.setTextSize((c.compact ? 14 : 17) * s);
        body.setTextSize(13 * s);
        float width;
        StaticLayout desc = null;
        String titleText;
        if (c.compact) {
            titleText = String.format(Locale.US, tx[4], c.extra);
            width = padL + iconSize + gapIcon + title.measureText(titleText) + padR;
            padT = padB = 8 * s;
            padL = padR = 14 * s;
            width = padL + iconSize + gapIcon + title.measureText(titleText) + padR;
        } else {
            width = 420 * s;
            float textW = width - padL - iconSize - gapIcon - padR;
            titleText = TextUtils.ellipsize(c.title, title, textW, TextUtils.TruncateAt.END).toString();
            if (c.text != null && !c.text.isEmpty()) {
                body.setColor(0xB8FFFFFF);
                desc = StaticLayout.Builder.obtain(c.text, 0, c.text.length(), body, (int) textW)
                        .setMaxLines(2).setEllipsize(TextUtils.TruncateAt.END).setLineSpacing(0, 1.35f)
                        .setAlignment(Layout.Alignment.ALIGN_NORMAL).setIncludePad(false).build();
            }
        }
        float labelH = c.compact ? 0 : 11 * s * 1.3f, titleH = (c.compact ? 14 : 17) * s * 1.25f, gap = 2 * s;
        float descH = desc != null ? desc.getHeight() : 0, footH = hasFooter ? 4 * s + 11 * s * 1.3f : 0;
        float content = c.compact ? titleH : labelH + gap + titleH + (desc != null ? gap + descH : 0) + footH;
        float height = Math.max(c.compact ? iconSize + padT + padB : 88 * s, padT + content + padB);

        cv.save();
        float left = right - width + dx;
        top += dy;
        int a = Math.round(255 * alpha);
        RectF card = new RectF(left, top, left + width, top + height);
        float radius = 14 * s;
        // Glass, border.
        paint.setStyle(Paint.Style.FILL);
        paint.setShader(null);
        paint.setColor(GLASS);
        paint.setAlpha(Math.round(Color.alpha(GLASS) * alpha));
        cv.drawRoundRect(card, radius, radius, paint);
        paint.setStyle(Paint.Style.STROKE);
        paint.setStrokeWidth(Math.max(1, s));
        paint.setColor(c.gold ? GOLD : Color.WHITE);
        paint.setAlpha(Math.round((c.gold ? 0.55f : 0.12f) * 255 * alpha));
        cv.drawRoundRect(card, radius, radius, paint);
        // Time bar, clipped by the card's corners.
        cv.save();
        Path clip = new Path();
        clip.addRoundRect(card, radius, radius, Path.Direction.CW);
        cv.clipPath(clip);
        paint.setStyle(Paint.Style.FILL);
        paint.setColor(accent);
        paint.setAlpha(a);
        cv.drawRect(card.left, card.bottom - 3 * s, card.left + card.width() * bar, card.bottom, paint);
        cv.restore();
        // Icon (centred vertically) with its ring.
        float icx = left + padL, icy = top + (height - iconSize) / 2;
        float ir = (c.compact ? 8 : 10) * s;
        cv.save();
        cv.scale(pop, pop, icx + iconSize / 2, icy + iconSize / 2);
        RectF ic = new RectF(icx, icy, icx + iconSize, icy + iconSize);
        if (c.icon != null && !c.compact) {
            BitmapShader sh = new BitmapShader(c.icon, Shader.TileMode.CLAMP, Shader.TileMode.CLAMP);
            float k = Math.max(iconSize / c.icon.getWidth(), iconSize / c.icon.getHeight());
            Matrix m = new Matrix();
            m.setScale(k, k);
            m.postTranslate(icx + (iconSize - c.icon.getWidth() * k) / 2, icy + (iconSize - c.icon.getHeight() * k) / 2);
            sh.setLocalMatrix(m);
            paint.setShader(sh);
            paint.setAlpha(a);
            cv.drawRoundRect(ic, ir, ir, paint);
            paint.setShader(null);
        } else {
            paint.setColor(ICON_BG);
            paint.setAlpha(a);
            cv.drawRoundRect(ic, ir, ir, paint);
            drawTrophy(cv, ic.centerX(), ic.centerY(), (c.compact ? 18 : 30) * s, a);
        }
        if (!c.compact) {
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(2 * s);
            paint.setColor(accent);
            paint.setAlpha(a);
            float o = 3 * s;
            cv.drawRoundRect(new RectF(ic.left - o, ic.top - o, ic.right + o, ic.bottom + o), 12 * s, 12 * s, paint);
            paint.setStyle(Paint.Style.FILL);
        }
        cv.restore();
        // Text (section 3), vertically centred as a block.
        float tx0 = icx + iconSize + gapIcon, ty = top + (height - content) / 2;
        if (!c.compact) {
            float dot = 7 * s;
            paint.setColor(accent);
            paint.setAlpha(a);
            cv.drawOval(new RectF(tx0, ty + (labelH - dot) / 2, tx0 + dot, ty + (labelH + dot) / 2), paint);
            label.setColor(Color.WHITE);
            label.setAlpha(a);
            cv.drawText(c.gold ? tx[1] : tx[0], tx0 + dot + 6 * s, baseline(label, ty, labelH), label);
            ty += labelH + gap;
        }
        title.setColor(Color.WHITE);
        title.setAlpha(a);
        cv.drawText(titleText, tx0, baseline(title, ty, titleH), title);
        ty += titleH;
        if (desc != null) {
            ty += gap;
            body.setColor(Color.WHITE);
            body.setAlpha(Math.round(0.72f * a));
            cv.save();
            cv.translate(tx0, ty);
            desc.draw(cv);
            cv.restore();
            ty += descH;
        }
        if (hasFooter) {
            ty += 4 * s;
            float fh = 11 * s * 1.3f, icn = 13 * s;
            boolean cloud = footerMode == br.com.stationz.cloud.StationCloud.FOOTER_CLOUD;
            drawFooterIcon(cv, cloud, tx0, ty + (fh - icn) / 2, icn, Math.round(0.72f * a));
            TextPaint fp = new TextPaint(body);
            fp.setTextSize(11 * s);
            fp.setColor(Color.WHITE);
            fp.setAlpha(Math.round(0.72f * a));
            cv.drawText(cloud ? tx[2] : tx[3], tx0 + icn + 6 * s, baseline(fp, ty, fh), fp);
        }
        cv.restore();
        return height;
    }

    private static float baseline(Paint p, float top, float lineH) {
        Paint.FontMetrics fm = p.getFontMetrics();
        return top + (lineH - (fm.descent - fm.ascent)) / 2 - fm.ascent;
    }

    /** The trophy (Lucide's shape, simplified): cup, handles, stem and base, white 2-wide strokes in a 24 box. */
    private void drawTrophy(Canvas cv, float cx, float cy, float size, int a) {
        float k = size / 24f, x0 = cx - size / 2, y0 = cy - size / 2;
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(2 * k);
        p.setStrokeCap(Paint.Cap.ROUND);
        p.setStrokeJoin(Paint.Join.ROUND);
        p.setColor(Color.WHITE);
        p.setAlpha(a);
        Path cup = new Path();
        cup.moveTo(x0 + 6 * k, y0 + 2 * k);
        cup.lineTo(x0 + 18 * k, y0 + 2 * k);
        cup.lineTo(x0 + 18 * k, y0 + 9 * k);
        cup.arcTo(new RectF(x0 + 6 * k, y0 + 3 * k, x0 + 18 * k, y0 + 15 * k), 0, 180);
        cup.close();
        cv.drawPath(cup, p);
        cv.drawArc(new RectF(x0 + 2 * k, y0 + 4 * k, x0 + 7 * k, y0 + 9 * k), 90, 180, false, p);
        cv.drawArc(new RectF(x0 + 17 * k, y0 + 4 * k, x0 + 22 * k, y0 + 9 * k), 270, 180, false, p);
        cv.drawLine(x0 + 12 * k, y0 + 15 * k, x0 + 12 * k, y0 + 19 * k, p);
        cv.drawLine(x0 + 7 * k, y0 + 22 * k, x0 + 17 * k, y0 + 22 * k, p);
        cv.drawLine(x0 + 9 * k, y0 + 19 * k, x0 + 15 * k, y0 + 19 * k, p);
    }

    /** The footer's cloud or phone (Lucide's shapes, simplified), size x size at (x, y). */
    private void drawFooterIcon(Canvas cv, boolean cloud, float x, float y, float size, int a) {
        float k = size / 24f;
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(2 * k);
        p.setStrokeCap(Paint.Cap.ROUND);
        p.setColor(Color.WHITE);
        p.setAlpha(a);
        if (cloud) {
            Path path = new Path();
            path.moveTo(x + 17.5f * k, y + 19 * k);
            path.lineTo(x + 9 * k, y + 19 * k);
            path.arcTo(new RectF(x + 2 * k, y + 5 * k, x + 16 * k, y + 19 * k), 90, 200);
            path.arcTo(new RectF(x + 13 * k, y + 10 * k, x + 22 * k, y + 19 * k), 250, 200);
            cv.drawPath(path, p);
        } else {
            cv.drawRoundRect(new RectF(x + 5 * k, y + 2 * k, x + 19 * k, y + 22 * k), 2 * k, 2 * k, p);
            cv.drawPoint(x + 12 * k, y + 18 * k, p);
        }
    }

    /** cubic-bezier(x1, y1, x2, y2) at time t (solved for x by bisection). */
    private static float bezier(float x1, float y1, float x2, float y2, float t) {
        if (t <= 0) return 0;
        if (t >= 1) return 1;
        float lo = 0, hi = 1, u = t;
        for (int k = 0; k < 24; k++) {
            u = (lo + hi) / 2;
            float x = 3 * (1 - u) * (1 - u) * u * x1 + 3 * (1 - u) * u * u * x2 + u * u * u;
            if (x < t) lo = u;
            else hi = u;
        }
        return 3 * (1 - u) * (1 - u) * u * y1 + 3 * (1 - u) * u * u * y2 + u * u * u;
    }
}
