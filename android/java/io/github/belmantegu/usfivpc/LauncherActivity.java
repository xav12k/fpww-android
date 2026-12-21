package io.github.belmantegu.usfivpc;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.widget.FrameLayout;

import io.github.belmantegu.ds.android.DsDialog;
import io.github.belmantegu.ds.core.AutoStart;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.util.List;

/**
 * The home screen: the launcher in the game's own look (LauncherMenu, a native Canvas view: no WebView) full screen,
 * landscape and immersive, edge to edge. The game's pictures and fonts are made once from the player's game folder
 * (LauncherArt, into files/launcher_art: the list is MenuArt's) and decoded on a worker before the first screen
 * shows; until there is a game the title screen is drawn plain (a dark wall, the bundled fonts) with the import box.
 * LauncherHost does what the items mean. Keys: the D-pad, the left stick and the hat (repeated while held), A / B /
 * X, LB / RB, Start, Enter, Escape and Back go to the menu's input(); the button editor (EditorView) takes them
 * while it is open. Back on the title screen closes the app.
 * What it does not do: load anything from the network, or keep the pictures while the game runs (they are released
 * when JOGAR starts it).
 */
public class LauncherActivity extends Activity implements EditorView.Host {
    /** Set when the home screen is opened from the in-game menu (Home screen): stay here. */
    static final String EXTRA_HOME = "home";
    /** Starts the game as soon as the launcher is up (the game's restart). */
    static final String EXTRA_PLAY = "play";
    static final String LAUNCH_PREFS = "ds_launch", KEY_AUTOSTART_MARK = "autostart_pending";
    static final int PICK_FOLDER = 11, PICK_SAVES = 12, EXPORT_SAVES = 13, EXPORT_DIAG = 14, EXPORT_ACH = 15;
    /** the Station-Z cloud gate (CloudLink) before the game starts */
    static final int CLOUD = 16;
    /** CONQUISTAS, IMPORTAR PACOTE (AchPack) */
    static final int PICK_ACH_PACK = 17;
    private static final String TAG = "usfiv-launcher";

    GameFiles files;
    private LauncherHost host;
    private LauncherMenu menu;
    private MenuArt art;
    private EditorView editor;
    private boolean autoLaunching, started;
    private volatile boolean artBusy, artLoaded;
    private String stick = "";
    private final Handler ui = new Handler(Looper.getMainLooper());
    /** the art's jobs one after the other: decoding at start, then making it for a new folder */
    private final java.util.concurrent.ExecutorService artJobs = java.util.concurrent.Executors.newSingleThreadExecutor();
    private final Runnable stickRepeat = new Runnable() {
        @Override public void run() { if (!stick.isEmpty()) { key(stick); ui.postDelayed(this, 90); } }
    };

    static void clearAutoStartMark(Context c) {
        c.getSharedPreferences(LAUNCH_PREFS, MODE_PRIVATE).edit().remove(KEY_AUTOSTART_MARK).apply();
    }

    @Override
    protected void onCreate(Bundle b) {
        super.onCreate(b);
        files = new GameFiles(this);
        String devGame = getIntent().getStringExtra("game");                /* adb: --es game /sdcard/USFIV [--ez play true] */
        if (devGame != null && GameFiles.isGame(new File(devGame))) files.setGameDir(new File(devGame));

        // "Open game directly": a cold start from the icon goes straight into the game (AutoStart has the rules)
        SharedPreferences launch = getSharedPreferences(LAUNCH_PREFS, MODE_PRIVATE);
        boolean lastFailed = launch.getLong(KEY_AUTOSTART_MARK, 0) != 0;
        if (lastFailed) launch.edit().remove(KEY_AUTOSTART_MARK).commit();
        boolean homeAsked = getIntent().getBooleanExtra(EXTRA_HOME, false);
        boolean cold = b == null && Intent.ACTION_MAIN.equals(getIntent().getAction()) && !homeAsked && !getIntent().getBooleanExtra(EXTRA_PLAY, false);
        AutoStart.Decision decision = AutoStart.decide("true".equals(Settings.get(this, "autostart")), files.gameReady(), cold, homeAsked, lastFailed);
        if (decision == AutoStart.Decision.START || getIntent().getBooleanExtra(EXTRA_PLAY, false)) {
            autoLaunching = decision == AutoStart.Decision.START;
            View blank = new View(this);
            blank.setBackgroundColor(0xFF000000);
            setContentView(blank);
            if (autoLaunching) launch.edit().putLong(KEY_AUTOSTART_MARK, System.currentTimeMillis()).commit();
            startGame();
            return;
        }

        getWindow().setDecorFitsSystemWindows(false);                       /* edge to edge, under the camera cut-out too */
        getWindow().getAttributes().layoutInDisplayCutoutMode = android.view.WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS;
        art = new MenuArt(this);
        host = new LauncherHost(this);
        menu = new LauncherMenu(this, art, host);
        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(0xFF000000);
        root.addView(menu, new FrameLayout.LayoutParams(-1, -1));
        editor = new EditorView(this, this);
        editor.look(art, true);
        root.addView(editor, new FrameLayout.LayoutParams(-1, -1));
        setContentView(root);
        hideSystemBars(root);
        menu.requestFocus();
        final boolean toMenu = homeAsked;
        loadArt(() -> menu.start(toMenu));                                  /* black until the pictures are in */
        if (decision == AutoStart.Decision.HOME_AFTER_FAILURE) alert(Texts.get(this, "autostartFailed"));
    }

    void say(String text) { if (menu != null) menu.say(text); }

    /** The title's status line (from any thread). */
    void status(String text, boolean ok) { ui.post(() -> { if (menu != null) menu.status(text, ok); }); }

    void refresh() { if (menu != null) menu.refresh(); }

    void alert(String message) { ui.post(() -> DsDialog.with(this).message(message).button(Texts.get(this, "ok"), null).show()); }

    static byte[] readAll(InputStream in) throws IOException {
        try (InputStream i = in) {
            java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
            byte[] buf = new byte[16384];
            for (int n; (n = i.read(buf)) > 0; ) out.write(buf, 0, n);
            return out.toByteArray();
        }
    }

    // ---- The game's pictures and fonts ----

    File artDir() { return new File(getFilesDir(), "launcher_art"); }

    boolean artBusy() { return artBusy; }

    /** Decodes what files/launcher_art has for this game folder (on a worker), then then (main thread). */
    private void loadArt(Runnable then) {
        final File game = files.gameDir();
        final boolean ready = files.gameReady();
        artJobs.execute(() -> {
            if (ready && LauncherArt.current(game, artDir(), MenuArt.needs())) { art.load(this, artDir()); artLoaded = true; }
            ui.post(() -> { if (!isDestroyed()) { menu.artChanged(); then.run(); } });
        });
    }

    private boolean canRead() {
        return !files.outsideApp() || Build.VERSION.SDK_INT < Build.VERSION_CODES.R || Environment.isExternalStorageManager();
    }

    /** Makes the art when the game folder has none yet (or another folder's), on a worker; then decodes it. */
    void makeArt() {
        if (artBusy || menu == null || !files.gameReady() || !canRead()) return;
        artBusy = true;
        final File game = files.gameDir();
        artJobs.execute(() -> {
            try {
                LauncherArt.Needs n = MenuArt.needs();
                boolean made = !LauncherArt.current(game, artDir(), n);
                if (made) {
                    long[] last = {0};
                    List<String> gone = LauncherArt.make(game, artDir(), n, (done, total) -> {
                        long now = System.currentTimeMillis();
                        if (now - last[0] < 150 && done < total) return;
                        last[0] = now;
                        status(Texts.f(this, "artMaking", done, total), false);
                    });
                    if (!gone.isEmpty()) Log.w(TAG, "not in the game folder: " + gone);
                }
                if (made || !artLoaded) {
                    art.load(this, artDir());
                    artLoaded = true;
                    ui.post(() -> { if (!isDestroyed()) { menu.artChanged(); menu.titleState(); } });
                }
            } catch (Exception e) {
                Log.w(TAG, "launcher art", e);
                status(Texts.f(this, "artFailed", String.valueOf(e.getMessage())), false);
            } finally {
                artBusy = false;
            }
        });
    }

    // ---- Starting the game ----

    /** Why the game cannot start now (null: it can). */
    /**
     * A game folder was found, picked or unpacked: its SSFIV.exe must be the Steam build (else nothing is set and the
     * player is told why); then the player is told which copy it is, the lite one with what it lacks.
     */
    boolean gameChosen(File dir) {
        if (!GameFiles.exeSupported(dir)) { alert(Texts.get(this, "wrongExe") + "\n\n" + dir.getPath()); return false; }
        files.setGameDir(dir);
        switch (GameFiles.edition(dir)) {
            case "lite": alert(Texts.get(this, "editionLite")); break;
            case "noultra": alert(Texts.get(this, "editionNoUltra")); break;
            default: say(Texts.get(this, "editionFull")); break;
        }
        makeArt();
        refresh();
        return true;
    }

    String cannotPlay() {
        if (!files.gameReady()) return Texts.get(this, "locked");
        if (files.outsideApp() && !files.storageAllowed()) return Texts.get(this, "allowShort");
        if (!GameFiles.exeSupported(files.gameDir())) return Texts.get(this, "wrongExe");
        return null;
    }

    void startGame() {
        if (started || cannotPlay() != null) return;
        started = true;
        /* Station-Z cloud saves first (CloudLink): it answers at once when Station-Z is not installed or has no plan,
           and asks the player when the cloud's save differs, before the game reads its save. */
        try {
            startActivityForResult(br.com.stationz.cloud.StationCloudGate.intent(this), CLOUD);
        } catch (RuntimeException e) {
            Log.w(TAG, "cloud gate", e);
            launchGame();
        }
    }

    /**
     * Opens the game itself (after the cloud gate). First asks Station-Z, off the UI thread, whether the player is in
     * one of its online rooms (StationOnline: the app may check the catalog over the network): the game then gets the
     * room's addresses (Online.env) and finds the match without anyone typing an address.
     */
    private void launchGame() {
        new Thread(() -> {
            AchPack.autoInstall(this, files.gameDir(), files.saveDir());   /* the pack the game's zip brought */
            br.com.stationz.cloud.StationOnline.Room room = null;
            try {
                room = br.com.stationz.cloud.StationOnline.room(this);
            } catch (RuntimeException e) {
                Log.w(TAG, "station room", e);
            }
            final br.com.stationz.cloud.StationOnline.Room r = room;
            ui.post(() -> {
                Intent i = new Intent(this, GameActivity.class).putExtra(GameActivity.EXTRA_AUTOSTART, autoLaunching);
                if (r != null && !r.isForOtherGame(getPackageName())) Online.putRoom(i, r);
                startActivity(i);
                finish();                                                   /* the app icon then goes back to the game */
            });
        }, "station-room").start();
    }

    /** the game's pictures and fonts (the text dialog uses its fonts) */
    MenuArt art() { return art; }

    // ---- The touch layout editor (Controls, Button positions) ----

    void openEditor() { if (editor != null) editor.open(); }

    @Override public void onEditorClosed(boolean saved) {
        if (saved) say(Texts.get(this, "layoutSaved"));
        menu.requestFocus();
    }

    // ---- Controllers and keyboards: into the menu's input() ----

    /** The menu's name for a key, or null for one it does not use. */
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
            case KeyEvent.KEYCODE_BUTTON_START: return "start";
            default: return null;
        }
    }

    private void key(String name) { if (menu != null) menu.input(name); }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        int code = e.getKeyCode();
        if (menu == null || code == KeyEvent.KEYCODE_VOLUME_UP || code == KeyEvent.KEYCODE_VOLUME_DOWN) return super.dispatchKeyEvent(e);
        if (editor.isOpen()) {
            if (e.getAction() == KeyEvent.ACTION_DOWN && e.getRepeatCount() == 0) editor.onKey(code);
            return true;
        }
        String name = keyName(code);
        if (name == null) return super.dispatchKeyEvent(e);
        boolean move = name.equals("up") || name.equals("down") || name.equals("left") || name.equals("right");
        if (e.getAction() == KeyEvent.ACTION_DOWN && (e.getRepeatCount() == 0 || move)) key(name);
        return true;
    }

    /** The left stick and the hat as the D-pad: once, then again after 380 ms and every 90 ms while held. */
    @Override
    public boolean dispatchGenericMotionEvent(MotionEvent e) {
        if (menu == null || (e.getSource() & InputDevice.SOURCE_JOYSTICK) == 0 || e.getAction() != MotionEvent.ACTION_MOVE)
            return super.dispatchGenericMotionEvent(e);
        if (editor.isOpen()) return super.dispatchGenericMotionEvent(e);
        float y = e.getAxisValue(MotionEvent.AXIS_Y), hy = e.getAxisValue(MotionEvent.AXIS_HAT_Y);
        float x = e.getAxisValue(MotionEvent.AXIS_X), hx = e.getAxisValue(MotionEvent.AXIS_HAT_X);
        String d = y < -.6f || hy < -.5f ? "up" : y > .6f || hy > .5f ? "down" : x < -.6f || hx < -.5f ? "left" : x > .6f || hx > .5f ? "right" : "";
        if (!d.equals(stick)) {
            stick = d;
            ui.removeCallbacks(stickRepeat);
            if (!d.isEmpty()) { key(d); ui.postDelayed(stickRepeat, 380); }
        }
        return true;
    }

    // ---- The window ----

    private void hideSystemBars(View root) {
        WindowInsetsController c = root.getWindowInsetsController();
        if (c != null) {
            c.hide(WindowInsets.Type.systemBars());
            c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus && getWindow().getDecorView() != null) hideSystemBars(getWindow().getDecorView());
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (menu == null) return;
        menu.refresh();
        if (!host.importFromObbIfPresent()) makeArt();                      /* the permission may have just been granted */
    }

    @Override
    protected void onPause() {
        stick = "";
        ui.removeCallbacks(stickRepeat);
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        artJobs.shutdownNow();
        if (art != null) art.release();                                     /* the view is gone: the game gets the memory */
        super.onDestroy();
    }

    // ---- What the system pickers return ----

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == CLOUD) {
            boolean restored = data != null && data.getBooleanExtra(br.com.stationz.cloud.StationCloudGate.EXTRA_RESTORED, false);
            if (restored) CloudLink.mergeAfterRestore(this, files.saveDir());
            launchGame();
            return;
        }
        Uri uri = result == RESULT_OK && data != null ? data.getData() : null;
        if (request == PICK_FOLDER) {
            if (uri != null) {
                File dir = GameFiles.treeToPath(uri);                       /* read where it is: no copy of 16 GB */
                if (GameFiles.isGame(dir)) gameChosen(dir);
                else { say(Texts.get(this, "notGameShort")); alert(Texts.get(this, "notGame") + "\n\n" + dir.getPath()); }
            }
            refresh();
            return;
        }
        if (uri != null) host.picked(request, uri);
    }
}
