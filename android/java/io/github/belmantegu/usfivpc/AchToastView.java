package io.github.belmantegu.usfivpc;

import android.animation.ValueAnimator;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.BitmapShader;
import android.graphics.Canvas;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.os.SystemClock;
import android.view.DisplayCutout;
import android.view.View;
import android.view.WindowInsets;

import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.util.ArrayList;
import java.util.List;

/**
 * The achievement toast, drawn by the app at the screen's own resolution over the game (like the touch pad): the
 * game renders at the Resolution scale's lines and the screen enlarges it, so the runtime's back-buffer card came out
 * soft; on Android the runtime hands every unlock here instead (runtime/src/android_ach.c calls
 * GameActivity.onAchievement) and draws nothing into the game's frame.
 * The look is the Station-Z visual guide's (GUIA-VISUAL-CONQUISTAS.md), as the PC's runtime/src/d3d9/ach_card.c,
 * without the footer and the icon ring (the user's choice): glass #0E0A14 at 88% (no blur), 1 px edge white at 12%
 * (gold at 55% for the 100% one), radius 14, shadow 10 down (outside the card only), the 7 px dot + label (11/600,
 * 0.1 em), the title (17/600, one line, "…"), the description (13/400 at 72%, two lines, "…"), the 64 px icon
 * (cropped to cover, radius 10, or Lucide's trophy on #2A1F33), the 3 px time bar; the compact "+N" card (36 px
 * trophy box, 14/600). Poppins from the APK's assets/fonts (the runtime's runtime/assets/fonts).
 * Where and how big: at the top centre (the guide's centred option, 3.5% down plus the cutout), the guide's measures
 * times s = max(height / 720, min(38% of the width / 420, 360 dp / 420)): on a 21:9 phone the card is ~38% of the
 * width (the guide's height scale gave 27%, small on a 6" screen), capped at 360 dp so a tablet keeps the guide's size.
 * The timeline, the curves and the stack are ach_toast.c's: 24 px down and a fade in 320 ms (0.2, 0.9, 0.3, 1.2), the
 * icon from 60% at 120 ms in 420 ms (0.3, 1.6, 0.5, 1.0), the bar over 4000 ms from 320, out at 4400 rising 8 px in
 * 240 ms (ease-in); 3 at most 10 apart, each 500 ms after the previous, the fourth on into one compact card, the gold
 * one in its place. Reduced motion (the system's animator scale at 0, "Remove animations"): 200 ms fades only.
 * Icons: <data>/achievements/icons/<sha1>.jpg (tools/achievements_pack.py; the runtime names the .ppm copy) or that
 * .ppm, decoded on a worker before the card shows; else the trophy.
 * Cost: nothing when no toast is up (no frame callbacks); while one is, one Canvas pass per display frame.
 * What it does not do: touches (it never takes them), sound, vibration, the footer.
 */
final class AchToastView extends View {
    private static final int PURPLE = 0xFFC000C0, GOLD = 0xFFF2C14E, GLASS = 0xE00E0A14, ICONBG = 0xFF2A1F33,
            WHITE = 0xFFFFFFFF, WHITE72 = 0xB8FFFFFF, EDGE = 0x1FFFFFFF, GOLDEDGE = 0x8CF2C14E;
    private static final long STAGGER = 500;
    private static final String[][] LABEL = {   /* pt, en, es: label, label 100% */
        {"CONQUISTA DESBLOQUEADA", "TODAS AS CONQUISTAS · 100%"}, {"ACHIEVEMENT UNLOCKED", "ALL ACHIEVEMENTS · 100%"},
        {"LOGRO DESBLOQUEADO", "TODOS LOS LOGROS · 100%"}};

    private static final class Toast {
        String title, desc;
        Bitmap icon;
        boolean gold, compact, placed;
        int n, lang;
        long start;
        float y;
    }

    private final List<Toast> slots = new ArrayList<>();
    private final Typeface f400, f600;
    private final Paint p = new Paint(Paint.ANTI_ALIAS_FLAG), shadow = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path card = new Path(), trophy = trophyPath();
    private final RectF r = new RectF();
    private final Matrix m = new Matrix();

    AchToastView(Context c) {
        super(c);
        f400 = font(c, "Poppins-Regular.ttf", Typeface.NORMAL);
        f600 = font(c, "Poppins-SemiBold.ttf", Typeface.BOLD);
        setWillNotDraw(false);
        setClickable(false);
        setFocusable(false);
        setImportantForAccessibility(IMPORTANT_FOR_ACCESSIBILITY_NO);
    }

    private static Typeface font(Context c, String name, int style) {
        try { return Typeface.createFromAsset(c.getAssets(), "fonts/" + name); }
        catch (RuntimeException e) { return Typeface.create(Typeface.SANS_SERIF, style); }
    }

    private static boolean reduced() { return !ValueAnimator.areAnimatorsEnabled(); }
    private static long life() { return reduced() ? 4400 : 4640; }

    // ---- the stack (the UI thread) ----

    /** One new unlock (the icon already decoded, or null for the trophy); lang 0 pt, 1 en, 2 es. */
    void push(String title, String desc, Bitmap icon, boolean gold, int lang) {
        long now = SystemClock.uptimeMillis(), last = 0;
        int normal = 0, live = 0;
        Toast compact = null;
        for (Toast t : slots) {
            if (now - t.start >= life()) continue;
            live++;
            if (t.compact) compact = t;
            else if (!t.gold) normal++;
            last = Math.max(last, t.start);
        }
        long start = live > 0 && last + STAGGER > now ? last + STAGGER : now;
        Toast t = null;
        if (gold && compact != null) t = compact;                               /* the gold one in the compact's place */
        else if (!gold && (normal >= 3 || compact != null)) {                    /* the fourth on: the compact card */
            if (compact != null) compact.n++;
            else { t = new Toast(); t.compact = true; t.n = 1; t.lang = lang; t.start = start; slots.add(t); t = null; }
        } else { t = new Toast(); t.start = start; slots.add(t); }
        if (t != null) {
            t.compact = false;
            t.gold = gold;
            t.lang = lang;
            t.title = title;
            t.desc = desc;
            t.icon = icon;
        }
        postInvalidateOnAnimation();
    }

    /** The pack's icon beside the .ppm path the runtime names: the .jpg (or .png), else the .ppm itself; null = trophy. */
    static Bitmap loadIcon(String ppm) {
        if (ppm == null || ppm.isEmpty()) return null;
        String base = ppm.endsWith(".ppm") ? ppm.substring(0, ppm.length() - 4) : ppm;
        for (String ext : new String[] {".jpg", ".png"}) {
            File f = new File(base + ext);
            if (f.isFile()) { Bitmap b = BitmapFactory.decodeFile(f.getPath()); if (b != null) return b; }
        }
        try (InputStream in = new FileInputStream(ppm)) {                     /* binary P6, 8 bits */
            byte[] all = LauncherActivity.readAll(in);
            int[] pos = {0};
            if (all.length < 2 || all[0] != 'P' || all[1] != '6') return null;
            pos[0] = 2;
            int w = ppmInt(all, pos), h = ppmInt(all, pos), mx = ppmInt(all, pos);
            pos[0]++;
            if (w <= 0 || h <= 0 || w > 512 || h > 512 || mx != 255 || pos[0] + w * h * 3 > all.length) return null;
            int[] px = new int[w * h];
            for (int i = 0, o = pos[0]; i < px.length; i++, o += 3)
                px[i] = 0xFF000000 | (all[o] & 255) << 16 | (all[o + 1] & 255) << 8 | (all[o + 2] & 255);
            return Bitmap.createBitmap(px, w, h, Bitmap.Config.ARGB_8888);
        } catch (Exception e) {
            return null;
        }
    }

    private static int ppmInt(byte[] b, int[] pos) {
        while (pos[0] < b.length && (b[pos[0]] == ' ' || b[pos[0]] == '\n' || b[pos[0]] == '\r' || b[pos[0]] == '\t')) pos[0]++;
        int v = 0;
        while (pos[0] < b.length && b[pos[0]] >= '0' && b[pos[0]] <= '9') v = v * 10 + (b[pos[0]++] - '0');
        return v;
    }

    // ---- the timeline (ach_toast.c's) ----

    private static float bezier(float x1, float y1, float x2, float y2, float x) {   /* CSS cubic-bezier: y at x */
        if (x <= 0) return 0;
        if (x >= 1) return 1;
        float lo = 0, hi = 1, t = x;
        for (int i = 0; i < 24; i++) {
            t = (lo + hi) / 2;
            float u = 1 - t, bx = 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t;
            if (bx < x) lo = t; else hi = t;
        }
        float u = 1 - t;
        return 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t;
    }

    /** alpha, dy (guide px), icon scale, bar */
    private static float[] pose(long ms) {
        float t = ms, a = 1, dy = 0, icon = 1, bar;
        if (reduced()) {
            a = t < 200 ? t / 200 : t > 4200 ? 1 - (t - 4200) / 200 : 1;
            bar = t < 200 ? 1 : 1 - (t - 200) / 4000;
        } else {
            if (t < 320) { float e = bezier(0.2f, 0.9f, 0.3f, 1.2f, t / 320); dy = -24 * (1 - e); a = e; }
            icon = t < 120 ? 0.6f : 0.6f + 0.4f * bezier(0.3f, 1.6f, 0.5f, 1.0f, (t - 120) / 420);
            bar = t < 320 ? 1 : 1 - (t - 320) / 4000;
            if (t >= 4400) { float e = bezier(0.42f, 0, 1, 1, (t - 4400) / 240); dy = -8 * e; a = 1 - e; }
        }
        return new float[] {Math.max(0, Math.min(1, a)), dy, icon, Math.max(0, Math.min(1, bar))};
    }

    // ---- drawing ----

    private float scale() {
        float w = getWidth(), h = getHeight(), dp = getResources().getDisplayMetrics().density;
        return Math.max(h / 720f, Math.min(0.38f * w / 420f, 360f * dp / 420f));
    }

    private int topInset() {
        WindowInsets in = getRootWindowInsets();
        DisplayCutout cut = in != null ? in.getDisplayCutout() : null;
        return cut != null ? cut.getSafeInsetTop() : 0;
    }

    @Override
    protected void onDraw(Canvas c) {
        long now = SystemClock.uptimeMillis();
        for (int i = slots.size() - 1; i >= 0; i--) if (now - slots.get(i).start >= life()) slots.remove(i);
        if (slots.isEmpty()) return;                                             /* idle: no more frames asked for */
        float s = scale(), y = Math.round(getHeight() * 0.035f) + topInset();
        for (Toast t : slots) {
            long el = now - t.start;
            if (el < 0) continue;
            if (!t.placed || reduced()) t.y = y; else t.y += (y - t.y) * 0.25f;   /* moves up when one above has gone */
            t.placed = true;
            y += drawCard(c, t, pose(el), s) + Math.round(10 * s);
        }
        postInvalidateOnAnimation();
    }

    private static int mul(int argb, float a) { return Math.round((argb >>> 24) * a) << 24 | (argb & 0xFFFFFF); }

    private float lineTop(Typeface f, float size, float top, float lh) {   /* CSS: the glyph box centred in the line */
        p.setTypeface(f);
        p.setTextSize(size);
        Paint.FontMetrics fm = p.getFontMetrics();
        return top + (lh - (fm.descent - fm.ascent)) / 2 - fm.ascent;
    }

    /** One card at (centred, t.y); returns its height. */
    private float drawCard(Canvas c, Toast t, float[] ps, float s) {
        float a = ps[0];
        int acc = t.gold ? GOLD : PURPLE, lang = t.lang >= 0 && t.lang <= 2 ? t.lang : 1;
        String title = "", label = "", num = "";
        String[] desc = new String[0];
        float cw, ch, isz, icx, tx = 0, content = 0;
        float lhLab = 11 * 1.4f * s, lhTit = 17 * 1.25f * s, lhDesc = 13 * 1.35f * s;
        p.setLetterSpacing(0);
        if (t.compact) {
            num = lang == 0 ? (t.n == 1 ? "+1 conquista desbloqueada" : "+" + t.n + " conquistas desbloqueadas")
                : lang == 2 ? (t.n == 1 ? "+1 logro desbloqueado" : "+" + t.n + " logros desbloqueados")
                : (t.n == 1 ? "+1 achievement unlocked" : "+" + t.n + " achievements unlocked");
            p.setTypeface(f600);
            p.setTextSize(14 * s);
            isz = 36 * s;
            cw = Math.round(14 * s + isz + 12 * s + p.measureText(num) + 14 * s);
            ch = Math.round(52 * s);
            icx = 14 * s + isz / 2;
        } else {
            isz = 64 * s;
            cw = Math.round(420 * s);
            tx = Math.round(12 * s + isz + 14 * s);
            float tw = cw - tx - Math.round(16 * s);
            label = LABEL[lang][t.gold ? 1 : 0];
            p.setTypeface(f600);
            p.setTextSize(17 * s);
            title = fit(t.title, tw, false);
            p.setTypeface(f400);
            p.setTextSize(13 * s);
            desc = wrap2(t.desc, tw);
            content = lhLab + 2 * s + lhTit + (desc.length > 0 ? 2 * s + desc.length * lhDesc : 0);
            ch = Math.round(Math.max(88 * s, 24 * s + content));
            icx = 12 * s + isz / 2;
        }
        float x = Math.round((getWidth() - cw) / 2f), y = Math.round(t.y + ps[1] * s), R = 14 * s;
        r.set(x, y, x + cw, y + ch);
        card.reset();
        card.addRoundRect(r, R, R, Path.Direction.CW);
        /* the shadow, outside the card only (CSS's box-shadow) */
        c.save();
        c.clipOutPath(card);
        shadow.setColor(mul(0xFF000000, a));
        shadow.setShadowLayer(15 * s, 0, 10 * s, mul(0x73000000, a));
        c.drawPath(card, shadow);
        c.restore();
        /* glass and edge */
        p.setStyle(Paint.Style.FILL);
        p.setColor(mul(GLASS, a));
        c.drawPath(card, p);
        float ew = Math.max(1, Math.round(s));
        p.setStyle(Paint.Style.STROKE);
        p.setStrokeWidth(ew);
        p.setColor(mul(t.gold ? GOLDEDGE : EDGE, a));
        r.inset(ew / 2, ew / 2);
        c.drawRoundRect(r, R - ew / 2, R - ew / 2, p);
        p.setStyle(Paint.Style.FILL);
        /* texts */
        if (t.compact) {
            float bl = lineTop(f600, 14 * s, y + (ch - 14 * 1.4f * s) / 2, 14 * 1.4f * s);
            p.setColor(mul(WHITE, a));
            c.drawText(num, x + 14 * s + isz + 12 * s, bl, p);
        } else {
            float top = y + (ch - content) / 2, dot = 7 * s, ly = top + lhLab / 2;
            p.setColor(mul(acc, a));
            c.drawCircle(x + tx + dot / 2, ly, dot / 2, p);
            float bl = lineTop(f600, 11 * s, top, lhLab);
            p.setLetterSpacing(0.1f);
            p.setColor(mul(WHITE, a));
            c.drawText(label, x + tx + dot + 6 * s, bl, p);
            p.setLetterSpacing(0);
            top += lhLab + 2 * s;
            c.drawText(title, x + tx, lineTop(f600, 17 * s, top, lhTit), p);
            top += lhTit;
            if (desc.length > 0) top += 2 * s;
            for (String d : desc) {
                float b = lineTop(f400, 13 * s, top, lhDesc);
                p.setColor(mul(WHITE72, a));
                c.drawText(d, x + tx, b, p);
                top += lhDesc;
            }
        }
        /* the icon, with its pop */
        float b = isz * ps[2], ix = x + icx - b / 2, iy = y + ch / 2 - b / 2, rad = (t.compact ? 8 : 10) * s * ps[2];
        r.set(ix, iy, ix + b, iy + b);
        if (t.icon != null && !t.compact) {
            BitmapShader sh = new BitmapShader(t.icon, Shader.TileMode.CLAMP, Shader.TileMode.CLAMP);
            float sc = Math.max(b / t.icon.getWidth(), b / t.icon.getHeight());
            m.setScale(sc, sc);
            m.postTranslate(ix + (b - t.icon.getWidth() * sc) / 2, iy + (b - t.icon.getHeight() * sc) / 2);
            sh.setLocalMatrix(m);
            p.setShader(sh);
            p.setFilterBitmap(true);
            p.setColor(mul(WHITE, a));
            c.drawRoundRect(r, rad, rad, p);
            p.setShader(null);
        } else {
            p.setColor(mul(ICONBG, a));
            c.drawRoundRect(r, rad, rad, p);
            float tr = (t.compact ? 18 : 30) * s * ps[2], k = tr / 24;
            c.save();
            c.translate(ix + (b - tr) / 2, iy + (b - tr) / 2);
            c.scale(k, k);
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(2);
            p.setStrokeCap(Paint.Cap.ROUND);
            p.setStrokeJoin(Paint.Join.ROUND);
            p.setColor(mul(WHITE, a));
            c.drawPath(trophy, p);
            p.setStyle(Paint.Style.FILL);
            c.restore();
        }
        /* the time bar, cut by the card's corners */
        if (ps[3] > 0) {
            c.save();
            c.clipPath(card);
            p.setColor(mul(acc, a));
            float bh = Math.max(1, Math.round(3 * s));
            c.drawRect(x, y + ch - bh, x + cw * ps[3], y + ch, p);
            c.restore();
        }
        return ch;
    }

    // ---- text fitting (ach_card.c's) ----

    /** s cut with "…" to maxw (the paint's font and size) */
    private String fit(String s, float maxw, boolean force) {
        if (s == null) s = "";
        if (!force && p.measureText(s) <= maxw) return s;
        int n = s.length();
        for (;;) {
            while (n > 0 && s.charAt(n - 1) == ' ') n--;
            String t = s.substring(0, n) + "…";
            if (n == 0 || p.measureText(t) <= maxw) return t;
            n = Character.isLowSurrogate(s.charAt(n - 1)) && n > 1 ? n - 2 : n - 1;
        }
    }

    /** at most two lines: whole words while they fit, the rest of the second cut with "…" */
    private String[] wrap2(String s, float maxw) {
        if (s == null) return new String[0];
        s = s.trim();
        if (s.isEmpty()) return new String[0];
        int cut = 0, len = s.length();
        for (int i = 0; i <= len; i++) {
            if (i < len && s.charAt(i) != ' ') continue;
            if (p.measureText(s, 0, i) > maxw) break;
            cut = i;
            if (i == len) break;
        }
        if (cut == len) return new String[] {s};
        if (cut == 0) { cut = len; while (cut > 1 && p.measureText(s, 0, cut) > maxw) cut--; }
        String rest = s.substring(cut).trim();
        String l2 = fit(rest, maxw, false);
        return l2.isEmpty() ? new String[] {s.substring(0, cut)} : new String[] {s.substring(0, cut), l2};
    }

    /** Lucide's trophy (ISC) in its 24 x 24 box: the guide's six strokes, its arcs as Path arcs. */
    private static Path trophyPath() {
        Path t = new Path();
        t.moveTo(6, 9); t.lineTo(4.5f, 9); t.arcTo(new RectF(2, 4, 7, 9), 90, 180); t.lineTo(6, 4);
        t.moveTo(18, 9); t.lineTo(19.5f, 9); t.arcTo(new RectF(17, 4, 22, 9), 90, -180); t.lineTo(18, 4);
        t.moveTo(4, 22); t.lineTo(20, 22);
        t.moveTo(10, 14.66f); t.lineTo(10, 17); t.cubicTo(10, 17.55f, 9.53f, 17.98f, 9.03f, 18.21f);
        t.cubicTo(7.85f, 18.75f, 7, 20.24f, 7, 22);
        t.moveTo(14, 14.66f); t.lineTo(14, 17); t.cubicTo(14, 17.55f, 14.47f, 17.98f, 14.97f, 18.21f);
        t.cubicTo(16.15f, 18.75f, 17, 20.24f, 17, 22);
        t.moveTo(18, 2); t.lineTo(6, 2); t.lineTo(6, 9); t.arcTo(new RectF(6, 3, 18, 15), 180, -180); t.lineTo(18, 2);
        t.close();
        return t;
    }
}
