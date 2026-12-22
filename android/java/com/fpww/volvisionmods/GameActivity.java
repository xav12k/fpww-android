package com.fpww.volvisionmods;

import android.content.SharedPreferences;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.Process;
import android.os.SystemClock;
import android.util.TypedValue;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.RelativeLayout;
import android.widget.TextView;

import org.libsdl.app.SDLActivity;

/** Runs the game: SDL3 owns the window, sound and controllers; libmain.so is the converted game with the runtime. */
public class GameActivity extends SDLActivity {
    private final Handler ui = new Handler(Looper.getMainLooper());
    private PadView pad;
    private TextView fps;
    private int lastFrames;
    private long lastTime;
    private String touch = "auto";

    static native void nativeSetPad(int buttons, int lt, int rt, int lx, int ly, int rx, int ry, int present);
    static native int nativeFrames();

    @Override protected String[] getLibraries() { return new String[] {"SDL3", "main"}; }

    @Override protected String[] getArguments() {
        return new String[] {getIntent().getStringExtra("game"), getIntent().getStringExtra("data")};
    }

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        if (mSurface == null || mLayout == null) return;
        SharedPreferences p = getSharedPreferences(Launcher.PREFS, MODE_PRIVATE);
        touch = p.getString("s_touch", "auto");
        ViewGroup.LayoutParams all = new RelativeLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT);
        pad = new PadView(this, touch, Launcher.number(p, "topacity", 70), Launcher.number(p, "tsize", 100) / 100f, p.getString("layout", ""), Launcher.on(p, "vibration", true));
        mLayout.addView(pad, all);
        if (Launcher.on(p, "fpsMeter", true)) {
            fps = new TextView(this);
            fps.setTextColor(0xFFFFFFFF);
            fps.setTextSize(TypedValue.COMPLEX_UNIT_SP, 13);
            fps.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
            fps.setBackgroundColor(0x99000000);
            fps.setPadding(16, 4, 16, 4);
            fps.setText("starting…");
            RelativeLayout.LayoutParams l = new RelativeLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT);
            l.leftMargin = 24;
            l.topMargin = 14;
            mLayout.addView(fps, l);
            ui.postDelayed(meter, 500);
        }
        WindowManager.LayoutParams w = getWindow().getAttributes();
        prefer60Hz(w);
        if (Build.VERSION.SDK_INT >= 28) w.layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        getWindow().setAttributes(w);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }

    /** The panel's mode at this resolution with 60 Hz (from BelmanteGu's USF4 port): its vsync then paces the game, and
     *  the runtime leaves the frame limiter off (USF_DISPLAY_HZ, dxvk_bridge.c). Without such a mode only the rate is asked. */
    private void prefer60Hz(WindowManager.LayoutParams w) {
        w.preferredRefreshRate = 60f;
        if (Build.VERSION.SDK_INT < 30 || getDisplay() == null) return;
        android.view.Display.Mode cur = getDisplay().getMode();
        for (android.view.Display.Mode m : getDisplay().getSupportedModes())
            if (m.getPhysicalWidth() == cur.getPhysicalWidth() && m.getPhysicalHeight() == cur.getPhysicalHeight() && Math.abs(m.getRefreshRate() - 60f) < 1f) {
                w.preferredDisplayModeId = m.getModeId();
                nativeSetenv("USF_DISPLAY_HZ", "60");
                return;
            }
    }

    private final Runnable meter = new Runnable() {
        @Override public void run() {
            int n = nativeFrames();
            long now = SystemClock.elapsedRealtime();
            if (n > 0 && lastTime > 0) fps.setText(Math.round((n - lastFrames) * 1000.0 / (now - lastTime)) + " FPS");
            lastFrames = n;
            lastTime = now;
            ui.postDelayed(this, 1000);
        }
    };

    private boolean fromController(int source) {
        return (source & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD || (source & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }
    @Override public boolean dispatchKeyEvent(KeyEvent e) {
        if (pad != null && "auto".equals(touch) && e.getDevice() != null && fromController(e.getSource())) pad.hide();
        return super.dispatchKeyEvent(e);
    }
    @Override public boolean dispatchGenericMotionEvent(MotionEvent e) {
        if (pad != null && "auto".equals(touch) && fromController(e.getSource())) pad.hide();
        return super.dispatchGenericMotionEvent(e);
    }

    @Override protected void onDestroy() {
        ui.removeCallbacksAndMessages(null);
        super.onDestroy();
        Process.killProcess(Process.myPid());          /* the next start begins with a clean process */
    }
}
