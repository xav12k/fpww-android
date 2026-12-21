package io.github.belmantegu.usfivpc;

import android.content.Intent;
import android.graphics.Canvas;
import android.hardware.input.InputManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.FrameLayout;

import io.github.belmantegu.ds.android.PerfLog;
import io.github.belmantegu.ds.core.AutoStart;

import org.libsdl.app.SDLActivity;

import java.io.File;
import java.util.HashMap;
import java.util.Map;

/**
 * The game: SDL3 runs libmain.so (the recompiled game + the runtime) with the game folder and the data folder as
 * arguments. Over it: the touch pad (TouchPad), the FPS counter (FpsView), the pause (PauseMenu: the approved
 * docs/mockups/pause-game.html, drawn natively with the launcher's pieces), the button editor (EditorView) and, over
 * everything, the achievement toast (AchToastView: the runtime calls onAchievement for each unlock).
 *
 * The settings the runtime needs at start become environment variables here, before the libraries load: USF_LINES
 * (Resolution scale), USF_NO_MOVIES (Anime movies off), the graphics (Graphics.env), online play (Online.env: USF_NET,
 * USF_NET_ID, USF_NET_NAME, USF_NET_PEER, with the Station-Z room's addresses when the launcher found one).
 * The runtime also reads <data>/env.txt itself, after these (its lines win). The MENU button, BACK and a controller's
 * Guide open the pause: the game's last frame is copied (FrameShot) and the pause opens over the running game, every
 * input going to it until it closes. The game is not held: SDL's own pause, used for that before, cut the sound
 * and the game ran fast to catch up after it (the user's "past 60"); SDL pauses it only when the app leaves the
 * screen, as SDL does. The window asks for a 60 Hz display mode (the S23's panel runs at 120: the game's 60 frames
 * then come evenly). While the game runs, the Wi-Fi multicast lock lets the LAN lobby search through.
 */
public class GameActivity extends SDLActivity implements TouchPad.SettingsListener, PauseMenu.Host, EditorView.Host,
        InputManager.InputDeviceListener {
    private static final String TAG = "usfiv";
    /** Set by the launcher when "Open game directly" started this game. */
    static final String EXTRA_AUTOSTART = "autostart";

    private TouchPad pad;
    private FpsView fps;
    private PauseMenu pause;
    private EditorView editor;
    private AchToastView toast;
    /** the toasts' icons are decoded here, in order, before the card shows */
    private final java.util.concurrent.ExecutorService icons = java.util.concurrent.Executors.newSingleThreadExecutor();
    private MenuArt art;
    private final Online online = new Online();
    private final Handler ui = new Handler(Looper.getMainLooper());
    private long foregroundSince;
    private boolean autoStarted, opening;
    /** the restart-only values the running game started with (the pause's REINICIAR badge) */
    private final Map<String, String> started = new HashMap<>();
    private String stick = "";

    @Override
    protected String[] getLibraries() { return new String[] {"SDL3", "main"}; }

    @Override
    protected String[] getArguments() {
        GameFiles files = new GameFiles(this);
        return new String[] {files.gameDir().getPath(), files.saveDir().getPath()};
    }

    private static void setenv(String name, String value) {
        try {
            if (value == null) Os.unsetenv(name); else Os.setenv(name, value, true);
            Log.i(TAG, "env " + name + "=" + value);
        } catch (ErrnoException e) {
            Log.w(TAG, "setenv " + name, e);
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        for (String k : MenuPages.RESTART) started.put(k, Settings.get(this, k));
        File data = new GameFiles(this).saveDir();
        setenv("USF_NO_MOVIES", "false".equals(started.get("movies")) ? "1" : null);
        setenv("USF_LINES", String.valueOf(Settings.lines(this)));
        for (String[] e : Graphics.env(this)) setenv(e[0], e[1]);   /* Options, Graphics (Graphics.java) */
        for (String[] e : Online.env(this, data, getIntent())) setenv(e[0], e[1]);   /* + the Station-Z room */
        prefer60Hz();
        super.onCreate(savedInstanceState);
        if (mLayout == null) return;                // SDL failed to load and is showing its error dialog
        pad = new TouchPad(this);
        pad.setSettingsListener(this);
        mLayout.addView(pad, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        // our layers in a FrameLayout of their own (SDL's mLayout is a RelativeLayout)
        FrameLayout overlay = new FrameLayout(this);
        mLayout.addView(overlay, new ViewGroup.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        fps = new FpsView(this);
        overlay.addView(fps, new FrameLayout.LayoutParams(-1, -1));
        art = new MenuArt(this);
        pause = new PauseMenu(this, art, this);
        overlay.addView(pause, new FrameLayout.LayoutParams(-1, -1));
        editor = new EditorView(this, this);
        overlay.addView(editor, new FrameLayout.LayoutParams(-1, -1));
        toast = new AchToastView(this);
        overlay.addView(toast, new FrameLayout.LayoutParams(-1, -1));
        ((InputManager) getSystemService(INPUT_SERVICE)).registerInputDeviceListener(this, null);
        applyLive();
        PerfLog.sessionStarted(this);
        PerfLog.start(Game.manifest(this).perfTag);
        autoStarted = getIntent().getBooleanExtra(EXTRA_AUTOSTART, false);
        online.start(this);
        ui.postDelayed(sampler, 2000);
        loadArt();
    }

    /** The pause's pictures (MenuArt.PAUSE, ~15 MB), decoded on a worker once the game is loading: the first pause
     *  then opens at once. Without them (no art made yet) the pause is drawn plain. */
    private void loadArt() {
        final File dir = new File(getFilesDir(), "launcher_art");
        Thread t = new Thread(() -> {
            try { Thread.sleep(3000); } catch (InterruptedException e) { return; }
            if (dir.isDirectory()) art.load(this, dir, true);
            ui.post(() -> { editor.look(art, false); pause.invalidate(); });
        }, "pause-art");
        t.setPriority(Thread.MIN_PRIORITY);
        t.start();
    }

    private final Runnable sampler = new Runnable() {
        @Override public void run() { online.sample(); ui.postDelayed(this, 2000); }
    };

    /** What applies at once: the touch pad (shown, hidden with a controller, opacity, size, positions) and the counter. */
    private void applyLive() {
        if (pad == null) return;
        pad.setVisibility(padShown() && !pause.isOpen() && !editor.isOpen() ? View.VISIBLE : View.GONE);
        pad.applyPreferences();
        String f = Settings.get(this, "fps");
        fps.setMode(f.equals("full") ? 2 : f.equals("simple") ? 1 : 0);
    }

    /** On-screen controls on, unless a controller is connected and "Hide with a controller" is on. */
    private boolean padShown() {
        boolean controller = false;
        for (int id : InputDevice.getDeviceIds())
            if (isController(InputDevice.getDevice(id))) controller = true;
        return TouchLayout.visible(this) && !(controller && TouchLayout.autoHide(this));
    }

    /** A real controller: a gamepad with sticks, or with the A and B buttons. Phones' own sensors can claim the gamepad
     *  source too (the Redmi 10C's fingerprint reader "uinput-silead" does), and must not hide the touch pad. */
    static boolean isController(InputDevice d) {
        if (d == null || d.isVirtual() || (d.getSources() & InputDevice.SOURCE_GAMEPAD) != InputDevice.SOURCE_GAMEPAD) return false;
        if (d.getName() != null && d.getName().startsWith("uinput")) return false;
        if ((d.getSources() & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK) return true;
        boolean[] k = d.hasKeys(KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B);
        return k[0] && k[1];
    }

    @Override public void onInputDeviceAdded(int id) { applyLive(); }
    @Override public void onInputDeviceRemoved(int id) { applyLive(); }
    @Override public void onInputDeviceChanged(int id) { applyLive(); }

    // ---- "Open game directly": the launcher's mark is cleared once the game has run for a while ----

    private final Runnable confirmAutoStart = () -> { autoStarted = false; LauncherActivity.clearAutoStartMark(this); };

    @Override
    protected void onResume() {
        super.onResume();
        foregroundSince = android.os.SystemClock.elapsedRealtime();
        if (autoStarted && mLayout != null) mLayout.postDelayed(confirmAutoStart, AutoStart.CONFIRM_MS);
    }

    private void endForeground() {
        if (foregroundSince == 0) return;
        PerfLog.addPlayTime(this, (android.os.SystemClock.elapsedRealtime() - foregroundSince) / 1000);
        foregroundSince = 0;
    }

    // ---- The display at 60 Hz, the achievement toast ----

    /** The panel's rate at this resolution closest to 60 Hz (API 30+: a 120 Hz panel would show the game's 60 frames
     *  unevenly while the system chose its rate). A mode's own rate or, API 31+, one of its seamless alternatives:
     *  Samsung's Galaxy A32 lists only its 90 Hz mode to apps, with 60 as the alternative (picking the mode alone left
     *  the panel at 90: 54 fps, uneven). For an alternative only the rate is asked (a pinned mode would keep its own).
     *  The rate goes to the runtime as USF_DISPLAY_HZ: at 60 the vsync paces the game and DXVK's limiter is left off
     *  (runtime/src/d3d9/dxvk_bridge.c; both together: 55 fps). */
    private void prefer60Hz() {
        /* FRAME RATE 120 (interpolated): the panel at 120 Hz, the game still at 60 (runtime/src/d3d9/dxvk_bridge.c
           then shows a frame made in between before each of the game's: dxvk_mobile_interp.patch) */
        final float target = "f120".equals(Graphics.get(this, "gframes")) ? 120 : 60;
        setenv("USF_DISPLAY_HZ", null);
        if (android.os.Build.VERSION.SDK_INT < 30) return;
        android.view.Display d = getDisplay();
        if (d == null) return;
        android.view.Display.Mode cur = d.getMode(), best = null;
        float rate = 0;
        for (android.view.Display.Mode m : d.getSupportedModes()) {
            if (m.getPhysicalWidth() != cur.getPhysicalWidth() || m.getPhysicalHeight() != cur.getPhysicalHeight()) continue;
            float[] alt = android.os.Build.VERSION.SDK_INT >= 31 ? m.getAlternativeRefreshRates() : new float[0];
            float[] all = java.util.Arrays.copyOf(alt, alt.length + 1);
            all[alt.length] = m.getRefreshRate();
            for (float r : all)
                if (best == null || Math.abs(r - target) < Math.abs(rate - target)
                        || (Math.abs(r - target) == Math.abs(rate - target) && r == m.getRefreshRate())) { best = m; rate = r; }
        }
        if (best == null) return;
        /* no 60 Hz listed (the A32 shows apps only its 90 Hz mode, though the panel runs at 60 too): ask for the rate
           alone; the system picks a mode that gives it */
        if (target == 120 && Math.abs(rate - 120) > 1) {      /* no 120 Hz panel: no interpolation, 60 as before */
            setenv("USF_INTERP", null);
            prefer60HzOnly(d, cur);
            return;
        }
        if (Math.abs(rate - target) > 1) { best = cur; rate = target; }
        boolean own = rate == best.getRefreshRate();
        android.view.WindowManager.LayoutParams lp = getWindow().getAttributes();
        lp.preferredDisplayModeId = own ? best.getModeId() : 0;
        lp.preferredRefreshRate = rate;
        getWindow().setAttributes(lp);
        setenv("USF_DISPLAY_HZ", String.valueOf(Math.round(rate)));
        Log.i(TAG, "display: " + rate + " Hz (" + (own ? "mode " + best.getModeId() : "alternative of mode " + best.getModeId()) + ")");
    }

    /** The 60 Hz request alone (the interpolation asked on a panel without 120 Hz). */
    private void prefer60HzOnly(android.view.Display d, android.view.Display.Mode cur) {
        android.view.WindowManager.LayoutParams lp = getWindow().getAttributes();
        lp.preferredDisplayModeId = 0;
        lp.preferredRefreshRate = 60;
        getWindow().setAttributes(lp);
        setenv("USF_DISPLAY_HZ", "60");
        Log.i(TAG, "display: 60 Hz (no 120 Hz mode for the interpolation)");
    }

    /** The runtime's call for each new unlock (runtime/src/android_ach.c, the game thread): the texts as UTF-8, the
     *  pack's icon path (.ppm, "" = the trophy), gold = the one that completes 100%, lang 0 pt, 1 en, 2 es. */
    @SuppressWarnings("unused")
    public void onAchievement(byte[] title, byte[] desc, byte[] icon, boolean gold, int lang) {
        final java.nio.charset.Charset u = java.nio.charset.StandardCharsets.UTF_8;
        final String t = new String(title, u), d = new String(desc, u), i = new String(icon, u);
        Log.i(TAG, "achievement toast: " + t + (gold ? " (100%)" : ""));
        icons.execute(() -> {
            final android.graphics.Bitmap b = AchToastView.loadIcon(i);
            ui.post(() -> { if (toast != null) toast.push(t, d, b, gold, lang); });
        });
    }

    // ---- The pause (PauseMenu.Host) ----

    @Override
    public void onOpenSettings() { openPause(); }

    private void openPause() {
        if (pause == null || pause.isOpen() || editor.isOpen() || opening) return;
        opening = true;
        if (pad != null) pad.releaseAll();
        final boolean match = online.inMatch();
        pause.frame.take(mSurface, ok -> {
            opening = false;
            Log.i(TAG, "pause: open over the running game" + (match ? " (an online match is on)" : ""));
            pause.open();
            applyLive();
        });
    }

    @Override public void resumeGame() { applyLive(); }

    @Override public void openEditor() { editor.open(); }

    @Override public void onEditorClosed(boolean saved) {
        if (pad != null) pad.applyPreferences();
        pause.editDone(saved);
    }

    @Override
    public void leave(String kind) {
        if (kind.equals("quit")) quit();
        else leaveGame(kind.equals("restart"));
    }

    @Override public void changed(String key) { applyLive(); }

    @Override public void askText(String key) { TextAsk.row(this, art, key, () -> pause.textChanged(key)); }

    @Override public void resetPositions() { TouchLayout.reset(this); applyLive(); }

    @Override
    public boolean drawPad(Canvas c) {
        if (pad == null || !padShown()) return false;
        if (pad.getWidth() != mLayout.getWidth() || pad.getHeight() != mLayout.getHeight())
            pad.layout(0, 0, mLayout.getWidth(), mLayout.getHeight());   /* hidden since the start: never laid out */
        pad.draw(c);
        return true;
    }

    @Override
    public Map<String, String> info() {
        Map<String, String> m = new HashMap<>();
        m.put("netip", Online.shownAddresses(this));
        return m;
    }

    @Override public String started(String key) { return started.get(key); }

    // ---- Keys: the open screen takes them all; otherwise BACK and Guide open the pause ----

    /** The pause's name for a key (as the launcher's), or null for one it does not use. */
    private static String keyName(int code) {
        switch (code) {
            case KeyEvent.KEYCODE_DPAD_UP: case KeyEvent.KEYCODE_W: return "up";
            case KeyEvent.KEYCODE_DPAD_DOWN: case KeyEvent.KEYCODE_S: return "down";
            case KeyEvent.KEYCODE_DPAD_LEFT: case KeyEvent.KEYCODE_A: return "left";
            case KeyEvent.KEYCODE_DPAD_RIGHT: case KeyEvent.KEYCODE_D: return "right";
            case KeyEvent.KEYCODE_BUTTON_A: case KeyEvent.KEYCODE_DPAD_CENTER: case KeyEvent.KEYCODE_ENTER:
            case KeyEvent.KEYCODE_NUMPAD_ENTER: case KeyEvent.KEYCODE_SPACE: return "ok";
            case KeyEvent.KEYCODE_BUTTON_B: case KeyEvent.KEYCODE_BACK: case KeyEvent.KEYCODE_ESCAPE: case KeyEvent.KEYCODE_DEL: return "back";
            case KeyEvent.KEYCODE_BUTTON_X: case KeyEvent.KEYCODE_X: return "def";
            case KeyEvent.KEYCODE_BUTTON_L1: case KeyEvent.KEYCODE_Q: case KeyEvent.KEYCODE_PAGE_UP: return "prev";
            case KeyEvent.KEYCODE_BUTTON_R1: case KeyEvent.KEYCODE_E: case KeyEvent.KEYCODE_PAGE_DOWN: return "next";
            case KeyEvent.KEYCODE_BUTTON_START: case KeyEvent.KEYCODE_BUTTON_MODE: case KeyEvent.KEYCODE_BUTTON_SELECT:
            case KeyEvent.KEYCODE_P: case KeyEvent.KEYCODE_F1: return "start";
            default: return null;
        }
    }

    private void input(String name) {
        if (editor.isOpen()) editor.input(name);
        else if (pause.isOpen()) pause.input(name);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        int k = e.getKeyCode();
        if (pause == null || k == KeyEvent.KEYCODE_VOLUME_UP || k == KeyEvent.KEYCODE_VOLUME_DOWN) return super.dispatchKeyEvent(e);
        boolean down = e.getAction() == KeyEvent.ACTION_DOWN;
        if (editor.isOpen()) { if (down) editor.onKey(k); return true; }
        if (pause.isOpen() || opening) {
            String name = keyName(k);
            boolean move = "up".equals(name) || "down".equals(name) || "left".equals(name) || "right".equals(name);
            if (down && name != null && (e.getRepeatCount() == 0 || move)) pause.input(name);
            return true;                                          /* nothing reaches the game while paused */
        }
        if (k == KeyEvent.KEYCODE_BUTTON_MODE || k == KeyEvent.KEYCODE_BACK) {
            if (down && e.getRepeatCount() == 0) openPause();
            return true;
        }
        return super.dispatchKeyEvent(e);
    }

    /** The left stick and the hat as the D-pad while the pause or the editor is up: once, then after 380 ms every
     *  90 ms (the editor: 30) while held. */
    private final Runnable stickRepeat = new Runnable() {
        @Override public void run() {
            if (stick.isEmpty()) return;
            input(stick);
            ui.postDelayed(this, editor.isOpen() ? 30 : 90);
        }
    };

    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent e) {
        boolean menu = pause != null && (pause.isOpen() || editor.isOpen());
        if (!menu) return super.dispatchGenericMotionEvent(e);
        if ((e.getSource() & InputDevice.SOURCE_JOYSTICK) != 0 && e.getAction() == MotionEvent.ACTION_MOVE) {
            float y = e.getAxisValue(MotionEvent.AXIS_Y), hy = e.getAxisValue(MotionEvent.AXIS_HAT_Y);
            float x = e.getAxisValue(MotionEvent.AXIS_X), hx = e.getAxisValue(MotionEvent.AXIS_HAT_X);
            String d = y < -.6f || hy < -.5f ? "up" : y > .6f || hy > .5f ? "down" : x < -.6f || hx < -.5f ? "left" : x > .6f || hx > .5f ? "right" : "";
            if (!d.equals(stick)) {
                stick = d;
                ui.removeCallbacks(stickRepeat);
                if (!d.isEmpty()) { input(d); ui.postDelayed(stickRepeat, 380); }
            }
        }
        return true;
    }

    @Override
    public void onBackPressed() {
        if (editor != null && editor.isOpen()) editor.input("back");
        else if (pause != null && pause.isOpen()) pause.input("back");
        else openPause();
    }

    /** Ends the game's process (the native game cannot be unloaded) and opens the launcher, which starts it again when play is set. */
    private void leaveGame(boolean play) {
        endForeground();
        PerfLog.saveSession(this);
        PerfLog.stop();
        online.stop();
        LauncherActivity.clearAutoStartMark(this);
        startActivity(new Intent(this, RestartActivity.class)
            .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            .putExtra(RestartActivity.EXTRA_PID, android.os.Process.myPid())
            .putExtra(LauncherActivity.EXTRA_PLAY, play)
            .putExtra(LauncherActivity.EXTRA_HOME, !play));
        ui.postDelayed(() -> android.os.Process.killProcess(android.os.Process.myPid()), 400);
    }

    /** SAIR DO JOGO: the game and the app close (the process ends: the native game cannot be unloaded). */
    private void quit() {
        endForeground();
        PerfLog.saveSession(this);
        PerfLog.stop();
        online.stop();
        LauncherActivity.clearAutoStartMark(this);
        finishAndRemoveTask();
        ui.postDelayed(() -> android.os.Process.killProcess(android.os.Process.myPid()), 300);
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (!hasFocus && pad != null) pad.releaseAll();
        if (hasFocus) hideSystemBars();
    }

    /** The status and navigation bars stay hidden (MIUI shows them again over SDL's surface otherwise); a swipe
     *  shows them for a moment. */
    private void hideSystemBars() {
        if (android.os.Build.VERSION.SDK_INT < 30) return;
        android.view.WindowInsetsController c = getWindow().getInsetsController();
        if (c == null) return;
        c.hide(android.view.WindowInsets.Type.systemBars());
        c.setSystemBarsBehavior(android.view.WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
    }

    @Override
    protected void onPause() {
        if (mLayout != null) mLayout.removeCallbacks(confirmAutoStart);
        endForeground();
        PerfLog.saveSession(this);
        if (pad != null) pad.releaseAll();
        stick = "";
        ui.removeCallbacks(stickRepeat);
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        ((InputManager) getSystemService(INPUT_SERVICE)).unregisterInputDeviceListener(this);
        ui.removeCallbacks(sampler);
        online.stop();
        icons.shutdownNow();
        super.onDestroy();
    }
}
