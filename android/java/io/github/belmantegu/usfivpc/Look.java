package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.DashPathEffect;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.graphics.fonts.Font;
import android.graphics.fonts.FontFamily;

import java.util.ArrayList;
import java.util.List;

/**
 * The look of the launcher, the pause menu and the editor, as docs/mockups/launcher.html draws it: sizes are in the
 * mockup's units (the screen is 540 units tall, 1170 on a 19.5:9 phone), so u = screen height / 540. The game's own
 * menu style: white Montserrat capitals with a light outline, the red brush gradient under the selected item, the
 * title in Permanent Marker on the brush, dark plates with one corner radius, the A / B / LB / RB glyphs with their
 * letter at the exact centre.
 */
final class Look {
    static final int FG = 0xFFF6EFE6, DIM = 0xFFC9B7A6, OK = 0xFF9BE35F, WARN = 0xFFFF8A4C, FOCUS = 0xFFFFD84A, PLATE = 0xD114100D;
    static final float R = 22;                                            /* the one corner radius of every plate */

    final float u;
    final Typeface m300, m500, m800, marker, anton, barlow;

    private static Look shared;

    static Look of(Context c) {
        float h = Math.min(c.getResources().getDisplayMetrics().widthPixels, c.getResources().getDisplayMetrics().heightPixels);
        if (shared == null || Math.abs(shared.u - h / 540f) > 0.01f) shared = new Look(c, h / 540f);
        return shared;
    }

    private Look(Context c, float u) {
        this.u = u;
        m300 = montserrat(c, 300);
        m500 = montserrat(c, 500);
        m800 = montserrat(c, 800);
        marker = c.getResources().getFont(R_font("permanent_marker", c));
        anton = c.getResources().getFont(R_font("anton", c));
        barlow = c.getResources().getFont(R_font("barlow_semi_condensed_semibold", c));
    }

    private static int R_font(String name, Context c) { return c.getResources().getIdentifier(name, "font", c.getPackageName()); }

    /** Montserrat is a variable font: one weight of it. */
    private static Typeface montserrat(Context c, int weight) {
        try {
            Font f = new Font.Builder(c.getResources(), R_font("montserrat", c)).setWeight(weight)
                    .setFontVariationSettings("'wght' " + weight).build();
            return new Typeface.CustomFallbackBuilder(new FontFamily.Builder(f).build()).build();
        } catch (Exception e) {
            return Typeface.create(Typeface.SANS_SERIF, weight >= 700 ? Typeface.BOLD : Typeface.NORMAL);
        }
    }

    float px(float units) { return units * u; }

    /** A text paint: the face, a size in units, white, with the game's light outline (a dark halo, no drop). */
    Paint text(Typeface face, float size, int color, boolean outline) {
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setTypeface(face);
        p.setTextSize(px(size));
        p.setColor(color);
        if (outline) p.setShadowLayer(px(1.6f), 0, px(0.6f), 0xE6000000);
        return p;
    }

    /** A dark plate with the one radius. */
    void plate(Canvas c, RectF r, int color) {
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setColor(color);
        c.drawRoundRect(r, px(R), px(R), p);
    }

    /** The red brush stroke under a selected item: one gradient, soft at both ends. */
    void brush(Canvas c, RectF r) {
        Path path = new Path();
        float w = r.width(), h = r.height(), x = r.left, y = r.top;
        path.moveTo(x, y + h * 15 / 60f);
        path.cubicTo(x + w * 70 / 600f, y + h * 8 / 60f, x + w * 160 / 600f, y + h * 6 / 60f, x + w * 260 / 600f, y + h * 7 / 60f);
        path.cubicTo(x + w * 360 / 600f, y + h * 8 / 60f, x + w * 470 / 600f, y + h * 5 / 60f, x + w, y + h * 10 / 60f);
        path.lineTo(x + w, y + h * 50 / 60f);
        path.cubicTo(x + w * 480 / 600f, y + h * 56 / 60f, x + w * 360 / 600f, y + h * 53 / 60f, x + w * 250 / 600f, y + h * 55 / 60f);
        path.cubicTo(x + w * 140 / 600f, y + h * 57 / 60f, x + w * 80 / 600f, y + h * 54 / 60f, x, y + h * 49 / 60f);
        path.close();
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setShader(new LinearGradient(r.left, 0, r.right, 0,
                new int[] {0x00B30F14, 0xEBC8141A, 0xE0B20E14, 0x598A0B0E, 0x007A0A0C}, new float[] {0, .16f, .62f, .86f, 1}, Shader.TileMode.CLAMP));
        c.drawPath(path, p);
    }

    /** A title in brush letters on the brush stroke (OPTIONS, PAUSE), in a box right-anchored at the top. */
    void title(Canvas c, String text, float right, float top) {
        RectF box = new RectF(right - px(420), top, right, top + px(96));
        brush(c, new RectF(box.left - px(10), box.top + px(18), box.right + px(40), box.bottom - px(10)));
        Paint p = text(marker, 64, 0xFFFFFFFF, true);
        p.setTextAlign(Paint.Align.CENTER);
        c.save();
        c.rotate(-4, box.centerX(), box.centerY());
        c.drawText(text, box.centerX(), box.centerY() - (p.descent() + p.ascent()) / 2, p);
        c.restore();
    }

    /** A controller glyph: "a" green, "b" red (circles), "lb" a light rounded key (LB / RB); the letter at the exact centre. */
    float glyph(Canvas c, String kind, String letter, float left, float cy) {
        boolean key = kind.equals("lb");
        float w = px(key ? 34 : 24), h = px(24);
        RectF r = new RectF(left, cy - h / 2, left + w, cy + h / 2);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        if (key) {
            p.setShader(new LinearGradient(0, r.top, 0, r.bottom, 0xFFE8E8EC, 0xFF9A9CA4, Shader.TileMode.CLAMP));
            c.drawRoundRect(r, px(7), px(7), p);
        } else {
            boolean a = kind.equals("a");
            p.setShader(new RadialGradient(r.left + w * .4f, r.top + h * .3f, w * .75f,
                    a ? new int[] {0xFFB9F58C, 0xFF3FA524, 0xFF1D6A12} : new int[] {0xFFFFB0A0, 0xFFD8291A, 0xFF821008},
                    new float[] {0, .55f, 1}, Shader.TileMode.CLAMP));
            c.drawOval(r, p);
            p.setShader(null);
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(px(1.5f));
            p.setColor(0x99000000);
            c.drawOval(r, p);
        }
        Paint t = text(m800, key ? 11 : 13, key ? 0xFF222222 : kind.equals("a") ? 0xFF0B2A06 : 0xFF3A0602, false);
        t.setTextAlign(Paint.Align.CENTER);
        android.graphics.Rect b = new android.graphics.Rect();
        t.getTextBounds(letter, 0, letter.length(), b);
        c.drawText(letter, r.centerX(), r.centerY() - b.exactCenterY(), t);   /* the ink's own centre on the glyph's */
        return w;
    }

    /** One entry of a hint pill: glyphs then a label. */
    static final class Hint {
        final String[][] glyphs;   /* {kind, letter} */
        final String label;
        final Runnable action;
        final RectF hit = new RectF();

        Hint(String label, Runnable action, String[]... glyphs) { this.label = label; this.action = action; this.glyphs = glyphs; }
    }

    /** The hint pill, right-anchored at (right, bottom); fills each hint's hit rectangle. */
    void hints(Canvas c, List<Hint> hints, float right, float bottom) {
        Paint t = text(m500, 17, 0xFFFFFFFF, false);
        t.setLetterSpacing(0.02f);
        float h = px(38), gap = px(18), inner = px(6), w = px(10) + px(20);
        List<Float> widths = new ArrayList<>();
        for (Hint x : hints) {
            float iw = 0;
            for (String[] g : x.glyphs) iw += px(g[0].equals("lb") ? 34 : 24) + px(4);
            iw += inner - px(4) + t.measureText(x.label);
            widths.add(iw);
            w += iw;
        }
        w += gap * (hints.size() - 1);
        RectF pill = new RectF(right - w, bottom - h, right, bottom);
        plate(c, pill, PLATE);
        float x = pill.left + px(10), cy = pill.centerY();
        for (int i = 0; i < hints.size(); i++) {
            Hint hn = hints.get(i);
            float start = x;
            for (String[] g : hn.glyphs) x += glyph(c, g[0], g[1], x, cy) + px(4);
            x += inner - px(4);
            c.drawText(hn.label, x, cy - (t.descent() + t.ascent()) / 2, t);
            x = start + widths.get(i) + gap;
            hn.hit.set(start - gap / 2, pill.top, x - gap / 2, pill.bottom);
        }
    }

    /** Draws a text left-aligned, vertically centred on cy. */
    static void centred(Canvas c, String s, float x, float cy, Paint p) {
        c.drawText(s, x, cy - (p.descent() + p.ascent()) / 2, p);
    }

    /** Wraps a text into lines of at most `width` pixels. */
    static List<String> wrap(String s, Paint p, float width) {
        List<String> lines = new ArrayList<>();
        StringBuilder line = new StringBuilder();
        for (String word : s.split(" ")) {
            String next = line.length() == 0 ? word : line + " " + word;
            if (p.measureText(next) > width && line.length() > 0) { lines.add(line.toString()); line = new StringBuilder(word); }
            else line = new StringBuilder(next);
        }
        if (line.length() > 0) lines.add(line.toString());
        return lines;
    }

    /** A ◀ (dir -1) or ▶ (dir 1) of 12 x 14 units from x, centred on cy (the fonts have no such glyph). */
    void triangle(Canvas c, float x, float cy, int dir, Paint p) {
        Path t = new Path();
        float w = px(12), h = px(14);
        if (dir < 0) { t.moveTo(x, cy); t.lineTo(x + w, cy - h / 2); t.lineTo(x + w, cy + h / 2); }
        else { t.moveTo(x + w, cy); t.lineTo(x, cy - h / 2); t.lineTo(x, cy + h / 2); }
        t.close();
        Paint f = new Paint(p);
        f.setStyle(Paint.Style.FILL);
        c.drawPath(t, f);
    }

    /** A dashed ring (the editor's movable buttons). */
    Paint dashed() {
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(px(2.5f));
        p.setColor(0xD9FFD84A);
        p.setPathEffect(new DashPathEffect(new float[] {px(5), px(4)}, 0));
        return p;
    }
}
