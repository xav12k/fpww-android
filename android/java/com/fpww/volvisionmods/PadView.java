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
 * The touch controls: an Xbox pad drawn over the game (left stick, d-pad, A B X Y, bumpers, triggers, Start, Back). Its
 * state goes to the runtime as player 1's controller (GameActivity.nativeSetPad). The small button at the top right
 * hides and shows it; with a real controller connected it starts hidden ("auto").
 */
final class PadView extends View {
    static final int UP = 0x1, DOWN = 0x2, LEFT = 0x4, RIGHT = 0x8, START = 0x10, BACK = 0x20, LB = 0x100, RB = 0x200,
            A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000, LT = 1 << 16, RT = 1 << 17;
    private static final int STICK = -1, NONE = -2, DPAD = -3;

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
    private final Bitmap base, knob, dpadPic, home;
    private final RectF dpad = new RectF(), toggle = new RectF(), tmp = new RectF();
    private final SparseArray<Integer> owner = new SparseArray<>();       /* finger -> button index, STICK, DPAD or NONE */
    private final int alpha;
    private final float size;
    private float cx, cy, radius, lx, ly;
    private int held, dirs;
    private boolean shown;

    PadView(Context c, String mode, int opacity, float size) {
        super(c);
        this.alpha = opacity * 255 / 100;
        this.size = size;
        btns = new Btn[] {
            new Btn(A, pic(R.drawable.pad_a)), new Btn(B, pic(R.drawable.pad_b)), new Btn(X, pic(R.drawable.pad_x)), new Btn(Y, pic(R.drawable.pad_y)),
            new Btn(LB, pic(R.drawable.pad_lb)), new Btn(RB, pic(R.drawable.pad_rb)), new Btn(LT, pic(R.drawable.pad_lt)), new Btn(RT, pic(R.drawable.pad_rt)),
            new Btn(BACK, pic(R.drawable.pad_back)), new Btn(START, pic(R.drawable.pad_start))};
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
        float u = Math.min(w, h) / 12f * size;
        radius = u * 1.6f; cx = u * 2.4f; cy = h - u * 2.4f;
        float ax = w - u * 2.6f, ay = h - u * 2.7f, b = u * 0.8f, d = u * 1.32f;
        btns[0].r.set(ax - b, ay + d - b, ax + b, ay + d + b);
        btns[1].r.set(ax + d - b, ay - b, ax + d + b, ay + b);
        btns[2].r.set(ax - d - b, ay - b, ax - d + b, ay + b);
        btns[3].r.set(ax - b, ay - d - b, ax + b, ay - d + b);
        float sw = u * 2.1f, sh = u * 0.9f, e = u * 0.5f;
        btns[4].r.set(e, h - u * 6.6f, e + sw, h - u * 6.6f + sh);
        btns[5].r.set(w - e - sw, h - u * 6.6f, w - e, h - u * 6.6f + sh);
        btns[6].r.set(e, h - u * 8.2f, e + sw, h - u * 8.2f + sw / 1.62f);
        btns[7].r.set(w - e - sw, h - u * 8.2f, w - e, h - u * 8.2f + sw / 1.62f);
        btns[8].r.set(w / 2f - u * 1.5f, u * 0.4f, w / 2f - u * 0.5f, u * 1.4f);
        btns[9].r.set(w / 2f + u * 0.5f, u * 0.4f, w / 2f + u * 1.5f, u * 1.4f);
        float px = cx + u * 4.0f, py = h - u * 1.95f, pr = u * 1.45f;
        dpad.set(px - pr, py - pr, px + pr, py + pr);
        toggle.set(w - u * 1.5f, u * 0.4f, w - u * 0.5f, u * 1.4f);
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
        draw(cv, home, toggle, false, shown ? 130 : 90);
        if (!shown) return;
        RectF r = new RectF(cx - radius, cy - radius, cx + radius, cy + radius);
        draw(cv, base, r, false, alpha);
        float k = radius * 0.63f, o = radius * 0.5f;
        r.set(cx + lx * o - k, cy - ly * o - k, cx + lx * o + k, cy - ly * o + k);
        draw(cv, knob, r, false, alpha);
        draw(cv, dpadPic, dpad, false, alpha);
        float t = dpad.width() / 3;
        if ((dirs & UP) != 0) cv.drawRoundRect(dpad.left + t, dpad.top, dpad.right - t, dpad.top + t, 10, 10, light);
        if ((dirs & DOWN) != 0) cv.drawRoundRect(dpad.left + t, dpad.bottom - t, dpad.right - t, dpad.bottom, 10, 10, light);
        if ((dirs & LEFT) != 0) cv.drawRoundRect(dpad.left, dpad.top + t, dpad.left + t, dpad.bottom - t, 10, 10, light);
        if ((dirs & RIGHT) != 0) cv.drawRoundRect(dpad.right - t, dpad.top + t, dpad.right, dpad.bottom - t, 10, 10, light);
        for (Btn b : btns) draw(cv, b.pic, b.r, (held & b.bits) != 0, alpha);
    }

    private int hit(float x, float y) {
        if (Math.hypot(x - cx, y - cy) < radius * 1.45f) return STICK;
        for (int i = 0; i < btns.length; i++) {
            tmp.set(btns[i].r);
            tmp.inset(-tmp.width() * 0.14f, -tmp.height() * 0.14f);
            if (tmp.contains(x, y)) return i;
        }
        tmp.set(dpad);
        tmp.inset(-dpad.width() * 0.12f, -dpad.height() * 0.12f);
        return tmp.contains(x, y) ? DPAD : NONE;
    }

    /** the finger's effect at x, y; buttons follow a finger that slides from one to another */
    private void apply(int id, float x, float y) {
        int o = owner.get(id, NONE);
        if (o == STICK) {
            float dx = (x - cx) / radius, dy = (cy - y) / radius, m = (float) Math.hypot(dx, dy);
            if (m > 1) { dx /= m; dy /= m; }
            lx = dx; ly = dy;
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
            if (h != NONE) performHapticFeedback(HapticFeedbackConstants.VIRTUAL_KEY, HapticFeedbackConstants.FLAG_IGNORE_VIEW_SETTING);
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
            if (o == DPAD) dirs = 0;
        }
        send();
        return true;
    }

    private void release() {
        owner.clear();
        lx = ly = 0;
        dirs = 0;
        send();
    }

    private void send() {
        held = 0;
        for (int k = 0; k < owner.size(); k++) if (owner.valueAt(k) >= 0) held |= btns[owner.valueAt(k)].bits;
        GameActivity.nativeSetPad((held | dirs) & 0xFFFF, (held & LT) != 0 ? 255 : 0, (held & RT) != 0 ? 255 : 0,
                (int) (lx * 32767), (int) (ly * 32767), shown ? 1 : 0);
        invalidate();
    }
}
