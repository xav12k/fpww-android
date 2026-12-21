package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.RectF;
import android.view.View;

import io.github.belmantegu.ds.android.PerfLog;
import io.github.belmantegu.ds.core.FpsStats;

import java.util.Locale;

/**
 * The FPS counter plate at the top centre while playing (clear of the pad's BACK and START keys) (Options, Game, FPS counter: simple = fps and frame time, full =
 * also the worst frame and the game thread's CPU time). Fed by the runtime's [perf] lines (log tag UsfPerf) that
 * PerfLog reads from logcat; refreshed every half second.
 */
final class FpsView extends View {
    private final Look k;
    private final FpsStats stats = new FpsStats();
    private int mode;   /* 0 off, 1 simple, 2 full */
    private String cpu = "";

    FpsView(Context c) {
        super(c);
        k = Look.of(c);
        setWillNotDraw(false);
    }

    void setMode(int m) {
        mode = m;
        setVisibility(m == 0 ? GONE : VISIBLE);
        removeCallbacks(tick);
        if (m != 0) post(tick);
    }

    private final Runnable tick = new Runnable() {
        @Override public void run() {
            String tail = PerfLog.tailText();
            for (String line : tail.split("\n")) {
                if (!line.contains("[perf]")) continue;
                stats.feed(line);
                int g = line.indexOf("game ");
                if (g >= 0) cpu = line.substring(g + 5).split(",")[0].trim();
            }
            invalidate();
            if (mode != 0) postDelayed(this, 500);
        }
    };

    @Override
    protected void onDraw(Canvas c) {
        if (mode == 0) return;
        Paint num = k.text(k.barlow, 15, Look.OK, false), rest = k.text(k.barlow, 15, Look.FG, false);
        String n = stats.has ? String.format(Locale.ROOT, "%.0f", stats.fps) : "--";
        String r = stats.has ? String.format(Locale.ROOT, " fps · %.1f ms", stats.avgMs) : " fps";
        if (mode == 2 && stats.has) r += String.format(Locale.ROOT, " · worst %.1f ms · CPU %s ms", stats.worstMs, cpu);
        float w = num.measureText(n) + rest.measureText(r) + k.px(28);
        RectF p = new RectF(getWidth() / 2f - w / 2, k.px(12), getWidth() / 2f + w / 2, k.px(12 + 30));   /* top centre */
        k.plate(c, p, Look.PLATE);
        Look.centred(c, n, p.left + k.px(14), p.centerY(), num);
        Look.centred(c, r, p.left + k.px(14) + num.measureText(n), p.centerY(), rest);
    }
}
