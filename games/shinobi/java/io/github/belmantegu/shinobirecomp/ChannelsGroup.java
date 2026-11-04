package io.github.belmantegu.shinobirecomp;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.net.Uri;
import android.view.MotionEvent;
import android.view.View;


import io.github.belmantegu.ds.android.DsDialog;
import io.github.belmantegu.ds.android.DsKit;
import io.github.belmantegu.ds.core.DsMetrics;
import io.github.belmantegu.ds.core.GameTheme;

/**
 * "Follow the channels" on the home screen (the Super Meat Boy port's ChannelsGroup, from the Goose port,
 * in the design system's look): a caption pill over two rows, each the channel's avatar on an opaque square
 * plate and its name on a pill, everything left aligned. A tap asks first, naming the destination
 * (youtube.com), then opens the channel in the YouTube app or the browser. The touch overlay's opacity
 * never applies here: the avatars are always opaque.
 */
final class ChannelsGroup extends View {
    /** Drawable resource, name shown, channel address. */
    static final String[][] CHANNELS = {
        {"channel_belmante", "Belmante", "https://www.youtube.com/@belmante"},
        {"channel_bruno", "Bruno", "https://www.youtube.com/@BrunoSousaf"},
    };

    private final Activity activity;
    private final DsKit k;
    private final String caption;
    private final Bitmap[] img = new Bitmap[CHANNELS.length];
    private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
    private final RectF pill = new RectF(), box = new RectF();
    private final RectF[] plates = {new RectF(), new RectF()}, names = {new RectF(), new RectF()}, rows = {new RectF(), new RectF()};
    private final Path clip = new Path();
    private int down = -1;
    private boolean flow;

    ChannelsGroup(Activity activity, DsKit kit) {
        super(activity);
        this.activity = activity;
        this.k = kit;
        caption = activity.getString(R.string.channels_caption);
        for (int i = 0; i < CHANNELS.length; i++) {
            int res = activity.getResources().getIdentifier(CHANNELS[i][0], "drawable", activity.getPackageName());
            if (res != 0) img[i] = BitmapFactory.decodeResource(activity.getResources(), res);
        }
        setContentDescription(caption + ": " + CHANNELS[0][1] + ", " + CHANNELS[1][1]);
        setClickable(true);
    }

    /** The plate's side: at least a touch target. */
    private float side() { return k.touch(5.2f); }

    private float gap() { return k.cq(DsMetrics.S2); }

    private void text(float units, int color) {
        k.text(p, k.body, units, color);
        p.setFakeBoldText(true);
    }

    /** Chips side by side, wrapping at the available width (the split home), instead of one under another. */
    ChannelsGroup flow(boolean on) {
        flow = on;
        requestLayout();
        return this;
    }

    // The caption pill on top, then the chips (avatar plate + name pill): one per row, or as many per row as the width allows.
    @Override
    protected void onMeasure(int wSpec, int hSpec) {
        float side = side(), g = gap(), pad = k.cq(DsMetrics.S3);
        int mode = MeasureSpec.getMode(wSpec);
        float maxW = !flow ? 0 : mode == MeasureSpec.UNSPECIFIED ? Float.MAX_VALUE : MeasureSpec.getSize(wSpec) - 1;
        text(DsMetrics.T_DESC, k.t.fg);
        p.setLetterSpacing(.08f);  // measured as it is drawn, or the caption runs past its pill
        pill.set(0, 0, p.measureText(caption) + 2 * pad, k.cq(DsMetrics.BADGE_H + DsMetrics.S1));
        p.setLetterSpacing(0);
        float w = pill.right, y = pill.bottom + g, x = 0;
        text(DsMetrics.T_BODY, k.t.fg);
        for (int i = 0; i < CHANNELS.length; i++) {
            float nameW = p.measureText(CHANNELS[i][1]) + 2 * pad, chipW = side + g + nameW;
            if (x > 0 && x + chipW > maxW) {  // does not fit on this row: the next one
                x = 0;
                y += side + g;
            }
            plates[i].set(x, y, x + side, y + side);
            float nh = side * .6f, nx = x + side + g;
            names[i].set(nx, y + (side - nh) / 2f, nx + nameW, y + (side + nh) / 2f);
            rows[i].set(x, y, names[i].right, y + side);
            w = Math.max(w, names[i].right);
            x = names[i].right + g;
        }
        setMeasuredDimension((int) Math.ceil(w) + 1, (int) Math.ceil(y + side) + 1);
    }

    @Override
    protected void onDraw(Canvas c) {
        GameTheme t = k.t;
        float rSm = k.cq(t.rSm), rMd = k.cq(t.rMd), inset = side() * .06f;
        p.setStyle(Paint.Style.FILL);
        p.setColor(DsKit.alpha(t.surface, .9f));
        c.drawRoundRect(pill, rSm, rSm, p);
        text(DsMetrics.T_DESC, t.dim);
        p.setLetterSpacing(.08f);
        c.drawText(caption, pill.left + k.cq(DsMetrics.S3), DsKit.baseline(p, pill.centerY()), p);
        p.setLetterSpacing(0);
        for (int i = 0; i < CHANNELS.length; i++) {
            RectF pl = plates[i];
            p.setStyle(Paint.Style.FILL);
            p.setColor(t.surface);  // opaque: the avatars never fade
            c.drawRoundRect(pl, rMd, rMd, p);
            p.setColor(DsKit.alpha(t.surface, .9f));
            c.drawRoundRect(names[i], rSm, rSm, p);
            text(DsMetrics.T_BODY, down == i ? t.accent : t.fg);
            c.drawText(CHANNELS[i][1], names[i].left + k.cq(DsMetrics.S3), DsKit.baseline(p, names[i].centerY()), p);
            if (img[i] != null) {
                box.set(pl.left + inset, pl.top + inset, pl.right - inset, pl.bottom - inset);
                clip.reset();
                clip.addRoundRect(box, Math.max(0, rMd - inset), Math.max(0, rMd - inset), Path.Direction.CW);
                c.save();
                c.clipPath(clip);
                p.setColor(GameTheme.WHITE);
                c.drawBitmap(img[i], null, box, p);
                c.restore();
            }
            if (down == i) {
                p.setStyle(Paint.Style.STROKE);
                p.setStrokeWidth(k.cq(DsMetrics.RING));
                p.setColor(t.focus);
                c.drawRoundRect(pl, rMd, rMd, p);
                c.drawRoundRect(names[i], rSm, rSm, p);
                p.setStyle(Paint.Style.FILL);
            }
        }
    }

    private int rowAt(float x, float y) {
        for (int i = 0; i < rows.length; i++) if (rows[i].contains(x, y)) return i;
        return -1;
    }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN:
                down = rowAt(e.getX(), e.getY());
                invalidate();
                return down >= 0;
            case MotionEvent.ACTION_MOVE:
                if (down >= 0 && rowAt(e.getX(), e.getY()) != down) {
                    down = -1;
                    invalidate();
                }
                return true;
            case MotionEvent.ACTION_UP: {
                int hit = down >= 0 && rowAt(e.getX(), e.getY()) == down ? down : -1;
                down = -1;
                invalidate();
                if (hit >= 0) {
                    performClick();
                    confirm(hit);
                }
                return true;
            }
            case MotionEvent.ACTION_CANCEL:
                down = -1;
                invalidate();
                return true;
            default:
                return true;
        }
    }

    @Override
    public boolean performClick() { return super.performClick(); }

    /** Asks before leaving the app, naming where the link goes. */
    void confirm(int i) {
        final String url = CHANNELS[i][2];
        String host = Uri.parse(url).getHost();
        DsDialog.with(activity).icon("external-link").small().title(CHANNELS[i][1])
                .message(activity.getString(R.string.channels_open, host))
                .button("external-link", activity.getString(R.string.ds_cap_open), () -> open(activity, url))
                .button(activity.getString(android.R.string.cancel), null)
                .show();
    }

    /** Opens a link in the app that handles it or the browser; says so when none can. */
    static void open(Activity a, String url) {
        try {
            a.startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
        } catch (ActivityNotFoundException e) {
            DsDialog.alert(a, a.getString(R.string.link_fail, url));
        }
    }
}
