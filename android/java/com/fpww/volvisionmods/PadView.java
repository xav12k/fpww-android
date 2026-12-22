package com.fpww.volvisionmods;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.ColorMatrix;
import android.graphics.ColorMatrixColorFilter;
import android.graphics.Paint;
import android.graphics.RectF;
import android.util.SparseArray;
import android.view.HapticFeedbackConstants;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;

/**
 * The touch controls: an Xbox pad drawn over the game (sticks, d-pad, A B X Y, bumpers, triggers, L3, R3, Start, Back). Its
 * state goes to the runtime as player 1's controller (GameActivity.nativeSetPad). The home button hides
 * and shows it; with a real controller connected it starts hidden ("auto").
 */
final class PadView extends View {
    static final int UP = 0x1, DOWN = 0x2, LEFT = 0x4, RIGHT = 0x8, START = 0x10, BACK = 0x20, LB = 0x100, RB = 0x200,
            L3 = 0x40, R3 = 0x80, A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000, LT = 1 << 16, RT = 1 << 17;
    private static final int STICK = -1, NONE = -2, DPAD = -3, STICK2 = -4;

    private static final class Btn {
        final int bits;
        final Bitmap pic;
        final RectF r = new RectF();
        Btn(int bits, Bitmap pic) { this.bits = bits; this.pic = pic; }
    }

    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG), light = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final ColorMatrixColorFilter lit = new ColorMatrixColorFilter(new ColorMatrix(new float[] {
            1.25f, 0, 0, 0, 25, 0, 1.25f, 0, 0, 25, 0, 0, 1.25f, 0, 25, 0, 0, 0, 1, 0}));
    private final Btn[] btns;
    private final Bitmap base, knob, base2, knob2, dpadPic, home;
    private final RectF dpad = new RectF(), toggle = new RectF(), tmp = new RectF();
    private final SparseArray<Integer> owner = new SparseArray<>();       /* finger -> button index, STICK, DPAD or NONE */
    private final int alpha;
    private final float size;
    private final String layout;                                       /* the launcher's editor: [{id, x, y (0..1), w, h (of 1088 x 540)}] */
    private final boolean buzz;
    private float cx, cy, radius, lx, ly, cx2, cy2, radius2, rx, ry;
    private int held, dirs;
    private boolean shown;

    PadView(Context c, String mode, int opacity, float size, String layout, boolean buzz) {
        super(c);
        this.layout = layout;
        this.buzz = buzz;
        this.alpha = opacity * 255 / 100;
        this.size = size;
        btns = new Btn[] {
            new Btn(A, pic(R.drawable.pad_a)), new Btn(B, pic(R.drawable.pad_b)), new Btn(X, pic(R.drawable.pad_x)), new Btn(Y, pic(R.drawable.pad_y)),
            new Btn(LB, pic(R.drawable.pad_lb)), new Btn(RB, pic(R.drawable.pad_rb)), new Btn(LT, pic(R.drawable.pad_lt)), new Btn(RT, pic(R.drawable.pad_rt)),
            new Btn(BACK, pic(R.drawable.pad_back)), new Btn(START, pic(R.drawable.pad_start)),
            new Btn(L3, pic(R.drawable.pad_l3)), new Btn(R3, pic(R.drawable.pad_r3))};
        base2 = pic(R.drawable.pad_stick_base_r);
        knob2 = pic(R.drawable.pad_knob_r);
        base = pic(R.drawable.pad_stick_base_l);
        knob = pic(R.drawable.pad_knob_l);
        dpadPic = pic(R.drawable.pad_dpad);
        home = pic(R.drawable.pad_home);
        shown = "on".equals(mode) || !"off".equals(mode) && !controllerConnected();
        light.setColor(Color.argb(110, 255, 255, 255));
    }

    private Bitmap pic(int id) {
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inScaled = false;
        return BitmapFactory.decodeResource(getResources(), id, o);
    }

    static boolean controllerConnected() {
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice d = InputDevice.getDevice(id);
            if (d == null || d.isVirtual()) continue;
            String n = d.getName() == null ? "" : d.getName().toLowerCase(java.util.Locale.ROOT);
            if (n.contains("fpc") || n.contains("fingerprint") || n.contains("uinput") || n.contains("gpio")) continue;
            int s = d.getSources();
            if ((s & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD || (s & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) return true;
        }
        return false;
    }

    void hide() {
        if (!shown) return;
        shown = false;
        release();
    }

    @Override protected void onSizeChanged(int w, int h, int ow, int oh) {
        float u = Math.min(w, h) / 12f;
        toggle.set(w - u * 1.5f, u * 0.4f, w - u * 0.5f, u * 1.4f);
        placed(w, h);
    }

    /** where the launcher's editor starts from (index.html: DEF_LAYOUT) */
    private static final String DEFAULT = "[{id:'LT',x:.0873,y:.1889,w:122,h:74},{id:'LB',x:.0873,y:.3537,w:122,h:46},{id:'RB',x:.9127,y:.3537,w:122,h:46},{id:'RT',x:.9127,y:.1889,w:122,h:74},"
            + "{id:'LS',x:.2665,y:.7778,w:116,h:116},{id:'DPAD',x:.1149,y:.7500,w:164,h:164},{id:'RS',x:.7353,y:.7778,w:116,h:116},{id:'Y',x:.8640,y:.5370,w:76,h:76},"
            + "{id:'X',x:.8042,y:.6481,w:76,h:76},{id:'B',x:.9237,y:.6481,w:76,h:76},{id:'A',x:.8640,y:.7593,w:76,h:76},{id:'L3',x:.4614,y:.9111,w:58,h:58},"
            + "{id:'R3',x:.5441,y:.9111,w:58,h:58},{id:'BACK',x:.4338,y:.0963,w:58,h:58},{id:'GUIDE',x:.5000,y:.0963,w:58,h:58},{id:'START',x:.5662,y:.0963,w:58,h:58}]";
    /** the buttons' places: the player's own when the launcher's editor saved some */
    private void placed(int w, int h) {
        String[] ids = {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "BACK", "START", "L3", "R3"};
        try {
            org.json.JSONArray a = new org.json.JSONArray(layout.isEmpty() ? DEFAULT : layout);
            float k = Math.min(w / 1088f, h / 540f) * size;
            for (int i = 0; i < a.length(); i++) {
                org.json.JSONObject o = a.getJSONObject(i);
                float x = (float) o.getDouble("x") * w, y = (float) o.getDouble("y") * h;
                float bw = (float) o.getDouble("w") * k / 2, bh = (float) o.getDouble("h") * k / 2;
                String id = o.getString("id");
                if (id.equals("LS")) { cx = x; cy = y; radius = bw; }
                else if (id.equals("GUIDE")) toggle.set(x - bw, y - bw, x + bw, y + bw);
                else if (id.equals("RS")) { cx2 = x; cy2 = y; radius2 = bw; }
                else if (id.equals("DPAD")) dpad.set(x - bw, y - bw, x + bw, y + bw);
                else for (int n = 0; n < ids.length; n++) if (ids[n].equals(id)) btns[n].r.set(x - bw, y - bh, x + bw, y + bh);
            }
        } catch (org.json.JSONException ignored) { }
    }

    private void draw(Canvas cv, Bitmap b, RectF r, boolean down, int a) {
        if (b == null) return;
        tmp.set(r);
        if (down) tmp.inset(r.width() * 0.04f, r.height() * 0.04f);
        paint.setAlpha(a);
        paint.setColorFilter(down ? lit : null);
        cv.drawBitmap(b, null, tmp, paint);
    }

    @Override protected void onDraw(Canvas cv) {
        draw(cv, home, toggle, false, shown ? alpha : 90);
        if (!shown) return;
        stick(cv, base, knob, cx, cy, radius, lx, ly);
        stick(cv, base2, knob2, cx2, cy2, radius2, rx, ry);
        draw(cv, dpadPic, dpad, false, alpha);
        float t = dpad.width() / 3;
        if ((dirs & UP) != 0) cv.drawRoundRect(dpad.left + t, dpad.top, dpad.right - t, dpad.top + t, 10, 10, light);
        if ((dirs & DOWN) != 0) cv.drawRoundRect(dpad.left + t, dpad.bottom - t, dpad.right - t, dpad.bottom, 10, 10, light);
        if ((dirs & LEFT) != 0) cv.drawRoundRect(dpad.left, dpad.top + t, dpad.left + t, dpad.bottom - t, 10, 10, light);
        if ((dirs & RIGHT) != 0) cv.drawRoundRect(dpad.right - t, dpad.top + t, dpad.right, dpad.bottom - t, 10, 10, light);
        for (Btn b : btns) draw(cv, b.pic, b.r, (held & b.bits) != 0, alpha);
    }

    private void stick(Canvas cv, Bitmap base, Bitmap knob, float x, float y, float radius, float dx, float dy) {
        RectF r = new RectF(x - radius, y - radius, x + radius, y + radius);
        draw(cv, base, r, false, alpha);
        float k = radius * 0.44f, o = radius * 0.5f;
        r.set(x + dx * o - k, y - dy * o - k, x + dx * o + k, y - dy * o + k);
        draw(cv, knob, r, false, alpha);
    }

    private int hit(float x, float y) {
        if (Math.hypot(x - cx, y - cy) < radius * 1.25f) return STICK;
        for (int i = 0; i < btns.length; i++) {
            tmp.set(btns[i].r);
            tmp.inset(-tmp.width() * 0.14f, -tmp.height() * 0.14f);
            if (tmp.contains(x, y)) return i;
        }
        tmp.set(dpad);
        tmp.inset(-dpad.width() * 0.12f, -dpad.height() * 0.12f);
        if (tmp.contains(x, y)) return DPAD;
        return Math.hypot(x - cx2, y - cy2) < radius2 * 1.2f ? STICK2 : NONE;
    }

    /** the finger's effect at x, y; buttons follow a finger that slides from one to another */
    private void apply(int id, float x, float y) {
        int o = owner.get(id, NONE);
        if (o == STICK) {
            float dx = (x - cx) / radius, dy = (cy - y) / radius, m = (float) Math.hypot(dx, dy);
            if (m > 1) { dx /= m; dy /= m; }
            lx = dx; ly = dy;
        } else if (o == STICK2) {
            float dx = (x - cx2) / radius2, dy = (cy2 - y) / radius2, m = (float) Math.hypot(dx, dy);
            if (m > 1) { dx /= m; dy /= m; }
            rx = dx; ry = dy;
        } else if (o == DPAD) {
            float dx = (x - dpad.centerX()) / dpad.width(), dy = (y - dpad.centerY()) / dpad.height();
            dirs = (dy < -0.16f ? UP : 0) | (dy > 0.16f ? DOWN : 0) | (dx < -0.16f ? LEFT : 0) | (dx > 0.16f ? RIGHT : 0);
        } else if (o >= 0) {
            int n = hit(x, y);
            if (n >= 0 && n != o) owner.put(id, n);
        }
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        int a = e.getActionMasked(), i = e.getActionIndex(), id = e.getPointerId(i);
        if (a == MotionEvent.ACTION_DOWN || a == MotionEvent.ACTION_POINTER_DOWN) {
            float x = e.getX(i), y = e.getY(i);
            if (toggle.contains(x, y)) { shown = !shown; release(); return true; }
            if (!shown) return a == MotionEvent.ACTION_POINTER_DOWN;      /* let the game have the touch */
            int h = hit(x, y);
            owner.put(id, h);
            if (h != NONE && buzz) performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY, HapticFeedbackConstants.FLAG_IGNORE_VIEW_SETTING);
            apply(id, x, y);
        } else if (a == MotionEvent.ACTION_MOVE) {
            for (int k = 0; k < e.getPointerCount(); k++) apply(e.getPointerId(k), e.getX(k), e.getY(k));
        } else if (a == MotionEvent.ACTION_CANCEL || a == MotionEvent.ACTION_UP) {
            release();
            return true;
        } else if (a == MotionEvent.ACTION_POINTER_UP) {
            int o = owner.get(id, NONE);
            owner.remove(id);
            if (o == STICK) { lx = 0; ly = 0; }
            if (o == STICK2) { rx = 0; ry = 0; }
            if (o == DPAD) dirs = 0;
        }
        send();
        return true;
    }

    private void release() {
        owner.clear();
        lx = ly = rx = ry = 0;
        dirs = 0;
        send();
    }

    private void send() {
        held = 0;
        for (int k = 0; k < owner.size(); k++) if (owner.valueAt(k) >= 0) held |= btns[owner.valueAt(k)].bits;
        GameActivity.nativeSetPad((held | dirs) & 0xFFFF, (held & LT) != 0 ? 255 : 0, (held & RT) != 0 ? 255 : 0,
                (int) (lx * 32767), (int) (ly * 32767), (int) (rx * 32767), (int) (ry * 32767), shown ? 1 : 0);
        invalidate();
    }
}
