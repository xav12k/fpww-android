package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.util.SparseArray;
import android.view.HapticFeedbackConstants;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;

import org.libsdl.app.SDLActivity;

/**
 * Touch controls over the game as an arcade stick (docs/mockups/touchpad.html): a bat-top lever on a round gate on
 * the left (8 directions, snapped like a real stick: the angles special moves need), eight red buttons in the Vewlix
 * layout on the right (LP MP HP 3P over LK MK HK 3K; 3P / 3K press the three punches / kicks), FOCUS (MP + MK, the
 * Focus Attack: dash cancels) and THROW (LP + LK) over them (Controls, "extras"), START and BACK keys and MENU (the
 * app's pause menu). Each button is a key the runtime maps for player 1 (arrows, U I O / J K L,
 * Enter, Escape), sent through SDL. Where each control sits, its size, opacity, the vibration and the Xbox letters
 * come from TouchLayout (preferences "controls", written by the Options and the Button positions editor).
 */
final class TouchPad extends View {
    /* the same keys as TouchLayout (kept here for the callers that name them through TouchPad) */
    static final String PREFS = TouchLayout.PREFS;
    static final String KEY_VISIBLE = TouchLayout.KEY_VISIBLE, KEY_OPACITY = TouchLayout.KEY_OPACITY,
            KEY_SCALE = TouchLayout.KEY_SCALE, KEY_AUTOHIDE = TouchLayout.KEY_AUTOHIDE;

    interface SettingsListener { void onOpenSettings(); }

    /* 0-7 the attacks (TouchLayout.NAMES[1..8]), 8 START, 9 BACK, 10 MENU, 11 FOCUS, 12 THROW (round, as attacks) */
    private static final String[] NAMES = {"LP", "MP", "HP", "3P", "LK", "MK", "HK", "3K", "START", "BACK", "MENU", "FOCUS", "THROW"};
    private static final String[] XBOX = {"X", "Y", "RB", "LB", "A", "B", "RT", "LT", "", "", "", "Y+B", "X+A"};
    private static final int N = NAMES.length;
    private static final int[][] KEYS = {
        {KeyEvent.KEYCODE_U}, {KeyEvent.KEYCODE_I}, {KeyEvent.KEYCODE_O}, {KeyEvent.KEYCODE_U, KeyEvent.KEYCODE_I, KeyEvent.KEYCODE_O},
        {KeyEvent.KEYCODE_J}, {KeyEvent.KEYCODE_K}, {KeyEvent.KEYCODE_L}, {KeyEvent.KEYCODE_J, KeyEvent.KEYCODE_K, KeyEvent.KEYCODE_L},
        {KeyEvent.KEYCODE_ENTER}, {KeyEvent.KEYCODE_ESCAPE}, {},
        {KeyEvent.KEYCODE_I, KeyEvent.KEYCODE_K}, {KeyEvent.KEYCODE_U, KeyEvent.KEYCODE_J}};
    private static final int[] DIR_KEYS = {KeyEvent.KEYCODE_DPAD_UP, KeyEvent.KEYCODE_DPAD_DOWN,
                                            KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.KEYCODE_DPAD_RIGHT};
    private static final int STICK = -1, NOTHING = -2, MENU = 10;

    private SettingsListener settings;
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final RectF rect = new RectF();
    private final float[] bx = new float[N], by = new float[N];
    private float u, gx, gy, gateR, ballR, bezelR, capR, keyH;
    private int dirX, dirY;                                         /* the lever: -1 / 0 / 1 each */
    private final SparseArray<Integer> owner = new SparseArray<>(); /* pointer -> button, STICK or NOTHING */
    private final boolean[] down = new boolean[N], dir = new boolean[4];
    private final int[] keyCount = new int[512];                    /* a key held by LP and 3P at once goes up once */
    private boolean haptics = true, letters = true, extras = true;

    TouchPad(Context ctx) {
        super(ctx);
        text.setTextAlign(Paint.Align.CENTER);
        text.setColor(Color.WHITE);
        Typeface face = null;
        for (String n : new String[] {"montserrat_extrabold", "montserrat_800", "montserrat"}) {
            int id = ctx.getResources().getIdentifier(n, "font", ctx.getPackageName());
            if (id != 0) { face = ctx.getResources().getFont(id); break; }
        }
        /* Montserrat is a variable font: weight 800, upright, as the mockup's labels */
        text.setTypeface(face != null ? face : Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD));
        text.setFontVariationSettings("'wght' 800");
        text.setShadowLayer(3, 0, 1, Color.argb(180, 0, 0, 0));
    }

    void setSettingsListener(SettingsListener l) { settings = l; }

    /** After the Options or the editor changed something: opacity, size, positions, vibration, letters; nothing left pressed. */
    void applyPreferences() {
        Context c = getContext();
        setAlpha(TouchLayout.opacity(c) / 100f);
        haptics = TouchLayout.haptics(c);
        letters = TouchLayout.letters(c);
        extras = TouchLayout.extras(c);
        releaseAll();
        if (getWidth() > 0) layout(getWidth(), getHeight());
        invalidate();
    }

    /** "Hide while a controller is connected". */
    boolean autoHide() { return TouchLayout.autoHide(getContext()); }

    /** Lets go of everything: on pause, focus loss and when the menu opens. */
    void releaseAll() {
        for (int i = 0; i < down.length; i++) press(i, false);
        owner.clear();
        setDir(0, 0);
        invalidate();
    }

    @Override
    protected void onSizeChanged(int w, int h, int ow, int oh) { layout(w, h); }

    private void layout(int w, int h) {
        Context c = getContext();
        float s = TouchLayout.scale(c) / 100f;
        u = h / 540f;                                               /* one unit of the mockup's 1170 x 540 stage */
        gateR = 94 * u * s; ballR = 38 * u * s; bezelR = 38 * u * s; capR = 31 * u * s; keyH = 28 * u;
        float[] p = TouchLayout.px(c, "stick", w, h);
        gx = p[0]; gy = p[1];
        for (int i = 0; i < N; i++) { p = TouchLayout.px(c, NAMES[i], w, h); bx[i] = p[0]; by[i] = p[1]; }
    }

    @Override
    protected void onDraw(Canvas c) {
        drawLever(c);
        for (int i = 0; i < N; i++) if (round(i)) drawButton(c, i);
        for (int i = 8; i <= MENU; i++) drawKey(c, i);
    }

    private void drawLever(Canvas c) {
        fill.setShader(null);
        fill.setColor(Color.argb(107, 28, 26, 30));                 /* the base under the gate */
        c.drawCircle(gx, gy, gateR * 1.26f, fill);
        fill.setShader(new RadialGradient(gx, gy, gateR, new int[] {Color.argb(107, 235, 235, 230), Color.argb(107, 235, 235, 230),
                Color.argb(82, 200, 200, 196), Color.argb(56, 150, 150, 150)}, new float[] {0, .46f, .62f, 1}, Shader.TileMode.CLAMP));
        c.drawCircle(gx, gy, gateR, fill);
        fill.setShader(null);
        fill.setColor(Color.rgb(0xBF, 0xC3, 0xC8));                 /* the shaft */
        c.drawCircle(gx, gy, 7 * u, fill);
        float len = (float) Math.hypot(dirX, dirY), off = 34 * u * gateR / (94 * u);
        float kx = gx + (len > 0 ? dirX / len * off : 0), ky = gy + (len > 0 ? dirY / len * off : 0);
        fill.setColor(Color.argb(140, 0, 0, 0));                    /* the ball's shadow, then the ball */
        c.drawCircle(kx, ky + 8 * u, ballR, fill);
        fill.setShader(new RadialGradient(kx - ballR * .28f, ky - ballR * .4f, ballR * 1.4f,
                new int[] {Color.rgb(0x8A, 0x8D, 0x93), Color.rgb(0x2A, 0x2B, 0x2F), Color.rgb(0x0B, 0x0B, 0x0D), Color.BLACK},
                new float[] {0, .28f, .62f, 1}, Shader.TileMode.CLAMP));
        c.drawCircle(kx, ky, ballR, fill);
        fill.setShader(null);
    }

    private void drawButton(Canvas c, int i) {
        float x = bx[i], y = by[i];
        fill.setShader(null);
        fill.setColor(Color.argb(128, 0, 0, 0));
        c.drawCircle(x, y + 6 * u, bezelR, fill);                  /* shadow */
        fill.setColor(Color.rgb(0x5A, 0x05, 0x08));
        c.drawCircle(x, y, bezelR, fill);                          /* the bezel */
        float r = capR * (down[i] ? .9f : 1f);
        int[] cap = down[i]
                ? new int[] {Color.rgb(0xFF, 0xB0, 0xA8), Color.rgb(0xFF, 0x4A, 0x46), Color.rgb(0xE4, 0x22, 0x28), Color.rgb(0xAA, 0x12, 0x16)}
                : new int[] {Color.rgb(0xFF, 0x8A, 0x84), Color.rgb(0xEE, 0x2A, 0x2E), Color.rgb(0xC4, 0x12, 0x1A), Color.rgb(0x8E, 0x0A, 0x10)};
        fill.setShader(new RadialGradient(x - r * .2f, y - r * .4f, r * 1.3f, cap, new float[] {0, .26f, .6f, 1}, Shader.TileMode.CLAMP));
        c.drawCircle(x, y, r, fill);
        fill.setShader(null);
        float k = r / (31 * u);                                    /* the labels follow the button's size */
        text.setTextSize((i > MENU ? 11 : 15) * u * k);            /* FOCUS / THROW: five letters */
        c.drawText(NAMES[i], x, y + (letters ? -1 : 5) * u * k, text);
        if (letters) {
            text.setTextSize(10 * u * k);
            c.drawText(XBOX[i], x, y + 12 * u * k, text);
        }
    }

    private void drawKey(Canvas c, int i) {
        text.setTextSize(11 * u);
        float w = text.measureText(NAMES[i]) + 32 * u, x = bx[i], y = by[i];
        rect.set(x - w / 2, y - keyH / 2, x + w / 2, y + keyH / 2);
        fill.setColor(Color.argb(115, 0, 0, 0));
        c.drawRoundRect(rect.left, rect.top + 3 * u, rect.right, rect.bottom + 3 * u, keyH / 2, keyH / 2, fill);
        int top = i == MENU ? Color.rgb(0xE0, 0x26, 0x2A) : Color.rgb(0xF2, 0xF2, 0xEE);
        int bot = i == MENU ? Color.rgb(0x8A, 0x0B, 0x0E) : Color.rgb(0xC9, 0xCA, 0xC6);
        if (down[i]) { top = darker(top); bot = darker(bot); }
        fill.setShader(new LinearGradient(0, rect.top, 0, rect.bottom, top, bot, Shader.TileMode.CLAMP));
        c.drawRoundRect(rect, keyH / 2, keyH / 2, fill);
        fill.setShader(null);
        text.setColor(i == MENU ? Color.WHITE : Color.rgb(0x22, 0x22, 0x22));
        text.setShadowLayer(i == MENU ? 3 : 0, 0, 1, Color.argb(180, 0, 0, 0));
        c.drawText(NAMES[i], x, y + 4 * u, text);
        text.setColor(Color.WHITE);
        text.setShadowLayer(3, 0, 1, Color.argb(180, 0, 0, 0));
    }

    private static int darker(int c) {
        return Color.rgb(Color.red(c) * 4 / 5, Color.green(c) * 4 / 5, Color.blue(c) * 4 / 5);
    }

    /** What is under (x, y): STICK on the gate, the closest attack within 1.15x its radius, a key on its pill, or NOTHING. */
    private int hit(float x, float y) {
        if (Math.hypot(x - gx, y - gy) < gateR * 1.3f) return STICK;
        int best = NOTHING;
        float bestD = Float.MAX_VALUE;
        for (int i = 0; i < N; i++) {
            if (!round(i)) continue;
            float d = (float) Math.hypot(x - bx[i], y - by[i]);
            if (d < bezelR * 1.15f && d < bestD) { bestD = d; best = i; }
        }
        if (best != NOTHING) return best;
        for (int i = 8; i <= MENU; i++) if (Math.abs(x - bx[i]) < 60 * u && Math.abs(y - by[i]) < keyH) return i;
        return NOTHING;
    }

    /** A round button: the 8 attacks, and FOCUS / THROW when shown. */
    private boolean round(int i) { return i < 8 || (i > MENU && extras); }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        int act = e.getActionMasked(), idx = e.getActionIndex();
        if (act == MotionEvent.ACTION_DOWN || act == MotionEvent.ACTION_POINTER_DOWN) {
            int b = hit(e.getX(idx), e.getY(idx));
            if (b == MENU) {                                       /* the pause menu takes the input from here */
                releaseAll();
                if (settings != null) settings.onOpenSettings();
                return true;
            }
            owner.put(e.getPointerId(idx), b);
            if (b == STICK) lever(e.getX(idx), e.getY(idx));
            else if (b >= 0) press(b, true);
        } else if (act == MotionEvent.ACTION_MOVE) {
            for (int p = 0; p < e.getPointerCount(); p++) {
                Integer b = owner.get(e.getPointerId(p));
                if (b == null || b == NOTHING) continue;
                if (b == STICK) { lever(e.getX(p), e.getY(p)); continue; }
                if (!round(b)) continue;
                int now = hit(e.getX(p), e.getY(p));               /* a finger slides from one attack onto the next */
                if (now >= 0 && round(now) && now != b) {
                    press(b, false);
                    press(now, true);
                    owner.put(e.getPointerId(p), now);
                }
            }
        } else if (act == MotionEvent.ACTION_UP || act == MotionEvent.ACTION_POINTER_UP) {
            Integer b = owner.get(e.getPointerId(idx));
            owner.remove(e.getPointerId(idx));
            if (b != null && b == STICK) setDir(0, 0);
            else if (b != null && b >= 0) press(b, false);
        } else if (act == MotionEvent.ACTION_CANCEL) {
            releaseAll();
        }
        invalidate();
        return true;
    }

    private void press(int b, boolean on) {
        if (down[b] == on) return;
        down[b] = on;
        for (int k : KEYS[b]) {
            if (on && keyCount[k]++ == 0) SDLActivity.onNativeKeyDown(k);
            else if (!on && keyCount[k] > 0 && --keyCount[k] == 0) SDLActivity.onNativeKeyUp(k);
        }
        if (on && haptics) performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
    }

    /** The lever: the angle from the centre in eight 45-degree sectors; the middle is neutral. */
    private void lever(float x, float y) {
        float dx = x - gx, dy = y - gy;
        if (Math.hypot(dx, dy) < 22 * u) { setDir(0, 0); return; }
        int sector = (int) Math.floor((Math.toDegrees(Math.atan2(dy, dx)) + 360 + 22.5) / 45) % 8;
        final int[] sx = {1, 1, 0, -1, -1, -1, 0, 1}, sy = {0, 1, 1, 1, 0, -1, -1, -1};
        setDir(sx[sector], sy[sector]);
    }

    private void setDir(int x, int y) {
        boolean[] want = {y < 0, y > 0, x < 0, x > 0};
        boolean changed = x != dirX || y != dirY;
        dirX = x; dirY = y;
        for (int i = 0; i < 4; i++)
            if (want[i] != dir[i]) {
                dir[i] = want[i];
                if (want[i]) SDLActivity.onNativeKeyDown(DIR_KEYS[i]); else SDLActivity.onNativeKeyUp(DIR_KEYS[i]);
            }
        if (changed) invalidate();
    }
}
