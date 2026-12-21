package com.fpww.volvisionmods;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.graphics.ColorMatrix;
import android.graphics.ColorMatrixColorFilter;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.util.SparseArray;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;

/**
 * Touch gamepad overlay (glossy Xbox-style sprites) driving XInput pad 0 + dedicated right analog stick & drag look
 * (WdActivity.native*). Includes Hack/Profile (X), Cover/Vault (A), Takedown/Cancel (B), Focus/Weapon (Y),
 * Weapon Wheel (LB), Craft/Gadget (RB), Aim/Brake (LT), Shoot/Accelerate (RT), Phone/D-Pad, Map (Back), Pause (Start).
 */
public class PadView extends View {
    static final int DPAD_UP = 0x1, DPAD_DOWN = 0x2, DPAD_LEFT = 0x4, DPAD_RIGHT = 0x8;
    static final int START = 0x10, BACK = 0x20, LS = 0x40, RS = 0x80, LB = 0x100, RB = 0x200;
    static final int A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000;
    static final int LT = 1 << 16, RT = 1 << 17;

    private static final class Btn {
        final String label; final int bits; final RectF r = new RectF(); final boolean round;
        Btn(String label, int bits, boolean round) { this.label = label; this.bits = bits; this.round = round; }
    }

    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG), stroke = new Paint(Paint.ANTI_ALIAS_FLAG),
            text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Btn[] btns = {
        new Btn("A", A, true), new Btn("B", B, true), new Btn("X", X, true), new Btn("Y", Y, true),
        new Btn("LB", LB, false), new Btn("RB", RB, false), new Btn("LT", LT, false), new Btn("RT", RT, false),
        new Btn("Map", BACK, false), new Btn("Start", START, false),
        new Btn("LS", LS, true), new Btn("RS", RS, true),
        new Btn("↑", DPAD_UP, false), new Btn("↓", DPAD_DOWN, false),
        new Btn("←", DPAD_LEFT, false), new Btn("→", DPAD_RIGHT, false),
    };
    private final RectF toggle = new RectF();
    private final Paint sp = new Paint(Paint.ANTI_ALIAS_FLAG | Paint.FILTER_BITMAP_FLAG);
    private final ColorMatrixColorFilter pressedFilter = new ColorMatrixColorFilter(new ColorMatrix(new float[] {
            1.25f, 0, 0, 0, 25, 0, 1.25f, 0, 0, 25, 0, 0, 1.25f, 0, 25, 0, 0, 0, 1, 0 }));
    private Bitmap bmA, bmB, bmX, bmY, bmLB, bmRB, bmLT, bmRT, bmBack, bmStart, bmHome, bmL3, bmR3, bmDpad, bmBaseL, bmBaseR, bmKnobL, bmKnobR;
    private Bitmap bm(int id) {
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inScaled = false;
        return BitmapFactory.decodeResource(getResources(), id, o);
    }
    private Bitmap spriteFor(String label) {
        switch (label) {
            case "A": return bmA; case "B": return bmB; case "X": return bmX; case "Y": return bmY;
            case "LB": return bmLB; case "RB": return bmRB; case "LT": return bmLT; case "RT": return bmRT;
            case "Map": return bmBack; case "Start": return bmStart; case "LS": return bmL3; case "RS": return bmR3;
            default: return null;
        }
    }
    private void drawSprite(Canvas cv, Bitmap b, RectF r, boolean down, int alpha) {
        if (b == null) return;
        float sc = down ? 0.92f : 1f;
        float cx = r.centerX(), cy = r.centerY(), hw = r.width() / 2 * sc, hh = r.height() / 2 * sc;
        sp.setAlpha(alpha);
        sp.setColorFilter(down ? pressedFilter : null);
        cv.drawBitmap(b, null, new RectF(cx - hw, cy - hh, cx + hw, cy + hh), sp);
        sp.setColorFilter(null);
    }
    private boolean shown;
    private float lookX, lookY;
    static final float LOOK_GAIN = 1.0f;
    private final SparseArray<Integer> owner = new SparseArray<>();
    private float stickCx, stickCy, stickR, rStickCx, rStickCy, rStickR, lx, ly, rx, ry, rsX0, rsY0;
    private long rsT0;
    private boolean rsMoved;
    private int held;

    private static boolean hasHardwareGamepad() {
        for (int id : InputDevice.getDeviceIds()) {
            InputDevice d = InputDevice.getDevice(id);
            if (d == null || d.isVirtual()) continue;
            String nm = d.getName() != null ? d.getName().toLowerCase(java.util.Locale.ROOT) : "";
            if (nm.contains("fpc") || nm.contains("fingerprint") || nm.contains("uinput") || nm.contains("gpio"))
                continue;
            int src = d.getSources();
            if ((src & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD
                    || (src & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) {
                return true;
            }
        }
        return false;
    }

    public void hideForGamepad() {
        if (shown) {
            shown = false;
            release();
            invalidate();
        }
    }

    public PadView(Context c, String touchMode) {
        super(c);
        bmA = bm(R.drawable.pad_a); bmB = bm(R.drawable.pad_b); bmX = bm(R.drawable.pad_x); bmY = bm(R.drawable.pad_y);
        bmLB = bm(R.drawable.pad_lb); bmRB = bm(R.drawable.pad_rb); bmLT = bm(R.drawable.pad_lt); bmRT = bm(R.drawable.pad_rt);
        bmBack = bm(R.drawable.pad_back); bmStart = bm(R.drawable.pad_start); bmHome = bm(R.drawable.pad_home);
        bmL3 = bm(R.drawable.pad_l3); bmR3 = bm(R.drawable.pad_r3); bmDpad = bm(R.drawable.pad_dpad);
        bmBaseL = bm(R.drawable.pad_stick_base_l); bmBaseR = bm(R.drawable.pad_stick_base_r);
        bmKnobL = bm(R.drawable.pad_knob_l); bmKnobR = bm(R.drawable.pad_knob_r);
        if ("on".equals(touchMode)) shown = true;
        else if ("off".equals(touchMode)) shown = false;
        else shown = !hasHardwareGamepad();
        stroke.setStyle(Paint.Style.STROKE);
        stroke.setStrokeWidth(3f);
        stroke.setColor(Color.argb(170, 255, 255, 255));
        text.setColor(Color.argb(225, 255, 255, 255));
        text.setTextAlign(Paint.Align.CENTER);
    }

    @Override protected void onSizeChanged(int w, int h, int ow, int oh) {
        float u = Math.min(w, h) / 12f;
        stickR = u * 1.55f; stickCx = u * 2.3f; stickCy = h - u * 2.5f;
        float cx = w - u * 2.5f, cy = h - u * 2.7f, b = u * 0.72f, d = u * 1.22f;
        btns[0].r.set(cx - b, cy + d - b, cx + b, cy + d + b);   // A bottom
        btns[1].r.set(cx + d - b, cy - b, cx + d + b, cy + b);   // B right
        btns[2].r.set(cx - d - b, cy - b, cx - d + b, cy + b);   // X left
        btns[3].r.set(cx - b, cy - d - b, cx + b, cy - d + b);   // Y top
        float sw = u * 2.1f, sh = u * 0.9f;
        btns[4].r.set(u * 0.5f, h - u * 6.4f, u * 0.5f + sw, h - u * 6.4f + sh);         // LB
        btns[6].r.set(u * 0.5f, h - u * 8.0f, u * 0.5f + sw, h - u * 8.0f + sw / 1.62f);   // LT
        btns[5].r.set(w - u * 0.5f - sw, h - u * 6.4f, w - u * 0.5f, h - u * 6.4f + sh); // RB
        btns[7].r.set(w - u * 0.5f - sw, h - u * 8.0f, w - u * 0.5f, h - u * 8.0f + sw / 1.62f); // RT
        btns[8].r.set(w / 2f - u * 1.5f, u * 0.4f, w / 2f - u * 0.5f, u * 1.4f);        // Back
        btns[9].r.set(w / 2f + u * 0.5f, u * 0.4f, w / 2f + u * 1.5f, u * 1.4f);        // Start
        float sb = u * 0.52f;
        btns[10].r.set(stickCx + stickR * 1.25f - sb, stickCy + stickR * 0.85f - sb, stickCx + stickR * 1.25f + sb, stickCy + stickR * 0.85f + sb);
        /* Dedicated Right Analog Stick (camera look) between D-Pad and face buttons */
        rStickR = u * 1.35f;
        rStickCx = w - u * 6.3f;
        rStickCy = h - u * 2.5f;
        btns[11].r.set(rStickCx - rStickR * 1.25f - sb, rStickCy + rStickR * 0.85f - sb, rStickCx - rStickR * 1.25f + sb, rStickCy + rStickR * 0.85f + sb);
        /* D-Pad (Phone / Quick Slots) positioned cleanly right of the left stick */
        float dcx = stickCx + u * 3.1f, dcy = h - u * 4.4f, db = u * 0.48f, dd = u * 1.06f;
        btns[12].r.set(dcx - db, dcy - dd - db, dcx + db, dcy - dd + db); // Up
        btns[13].r.set(dcx - db, dcy + dd - db, dcx + db, dcy + dd + db); // Down
        btns[14].r.set(dcx - dd - db, dcy - db, dcx - dd + db, dcy + db); // Left
        btns[15].r.set(dcx + dd - db, dcy - db, dcx + dd + db, dcy + db); // Right
        toggle.set(w - u * 1.5f, u * 0.4f, w - u * 0.5f, u * 1.4f);
        text.setTextSize(u * 0.42f);
    }

    @Override protected void onDraw(Canvas cv) {
        drawSprite(cv, bmHome, toggle, false, shown ? 150 : 110);
        if (!shown) return;
        final int AL = 235;
        drawSprite(cv, bmBaseL, new RectF(stickCx - stickR, stickCy - stickR, stickCx + stickR, stickCy + stickR), false, AL);
        float kr = stickR * 0.63f, off = stickR * 0.5f;
        drawSprite(cv, bmKnobL, new RectF(stickCx + lx * off - kr, stickCy - ly * off - kr, stickCx + lx * off + kr, stickCy - ly * off + kr), false, 250);
        float rkr = rStickR * 0.63f, roff = rStickR * 0.5f;
        drawSprite(cv, bmBaseR, new RectF(rStickCx - rStickR, rStickCy - rStickR, rStickCx + rStickR, rStickCy + rStickR), false, AL);
        drawSprite(cv, bmKnobR, new RectF(rStickCx + rx * roff - rkr, rStickCy - ry * roff - rkr, rStickCx + rx * roff + rkr, rStickCy - ry * roff + rkr), false, 250);
        /* D-Pad: one sprite across the four arm rects, pressed arm lit */
        RectF dp = new RectF(btns[14].r.left, btns[12].r.top, btns[15].r.right, btns[13].r.bottom);
        drawSprite(cv, bmDpad, dp, false, AL);
        fill.setColor(Color.argb(110, 255, 255, 255));
        for (int i = 12; i < 16; i++) if ((held & btns[i].bits) != 0) cv.drawRoundRect(btns[i].r, 10, 10, fill);
        for (Btn b : btns) {
            Bitmap bmp = spriteFor(b.label);
            if (bmp == null) continue;
            drawSprite(cv, bmp, b.r, (held & b.bits) != 0, AL);
        }
    }

    private int hit(float x, float y) {
        if (toggle.contains(x, y)) return -3;
        if (!shown) return -2;
        float dx = x - stickCx, dy = y - stickCy;
        if (dx * dx + dy * dy < stickR * stickR * 2.1f) return -1;
        float rdx = x - rStickCx, rdy = y - rStickCy;
        if (rdx * rdx + rdy * rdy < rStickR * rStickR * 1.9f) return -4;
        for (int i = 0; i < btns.length; i++) {
            RectF r = new RectF(btns[i].r);
            r.inset(-r.width() * 0.14f, -r.height() * 0.14f);
            if (r.contains(x, y)) return i;
        }
        return -2;
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        int a = e.getActionMasked(), idx = e.getActionIndex(), id = e.getPointerId(idx);
        switch (a) {
        case MotionEvent.ACTION_DOWN: case MotionEvent.ACTION_POINTER_DOWN: {
            int h = hit(e.getX(idx), e.getY(idx));
            if (h == -3) { shown = !shown; release(); invalidate(); return true; }
            owner.put(id, h);
            if (h == -2) { rsX0 = lookX = e.getX(idx); rsY0 = lookY = e.getY(idx); rsT0 = e.getEventTime(); rsMoved = false; }
            if (h >= 0) { held |= btns[h].bits; send(); }
            move(e);
            return true;
        }
        case MotionEvent.ACTION_MOVE:
            move(e);
            return true;
        case MotionEvent.ACTION_UP: case MotionEvent.ACTION_POINTER_UP: case MotionEvent.ACTION_CANCEL: {
            Integer h = owner.get(id);
            owner.remove(id);
            if (a == MotionEvent.ACTION_CANCEL || a == MotionEvent.ACTION_UP) owner.clear();
            if (h != null) {
                if (h == -1) { lx = 0; ly = 0; }
                if (h == -4) { rx = 0; ry = 0; }
                if (h == -2) {
                    if (!rsMoved && e.getEventTime() - rsT0 < 300)
                        WdActivity.nativeTap(e.getX(idx) / getWidth(), e.getY(idx) / getHeight());
                }
                if (h >= 0) held &= ~btns[h].bits;
            }
            if (owner.size() == 0) { held = 0; lx = ly = rx = ry = 0; }
            send();
            return true;
        }
        }
        return true;
    }

    private void move(MotionEvent e) {
        boolean padChanged = false;
        for (int i = 0; i < e.getPointerCount(); i++) {
            Integer h = owner.get(e.getPointerId(i));
            if (h == null) continue;
            float x = e.getX(i), y = e.getY(i);
            if (h == -1) {
                float dx = (x - stickCx) / stickR, dy = (y - stickCy) / stickR, m = (float) Math.hypot(dx, dy);
                if (m > 1) { dx /= m; dy /= m; }
                if (dx != lx || -dy != ly) { lx = dx; ly = -dy; padChanged = true; }
            } else if (h == -4) {
                float dx = (x - rStickCx) / rStickR, dy = (y - rStickCy) / rStickR, m = (float) Math.hypot(dx, dy);
                if (m > 1) { dx /= m; dy /= m; }
                if (dx != rx || -dy != ry) { rx = dx; ry = -dy; padChanged = true; }
            } else if (h == -2) {
                if (Math.hypot(x - rsX0, y - rsY0) > Math.max(stickR * 0.15f, 12f)) rsMoved = true;
                if (rsMoved) WdActivity.nativeLook((x - lookX) * LOOK_GAIN / getWidth(), (y - lookY) * LOOK_GAIN / getHeight());
                lookX = x; lookY = y;
            }
        }
        if (padChanged) send();
    }

    private void release() { owner.clear(); held = 0; lx = ly = rx = ry = 0; send(); }

    private void send() {
        WdActivity.nativeSetPad(held & 0xFFFF, (held & LT) != 0 ? 255 : 0, (held & RT) != 0 ? 255 : 0,
                (int) (lx * 32767), (int) (ly * 32767), (int) (rx * 32767), (int) (ry * 32767));
        invalidate();
    }
}
