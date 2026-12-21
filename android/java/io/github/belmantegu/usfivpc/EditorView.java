package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.DashPathEffect;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;

import java.util.ArrayList;
import java.util.List;

/**
 * The touch layout editor (Options, Controls, Button positions; the pause's POSIÇÃO DOS BOTÕES), as
 * docs/mockups/pause-game.html's: the arcade stick's controls (docs/mockups/touchpad.html: the lever on its gate, the
 * eight red buttons, START / BACK / MENU), each with a dashed ring (the picked one solid gold), dragged with a finger
 * or moved with a pad: LB / RB pick, the d-pad moves (12 px of the 1080p stage a step), X puts them all back, A or
 * Start saves (TouchLayout: fractions of the screen), B cancels. Over it, the banner ARRASTE A ALAVANCA E OS BOTÕES
 * and the hint capsule (SALVAR, CANCELAR, RESTAURAR, ESCOLHER, MOVER: tappable) in the launcher's look (MenuParts)
 * once look() gave it the game's art; before that, plain words on dark plates.
 * What it does not do: dim what is under it in the game (the pause draws the softly blurred fight there).
 */
final class EditorView extends View implements MenuParts.Owner {
    interface Host { void onEditorClosed(boolean saved); }

    private static final String[] X = {"", "X", "Y", "RB", "LB", "A", "B", "RT", "LT", "", "", "", "Y+B", "X+A"};

    private final Look k;
    private final Host host;
    private final float[][] pos = new float[TouchLayout.NAMES.length][];
    private int dragging = -1, pick;
    private float grabX, grabY, scale = 1, ox, oy;
    private MenuStyle st;
    private MenuParts parts;
    private boolean dim = true;
    private final List<RectF> hitBox = new ArrayList<>();
    private final List<Runnable> hitDo = new ArrayList<>();
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), ring = new Paint(Paint.ANTI_ALIAS_FLAG);

    EditorView(Context c, Host host) {
        super(c);
        k = Look.of(c);
        this.host = host;
        setVisibility(GONE);
        setClickable(true);
        ring.setStyle(Paint.Style.STROKE);
    }

    /** The launcher's look for the banner and the hints (the game's fonts and buttons); dim: darken what is under it. */
    void look(MenuArt art, boolean dim) {
        st = new MenuStyle(art);
        parts = new MenuParts(this, getContext(), st);
        this.dim = dim;
    }

    boolean isOpen() { return getVisibility() == VISIBLE; }

    void open() {
        setVisibility(VISIBLE);
        bringToFront();
        pick = 0;
        post(() -> { load(false); invalidate(); });
    }

    private void load(boolean defaults) {
        int w = getWidth(), h = getHeight();
        for (int i = 0; i < pos.length; i++)
            pos[i] = defaults ? TouchLayout.defaultPx(TouchLayout.NAMES[i], w, h) : TouchLayout.px(getContext(), TouchLayout.NAMES[i], w, h);
    }

    /** Gate 94 units, buttons 38 (the bezel), START / BACK / MENU about 30; the lever and buttons follow Controls size. */
    private float radius(int i) {
        float s = TouchLayout.scale(getContext()) / 100f;
        if (i == 0) return k.px(94) * s;
        if (i <= 8 || i >= 12) return k.px(38) * s;              /* the attacks, FOCUS, THROW */
        return k.px(30);
    }

    /** FOCUS and THROW (12, 13) only when Controls shows them. */
    private boolean shown(int i) { return i < 12 || TouchLayout.extras(getContext()); }

    private void close(boolean save) {
        if (save) TouchLayout.save(getContext(), pos, getWidth(), getHeight());
        setVisibility(GONE);
        host.onEditorClosed(save);
    }

    // ---- drawing ----

    @Override public void hit(float x0, float y0, float x1, float y1, Runnable r) { hitBox.add(new RectF(x0, y0, x1, y1)); hitDo.add(r); }

    @Override
    protected void onDraw(Canvas c) {
        if (pos[0] == null) return;
        if (dim) c.drawColor(0x73000000);
        boolean letters = TouchLayout.letters(getContext());
        for (int i = 0; i < pos.length; i++) if (shown(i)) control(c, i, letters);
        hitBox.clear(); hitDo.clear();
        if (parts != null) chrome(c); else plainChrome(c);
    }

    /** one control as the pad draws it, and its ring: dashed white (rgba 255,255,255,.55), the picked one solid gold */
    private void control(Canvas c, int i, boolean letters) {
        float x = pos[i][0], y = pos[i][1], r = radius(i), sc = r / k.px(i == 0 ? 94 : 38);
        fill.setShader(null);
        fill.setColor(0xFFFFFFFF);
        RectF keyBox = null;
        if (i == 0) {                                             /* the gate, the shaft, the bat top */
            fill.setShader(new RadialGradient(x, y, r, new int[] {0x6BEBEBE6, 0x6BEBEBE6, 0x52C8C8C4, 0x52C8C8C4, 0x38969696, 0x38969696},
                    new float[] {0, .46f, .47f, .62f, .63f, 1}, Shader.TileMode.CLAMP));
            c.drawCircle(x, y, r, fill);
            fill.setShader(null);
            fill.setColor(0xFFBFC3C8);
            c.drawCircle(x, y, k.px(7) * sc, fill);
            float br = k.px(38) * sc;
            fill.setShader(new RadialGradient(x - br * .28f, y - br * .4f, br * 1.4f, new int[] {0xFF8A8D93, 0xFF2A2B2F, 0xFF0B0B0D, 0xFF000000},
                    new float[] {0, .28f, .62f, 1}, Shader.TileMode.CLAMP));
            c.drawCircle(x, y, br, fill);
        } else if (i <= 8 || i >= 12) {                           /* the bezel and the red cap */
            fill.setShader(new RadialGradient(x, y, r, new int[] {0xFF5A0508, 0xFF5A0508, 0xFF3A0305, 0xFF3A0305},
                    new float[] {0, .64f, .65f, 1}, Shader.TileMode.CLAMP));
            c.drawCircle(x, y, r, fill);
            float cr = k.px(31) * sc;
            fill.setShader(new RadialGradient(x - cr * .2f, y - cr * .4f, cr * 1.3f, new int[] {0xFFFF8A84, 0xFFEE2A2E, 0xFFC4121A, 0xFF8E0A10},
                    new float[] {0, .26f, .6f, 1}, Shader.TileMode.CLAMP));
            c.drawCircle(x, y, cr, fill);
            Paint label = k.text(k.m800, 15, 0xFFFFFFFF, true);
            label.setTextSize(k.px(i >= 12 ? 11 : 15) * sc);
            Look.centred(c, TouchLayout.NAMES[i], x - label.measureText(TouchLayout.NAMES[i]) / 2, y - (letters ? k.px(5) * sc : 0), label);
            if (letters) {
                Paint small = k.text(k.m800, 10, 0xD9FFFFFF, true);
                small.setTextSize(k.px(10) * sc);
                Look.centred(c, X[i], x - small.measureText(X[i]) / 2, y + k.px(9) * sc, small);
            }
        } else {                                                  /* the keys: grey START / BACK, red MENU */
            Paint kp = k.text(k.m800, 11, i == 11 ? 0xFFFFFFFF : 0xFF222222, false);
            kp.setLetterSpacing(0.06f);
            String n = TouchLayout.NAMES[i];
            float w = kp.measureText(n) + k.px(32);
            keyBox = new RectF(x - w / 2, y - k.px(14), x + w / 2, y + k.px(14));
            fill.setShader(new LinearGradient(0, keyBox.top, 0, keyBox.bottom, i == 11 ? 0xFFE0262A : 0xFFF2F2EE, i == 11 ? 0xFF8A0B0E : 0xFFC9CAC6, Shader.TileMode.CLAMP));
            c.drawRoundRect(keyBox, k.px(14), k.px(14), fill);
            Look.centred(c, n, keyBox.left + k.px(16), y, kp);
        }
        fill.setShader(null);
        boolean picked = i == pick;
        ring.setStrokeWidth(k.px(picked ? 2.5f : 2f));
        ring.setColor(picked ? 0xFFFFCF6A : 0x8CFFFFFF);
        ring.setPathEffect(picked ? null : new DashPathEffect(new float[] {k.px(5), k.px(4)}, 0));
        if (keyBox != null) {
            float g = k.px(5);
            c.drawRoundRect(new RectF(keyBox.left - g, keyBox.top - g, keyBox.right + g, keyBox.bottom + g), k.px(19), k.px(19), ring);
        } else c.drawCircle(x, y, r + k.px(i == 0 ? 6 : 5), ring);
    }

    /** #e-banner (RodinB 40 at the top centre) and the hint capsule under it (top 140), on the 1080-high stage */
    private void chrome(Canvas c) {
        float vw = getWidth(), vh = getHeight(), s = vh / 1080, W = vw / s;
        if (W < 1920) { s = vw / 1920; W = 1920; }
        scale = s; ox = (vw - W * s) / 2; oy = (vh - 1080 * s) / 2;
        c.save();
        c.translate(ox, oy);
        c.scale(s, s);
        st.font(st.art.rodin, 40, MenuStyle.WHITE, 1, Paint.Align.CENTER);
        st.text(c, MenuText.get(getContext(), "drag"), W / 2, st.base(40, 0), 1, MenuStyle.GAME);
        Context x = getContext();
        parts.hints(c, W, 140, new String[][] {{"ok", MenuText.get(x, "h_save")}, {"back", MenuText.get(x, "h_cancel")},
                {"def", MenuText.get(x, "h_reset")}, {"page", MenuText.get(x, "h_pick")}, {"change", MenuText.get(x, "h_move")}}, 1);
        c.restore();
    }

    /** before the game's art: the banner on a plate, RESTAURAR / CANCELAR / SALVAR at the bottom */
    private void plainChrome(Canvas c) {
        Context ctx = getContext();
        float W = getWidth(), H = getHeight();
        scale = 1; ox = oy = 0;
        Paint bp = k.text(k.m800, 18, 0xFFFFFFFF, false);
        bp.setLetterSpacing(0.04f);
        String banner = MenuText.get(ctx, "drag");
        float bw = bp.measureText(banner) + k.px(44);
        RectF br = new RectF(W / 2 - bw / 2, k.px(120), W / 2 + bw / 2, k.px(120 + 38));
        k.plate(c, br, Look.PLATE);
        Look.centred(c, banner, br.left + k.px(22), br.centerY(), bp);
        Paint btn = k.text(k.m800, 16, 0xFFFFFFFF, false);
        String[] names = {MenuText.get(ctx, "h_reset"), MenuText.get(ctx, "h_cancel"), MenuText.get(ctx, "h_save")};
        String[] keys = {"def", "back", "ok"};
        float total = k.px(24);
        for (String n : names) total += btn.measureText(n) + k.px(44);
        float x = W / 2 - total / 2, top = H - k.px(22) - k.px(38);
        for (int i = 0; i < 3; i++) {
            float w = btn.measureText(names[i]) + k.px(44);
            RectF r = new RectF(x, top, x + w, top + k.px(38));
            k.plate(c, r, i == 2 ? 0xFFC8141A : Look.PLATE);
            Look.centred(c, names[i], x + k.px(22), r.centerY(), btn);
            final String key = keys[i];
            hit(r.left, r.top, r.right, r.bottom, () -> input(key));
            x += w + k.px(12);
        }
    }

    // ---- input ----

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        float x = e.getX(), y = e.getY();
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN: {
                dragging = -1;
                float best = Float.MAX_VALUE;
                for (int i = 0; i < pos.length; i++) {
                    if (!shown(i)) continue;
                    float d = (float) Math.hypot(x - pos[i][0], y - pos[i][1]);
                    if (d < radius(i) * 1.3f && d < best) { best = d; dragging = i; }
                }
                if (dragging >= 0) { pick = dragging; grabX = x - pos[dragging][0]; grabY = y - pos[dragging][1]; invalidate(); }
                return true;
            }
            case MotionEvent.ACTION_MOVE:
                if (dragging >= 0) {
                    float r = radius(dragging);
                    pos[dragging][0] = Math.max(r, Math.min(getWidth() - r, x - grabX));
                    pos[dragging][1] = Math.max(r, Math.min(getHeight() - r, y - grabY));
                    invalidate();
                }
                return true;
            case MotionEvent.ACTION_UP:
                if (dragging < 0) {
                    float sx = (x - ox) / scale, sy = (y - oy) / scale;
                    for (int i = hitBox.size() - 1; i >= 0; i--) if (hitBox.get(i).contains(sx, sy)) { hitDo.get(i).run(); break; }
                }
                dragging = -1;
                return true;
            default: return true;
        }
    }

    /** ok save, back cancel, def reset, prev / next / page pick, up down left right move (a pad, a key, a hint) */
    @Override
    public void input(String key) {
        if (pos[0] == null) return;
        switch (key) {
            case "ok": case "start": close(true); return;
            case "back": close(false); return;
            case "def": load(true); break;
            case "prev": do pick = (pick - 1 + pos.length) % pos.length; while (!shown(pick)); break;
            case "next": case "page": do pick = (pick + 1) % pos.length; while (!shown(pick)); break;
            case "up": move(0, -1); break;
            case "down": move(0, 1); break;
            case "left": move(-1, 0); break;
            case "right": move(1, 0); break;
            default: return;
        }
        invalidate();
    }

    /** the picked control by 12 px of the 1080p stage, kept on the screen */
    private void move(int dx, int dy) {
        float step = 12 * getHeight() / 1080f, r = radius(pick);
        pos[pick][0] = Math.max(r, Math.min(getWidth() - r, pos[pick][0] + dx * step));
        pos[pick][1] = Math.max(r, Math.min(getHeight() - r, pos[pick][1] + dy * step));
    }

    boolean onKey(int code) {
        switch (code) {
            case KeyEvent.KEYCODE_BUTTON_B: case KeyEvent.KEYCODE_ESCAPE: case KeyEvent.KEYCODE_BACK: input("back"); return true;
            case KeyEvent.KEYCODE_BUTTON_A: case KeyEvent.KEYCODE_ENTER: case KeyEvent.KEYCODE_BUTTON_START: input("ok"); return true;
            case KeyEvent.KEYCODE_BUTTON_X: case KeyEvent.KEYCODE_X: input("def"); return true;
            case KeyEvent.KEYCODE_BUTTON_L1: case KeyEvent.KEYCODE_Q: input("prev"); return true;
            case KeyEvent.KEYCODE_BUTTON_R1: case KeyEvent.KEYCODE_E: input("next"); return true;
            case KeyEvent.KEYCODE_DPAD_UP: case KeyEvent.KEYCODE_W: input("up"); return true;
            case KeyEvent.KEYCODE_DPAD_DOWN: case KeyEvent.KEYCODE_S: input("down"); return true;
            case KeyEvent.KEYCODE_DPAD_LEFT: case KeyEvent.KEYCODE_A: input("left"); return true;
            case KeyEvent.KEYCODE_DPAD_RIGHT: case KeyEvent.KEYCODE_D: input("right"); return true;
            default: return true;
        }
    }
}
