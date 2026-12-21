package io.github.belmantegu.usfivpc;

import android.graphics.Bitmap;
import android.graphics.BlendMode;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RadialGradient;
import android.graphics.Rect;
import android.graphics.RectF;
import android.graphics.Shader;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * The launcher's drawing kit, in the mock-up's 1080p units (docs/mockups/launcher-game.css): the game's pictures in
 * their boxes (with an opacity, a blend mode, a colour filter), its text (white, a thin dark rim and a soft drop shadow:
 * the .txt rule, the descriptions' and the hints' lighter ones), line boxes laid out as the browser does (the baseline
 * from the font's own ascent and descent), wrapped paragraphs, the hint bar with the pad's buttons (A, B, X, the
 * d-pad, LB / RB, START), the ULTRA badge and the dark capsules.
 * Paints and gradients are made once and reused: onDraw allocates almost nothing.
 * What it does not do: decide where anything goes (MenuScreens) or animate (MenuAnim).
 */
final class MenuStyle {
    static final int WHITE = 0xFFFFFFFF;
    /** text shadows: the game's .txt, the descriptions', the hints', the plain look's poster title */
    static final int GAME = 0, DESC = 1, HINT = 2, POSTER = 3;

    final MenuArt art;
    private final Paint img = new Paint(Paint.FILTER_BITMAP_FLAG | Paint.ANTI_ALIAS_FLAG);
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    final Paint tp = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint.FontMetrics fm = new Paint.FontMetrics();
    private final Rect src = new Rect();
    private final RectF dst = new RectF();
    private final Path path = new Path();
    private final Map<String, Shader> shaders = new HashMap<>();

    MenuStyle(MenuArt art) { this.art = art; }

    // ---- pictures ----

    /** A whole picture into a box. */
    void pic(Canvas c, String name, float x, float y, float w, float h, float alpha) { pic(c, art.get(name), null, x, y, w, h, alpha, null, null); }

    /** Part of a picture (src in the picture's own pixels, null: all of it) into a box, with a blend mode and filter. */
    void pic(Canvas c, Bitmap b, RectF part, float x, float y, float w, float h, float alpha, BlendMode blend, ColorFilter filter) {
        if (b == null || alpha <= 0.004f) return;
        img.setAlpha(Math.round(255 * Math.min(1, alpha)));
        img.setBlendMode(blend);
        img.setColorFilter(filter);
        dst.set(x, y, x + w, y + h);
        if (part == null) c.drawBitmap(b, null, dst, img);
        else {
            src.set(Math.round(part.left), Math.round(part.top), Math.round(part.right), Math.round(part.bottom));
            c.drawBitmap(b, src, dst, img);
        }
        img.setBlendMode(null);
        img.setColorFilter(null);
    }


    private final Map<String, Bitmap> bakedMaps = new HashMap<>();

    /**
     * Full-stage gradients (the vignettes, the shades) painted once into a quarter-size picture and drawn as one:
     * two gradient passes over the whole screen cost 4 ms a frame on a weak GPU, a picture almost nothing (they are
     * smooth, so the smaller size does not show).
     */
    void baked(Canvas c, String key, float W, java.util.function.Supplier<Shader[]> layers) {
        String k = key + W;
        Bitmap b = bakedMaps.get(k);
        if (b == null) {
            b = Bitmap.createBitmap(Math.max(1, Math.round(W / 4)), 270, Bitmap.Config.ARGB_8888);
            Canvas bc = new Canvas(b);
            bc.scale(.25f, .25f);
            Paint p = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.DITHER_FLAG);
            for (Shader s : layers.get()) { p.setShader(s); bc.drawRect(0, 0, W, 1080, p); }
            bakedMaps.put(k, b);
        }
        pic(c, b, null, 0, 0, W, 1080, 1, null, null);
    }

    /** Forget the shaders made from pictures (new pictures were decoded). */
    void reset() { shaders.clear(); }

    /** A shader made once under a key (gradients of a given stage width). */
    Shader shader(String key, java.util.function.Supplier<Shader> make) {
        Shader s = shaders.get(key);
        if (s == null) { s = make.get(); shaders.put(key, s); }
        return s;
    }

    void rect(Canvas c, float x0, float y0, float x1, float y1, int color) {
        fill.setShader(null);
        fill.setColor(color);
        c.drawRect(x0, y0, x1, y1, fill);
    }

    void rect(Canvas c, float x0, float y0, float x1, float y1, Shader s, float alpha) {
        fill.setShader(s);
        fill.setAlpha(Math.round(255 * Math.min(1, alpha)));
        c.drawRect(x0, y0, x1, y1, fill);
        fill.setShader(null);
        fill.setAlpha(255);
    }

    // ---- text ----

    /** Sets up the text paint: a face, a size (px), a colour, letter spacing in px, an alignment. */
    Paint font(android.graphics.Typeface face, float size, int color, float spacingPx, Paint.Align align) {
        tp.setTypeface(face);
        tp.setTextSize(size);
        tp.setColor(color);
        tp.setLetterSpacing(spacingPx / size);
        tp.setTextAlign(align);
        tp.setShader(null);
        tp.clearShadowLayer();
        return tp;
    }

    float width(String s) { return tp.measureText(s); }

    /** The baseline of a line box of height lh (0: "normal", the font's own) whose top is top, as CSS centres it. */
    float base(float top, float lh) {
        tp.getFontMetrics(fm);
        float h = fm.descent - fm.ascent;
        return top + ((lh > 0 ? lh : h) - h) / 2 - fm.ascent;
    }

    /** The font's own line height ("normal"). */
    float lineHeight() { tp.getFontMetrics(fm); return fm.descent - fm.ascent; }

    /** The baseline that centres the text's line box on cy (flex's align-items: center). */
    float centre(float cy) { tp.getFontMetrics(fm); return cy - (fm.ascent + fm.descent) / 2; }

    /** Text with one of the game's shadows, in the paint's colour times alpha. */
    void text(Canvas c, String s, float x, float base, float alpha, int shadow) {
        if (alpha <= 0.004f || s.isEmpty()) return;
        int col = tp.getColor(), a = Math.round((col >>> 24) * Math.min(1, alpha));
        tp.setColor((a << 24) | (col & 0xFFFFFF));
        switch (shadow) {
            case DESC:                                    /* 0 0 2px #000, 2px 2px 2px rgba(0,0,0,.8) */
                tp.setShadowLayer(2, 2, 2, black(.8f * alpha)); c.drawText(s, x, base, tp);
                tp.setShadowLayer(2, 0, 0, black(alpha)); c.drawText(s, x, base, tp);
                break;
            case HINT:                                    /* 0 0 2px #000 */
                tp.setShadowLayer(2, 0, 0, black(alpha)); c.drawText(s, x, base, tp);
                break;
            case POSTER:                                  /* 3px 3px 0 #a00, 0 0 4px #000 */
                tp.setShadowLayer(4, 0, 0, black(alpha)); c.drawText(s, x, base, tp);
                tp.setShadowLayer(.5f, 3, 3, (Math.round(255 * alpha) << 24) | 0xAA0000); c.drawText(s, x, base, tp);
                break;
            default:                                      /* 0 0 2px #000 (twice), 3px 3px 3px rgba(0,0,0,.85) */
                tp.setShadowLayer(3, 3, 3, black(.85f * alpha)); c.drawText(s, x, base, tp);
                tp.setShadowLayer(2, 0, 0, black(alpha)); c.drawText(s, x, base, tp);
                c.drawText(s, x, base, tp);
                break;
        }
        tp.clearShadowLayer();
        tp.setColor(col);
    }

    private static int black(float a) { return Math.round(255 * Math.max(0, Math.min(1, a))) << 24; }

    /** Lines of s: its own breaks, then words wrapped at max px (white-space: normal). */
    List<String> wrap(String s, float max) {
        List<String> out = new ArrayList<>();
        for (String para : s.split("\n")) {
            StringBuilder line = new StringBuilder();
            for (String w : para.split(" ")) {
                String t = line.length() == 0 ? w : line + " " + w;
                if (line.length() > 0 && tp.measureText(t) > max) { out.add(line.toString()); line = new StringBuilder(w); }
                else line = new StringBuilder(t);
            }
            out.add(line.toString());
        }
        return out;
    }

    // ---- shapes ----

    /** A dark rounded box with an inner ring (the hint bar, the import box, the messages). */
    void capsule(Canvas c, RectF r, float radius, int color, int ring, float ringW, float glow, float alpha) {
        fill.setShader(null);
        fill.setStyle(Paint.Style.FILL);
        fill.setColor(mul(color, alpha));
        if (glow > 0) fill.setShadowLayer(glow, 0, 0, black(.6f * alpha));
        c.drawRoundRect(r, radius, radius, fill);
        fill.clearShadowLayer();
        if (ringW > 0) {
            fill.setStyle(Paint.Style.STROKE);
            fill.setStrokeWidth(ringW);
            fill.setColor(mul(ring, alpha));
            dst.set(r.left + ringW / 2, r.top + ringW / 2, r.right - ringW / 2, r.bottom - ringW / 2);
            c.drawRoundRect(dst, radius - ringW / 2, radius - ringW / 2, fill);
            fill.setStyle(Paint.Style.FILL);
        }
    }

    /** The title's buttons (ESCOLHER PASTA, JOGO PRONTO): linear-gradient(#3a3a3a, #111), a light 2 px ring. */
    void button(Canvas c, RectF r, float radius, float glow) {
        capsule(c, r, radius, 0xFF111111, 0, 0, glow, 1);
        fill.setShader(shader("button" + r.top + "/" + r.height(), () -> new LinearGradient(0, r.top, 0, r.bottom, 0xFF3A3A3A, 0xFF111111, Shader.TileMode.CLAMP)));
        c.drawRoundRect(r, radius, radius, fill);
        fill.setShader(null);
        capsule(c, r, radius, 0, 0x2EFFFFFF, 2, 0, 1);
    }

    static int mul(int color, float alpha) {
        return (Math.round((color >>> 24) * Math.max(0, Math.min(1, alpha))) << 24) | (color & 0xFFFFFF);
    }

    /** The ULTRA badge (the edition mark on a dark plate rounded on the left), its version under it when ver != null. */
    void badge(Canvas c, float x, float y, String ver, float alpha) {
        float[] rad = {26, 26, 0, 0, 0, 0, 26, 26};
        dst.set(x, y, x + 400, y + 143);
        path.reset();
        path.addRoundRect(dst, rad, Path.Direction.CW);
        fill.setShader(shader("badge", () -> new LinearGradient(0, 0, 400, 0, new int[] {0xED161B1B, 0xE61A1E1E, 0x8C1E2020},
                new float[] {0, .7f, 1}, Shader.TileMode.CLAMP)));
        fill.setAlpha(Math.round(255 * alpha));
        fill.setShadowLayer(5, 0, 0, black(.8f * alpha));
        c.save();
        c.translate(x, y);
        path.offset(-x, -y);
        c.drawPath(path, fill);
        fill.clearShadowLayer();
        fill.setShader(null);
        fill.setStyle(Paint.Style.STROKE);
        fill.setStrokeWidth(3);
        fill.setColor(mul(0x737D7D7D, alpha));
        path.reset();
        dst.set(1.5f, 1.5f, 400 - 1.5f, 143 - 1.5f);
        path.addRoundRect(dst, new float[] {24.5f, 24.5f, 0, 0, 0, 0, 24.5f, 24.5f}, Path.Direction.CW);
        c.drawPath(path, fill);
        fill.setStyle(Paint.Style.FILL);
        c.restore();
        pic(c, "badge", x + 41, y - 23, 187, 187, alpha);
        if (ver != null) {
            font(art.rodin, 31, WHITE, .5f, Paint.Align.CENTER);
            text(c, ver, x - 45 + 135, base(y + 162, 0), alpha, GAME);
        }
    }

    // ---- the pad's buttons, as the hints draw them ----

    /** A button's width (px) as the hint bar lays it out. */
    float iconWidth(String k) {
        switch (k) {
            case "start": return pill("START") + 0;
            case "change": return 40;
            case "page": return pill("LB") + 4 + pill("RB");
            default: return 33;
        }
    }

    private float pill(String s) {
        float size = tp.getTextSize();
        android.graphics.Typeface face = tp.getTypeface();
        tp.setTypeface(art.rodin);
        tp.setTextSize(22);
        tp.setLetterSpacing(0);
        float w = tp.measureText(s) + 8;
        tp.setTypeface(face);
        tp.setTextSize(size);
        return w;
    }

    /** Draws a button (ok A, back B, def X, change the d-pad, page LB RB, start, or "LB" / "RB") left at x, centred on cy. */
    float icon(Canvas c, String k, float x, float cy, float alpha) {
        switch (k) {
            case "ok": return round(c, "A", 0xFF7CF27A, 0xFF128A10, 0xFF063B05, x, cy, alpha);
            case "back": return round(c, "B", 0xFFFF7A6A, 0xFFB8120A, 0xFF3D0401, x, cy, alpha);
            case "def": return round(c, "X", 0xFF8AB8FF, 0xFF1749B8, 0xFF041A40, x, cy, alpha);
            case "check": return round(c, "✓", 0xFF7CF27A, 0xFF128A10, 0xFF063B05, x, cy, alpha);
            case "change": return dpad(c, x, cy, alpha);
            case "page": { float w = key(c, "LB", x, cy, alpha); return w + 4 + key(c, "RB", x + w + 4, cy, alpha); }
            case "start": return key(c, "START", x, cy, alpha);
            default: return key(c, k, x, cy, alpha);
        }
    }

    /** a round face button: a radial gradient lit at 40% 30%, a dark ring, a shade at the bottom, the letter */
    private float round(Canvas c, String letter, int lit, int dark, int ink, float x, float cy, float alpha) {
        c.save();
        c.translate(x, cy - 16.5f);
        fill.setShader(null);
        fill.setColor(mul(0x99000000, alpha));
        c.drawCircle(16.5f, 16.5f, 18.5f, fill);
        fill.setShader(shader("btn" + letter, () -> new RadialGradient(13.2f, 9.9f, 30.4f, new int[] {lit, dark, dark},
                new float[] {0, .7f, 1}, Shader.TileMode.CLAMP)));
        fill.setAlpha(Math.round(255 * alpha));
        c.drawCircle(16.5f, 16.5f, 16.5f, fill);
        fill.setShader(shader("btnshade", () -> new LinearGradient(0, 18, 0, 33, 0, 0x73000000, Shader.TileMode.CLAMP)));
        c.drawCircle(16.5f, 16.5f, 16.5f, fill);
        fill.setShader(null);
        if (letter.equals("✓")) {                         /* the tick, drawn: the game's fonts have none */
            fill.setStyle(Paint.Style.STROKE);
            fill.setStrokeWidth(3.6f);
            fill.setStrokeCap(Paint.Cap.ROUND);
            fill.setStrokeJoin(Paint.Join.ROUND);
            fill.setColor(mul(ink, alpha));
            path.reset();
            path.moveTo(9.5f, 17.5f);
            path.lineTo(14.5f, 22.5f);
            path.lineTo(24, 11);
            c.drawPath(path, fill);
            fill.setStyle(Paint.Style.FILL);
        } else {
            font(art.rodin, 21, ink, 0, Paint.Align.CENTER);
            tp.setAlpha(Math.round(255 * alpha));
            c.drawText(letter, 16.5f, centre(16.5f), tp);
        }
        c.restore();
        return 33;
    }

    /** a grey key (LB, RB, START): a rounded rectangle 27 high, its word in dark capitals */
    private float key(Canvas c, String word, float x, float cy, float alpha) {
        float w = pill(word);
        c.save();
        c.translate(x, cy - 13.5f);
        fill.setShader(null);
        fill.setColor(mul(0x99000000, alpha));
        dst.set(-2, -2, w + 2, 29);
        c.drawRoundRect(dst, 7, 7, fill);
        fill.setShader(shader("key", () -> new LinearGradient(0, 0, 0, 27, 0xFFF4F4F4, 0xFF9A9A9A, Shader.TileMode.CLAMP)));
        fill.setAlpha(Math.round(255 * alpha));
        dst.set(0, 0, w, 27);
        c.drawRoundRect(dst, 5, 5, fill);
        fill.setShader(null);
        font(art.rodin, 22, 0xFF222222, 0, Paint.Align.CENTER);
        tp.setAlpha(Math.round(255 * alpha));
        c.drawText(word, w / 2, centre(13.5f), tp);
        c.restore();
        return w;
    }

    /** the d-pad (MUDAR): a grey oval with the cross on it */
    private float dpad(Canvas c, float x, float cy, float alpha) {
        c.save();
        c.translate(x, cy - 16.5f);
        fill.setShader(null);
        fill.setColor(mul(0x99000000, alpha));
        dst.set(-2, -2, 42, 35);
        c.drawOval(dst, fill);
        fill.setShader(shader("dpad", () -> new RadialGradient(20, 16.5f, 25.9f, new int[] {0xFFDDDDDD, 0xFFDDDDDD, 0xFF666666, 0xFF666666},
                new float[] {0, .25f, .7f, 1}, Shader.TileMode.CLAMP)));
        fill.setAlpha(Math.round(255 * alpha));
        dst.set(0, 0, 40, 33);
        c.drawOval(dst, fill);
        fill.setShader(null);
        fill.setColor(mul(0xFF222222, alpha));
        dst.set(13, 14.5f, 27, 18.5f);
        c.drawRoundRect(dst, 1.5f, 1.5f, fill);
        dst.set(18, 9.5f, 22, 23.5f);
        c.drawRoundRect(dst, 1.5f, 1.5f, fill);
        c.restore();
        return 40;
    }

    /**
     * The hint bar: a dark capsule centred on cx at top, each hint a button and its word (Seurat 31); hit gets each
     * hint's box (stage units) and its key.
     */
    void hints(Canvas c, String[][] list, float cx, float top, float alpha, java.util.function.BiConsumer<RectF, String> hit) {
        if (alpha <= 0.004f) return;
        font(art.seurat, 31, WHITE, 0, Paint.Align.LEFT);
        float total = 44, gap = 14;
        float[] ws = new float[list.length];
        for (int i = 0; i < list.length; i++) {
            ws[i] = iconWidth(list[i][0]) + 4 + tp.measureText(list[i][1]);
            total += ws[i] + (i > 0 ? gap : 0);
        }
        float x = cx - total / 2, cy = top + 32;
        dst.set(x, top, x + total, top + 64);
        capsule(c, new RectF(dst), 32, 0xB8080808, 0x406E6E6E, 2, 0, alpha);
        x += 22;
        for (int i = 0; i < list.length; i++) {
            float iw = icon(c, list[i][0], x, cy, alpha);
            font(art.seurat, 31, WHITE, 0, Paint.Align.LEFT);
            text(c, list[i][1], x + iw + 4, centre(cy), alpha, HINT);
            if (hit != null) hit.accept(new RectF(x - 7, top, x + ws[i] + 7, top + 64), list[i][0]);
            x += ws[i] + gap;
        }
    }
}
