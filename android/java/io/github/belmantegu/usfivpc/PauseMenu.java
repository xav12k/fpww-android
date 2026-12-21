package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.RectF;
import android.os.SystemClock;
import android.view.Choreographer;
import android.view.HapticFeedbackConstants;
import android.view.MotionEvent;
import android.view.View;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import static io.github.belmantegu.usfivpc.MenuAnim.EASE_OUT;
import static io.github.belmantegu.usfivpc.MenuAnim.F;
import static io.github.belmantegu.usfivpc.MenuAnim.LINEAR;

/**
 * The in-game pause, as the approved docs/mockups/pause-game.html: over the game's last frame, blurred and darkened
 * (FrameShot), the brush word of the mode being played, the list CONTINUAR, CONFIGURAÇÕES, CONTROLES, POSIÇÃO DOS
 * BOTÕES, REINICIAR PARA APLICAR (only after a restart-only change), TELA INICIAL, SAIR DO JOGO, the ULTRA badge;
 * CONFIGURAÇÕES leads to the settings that apply in the game (MenuPages.IN_GAME: graphics, game, controls, online;
 * restart-only rows marked ↻, with the REINICIAR badge once changed), POSIÇÃO DOS BOTÕES to the editor over a softly
 * blurred frame (EditorView, which the Host shows). Leaving the game (home screen, restart, quit) asks first, then
 * fades to the game's "now loading". The transitions are pause-game-ui.js's (frames of the game at 60 fps).
 * It draws with the launcher's own pieces (MenuParts, MenuStyle, MenuArt: PauseScreens places them).
 * Input: key() names as the launcher's (up down left right ok back def prev next start menu), touch (an item: select,
 * then confirm; a value's arrows; the hints; the tabs; the dark left of the list closes it). Frames are drawn only
 * while something moves.
 * What it does not do: hold or release the game, or start the editor or leave (the Host: GameActivity).
 */
final class PauseMenu extends View implements MenuParts.Owner, MenuParts.Marks {
    interface Host {
        /** the pause is closing: the game may run again (the fade-out is still drawing over it) */
        void resumeGame();
        /** the button editor over the soft frame (editDone() when it closes) */
        void openEditor();
        /** home, restart or quit, once the "now loading" is up */
        void leave(String kind);
        /** a value changed: what applies at once does (the pad, the counter) */
        void changed(String key);
        /** a text row (the online name, the other player's address): the dialog */
        void askText(String key);
        /** the controls' positions back to the start */
        void resetPositions();
        /** the touch pad drawn into c as it is now (the controls page shows it under the pause); false: none */
        boolean drawPad(Canvas c);
        /** the info rows' values (netip) */
        Map<String, String> info();
        /** the value a restart-only setting had when this game started */
        String started(String key);
    }

    static final int GAME = 0, PAUSE = 1, OPTS = 2, PAGE = 3, EDIT = 4, LEAVE = 5;

    final Host host;
    final FrameShot frame = new FrameShot();
    private final PauseScreens screens;
    final long born = SystemClock.uptimeMillis();

    int screen = GAME, z, o, r;
    String page = "gfx", mode = "versus", ask, leaving;
    /** where B goes from a page (the options list, or the pause for CONTROLES) and where the editor goes back to */
    private int pageBack = OPTS, editFrom = PAUSE;
    private boolean busy;
    long introT, topInT, pageInT, askT, msgT;
    /** what the top part's intro is: the pause opening (brush scales in) or a list coming back (brush brightens) */
    boolean introOpen;
    final LauncherMenu.Tween openA = new LauncherMenu.Tween(), blurA = new LauncherMenu.Tween(), softA = new LauncherMenu.Tween(),
            darkA = new LauncherMenu.Tween(), topA = new LauncherMenu.Tween(), pageA = new LauncherMenu.Tween(),
            descA = new LauncherMenu.Tween(), hintsA = new LauncherMenu.Tween(), fade = new LauncherMenu.Tween();
    final LauncherMenu.Brush pauseBrush = new LauncherMenu.Brush(), optsBrush = new LauncherMenu.Brush();
    String msg;
    Map<String, String> info = new HashMap<>();
    private long animUntil;

    PauseMenu(Context c, MenuArt art, Host host) {
        super(c);
        this.host = host;
        screens = new PauseScreens(this, new MenuStyle(art));
        setVisibility(GONE);
        fade.a = fade.b = 0;
        softA.a = softA.b = 0;
    }

    boolean isOpen() { return screen != GAME; }
    boolean editing() { return screen == EDIT; }

    // ---- what the list holds ----

    /** pause-game.js's pauseItems(): REINICIAR PARA APLICAR only after a restart-only change */
    List<String> items() {
        List<String> it = new ArrayList<>();
        it.add("resume"); it.add("poptions"); it.add("pctl"); it.add("pedit");
        if (restartNeeded()) it.add("prestart");
        it.add("phome"); it.add("pquit");
        return it;
    }

    @Override public boolean restartOnly(MenuPages.Row row) { return MenuPages.RESTART.contains(row.key); }

    @Override public boolean changed(MenuPages.Row row) {
        String s = host.started(row.key);
        return restartOnly(row) && s != null && !s.equals(Settings.get(getContext(), row.key));
    }

    boolean restartNeeded() {
        for (String p : MenuPages.IN_GAME) for (MenuPages.Row row : MenuPages.rows(p, true)) if (changed(row)) return true;
        return false;
    }

    List<MenuPages.Row> rows() { return MenuPages.rows(page, true); }
    MenuPages.Row row() { List<MenuPages.Row> rs = rows(); return rs.get(Math.min(r, rs.size() - 1)); }

    // ---- timing (as LauncherMenu) ----

    private void later(float frames, Runnable run) { postDelayed(run, Math.round(frames * F)); }
    private void until(float frames) { animUntil = Math.max(animUntil, SystemClock.uptimeMillis() + Math.round(frames * F)); post(); }
    private void tween(LauncherMenu.Tween w, float a, float b, float delay, float dur, float[] ease) {
        w.a = a; w.b = b; w.t0 = SystemClock.uptimeMillis(); w.delay = delay; w.dur = dur; w.ease = ease;
        until(delay + dur);
    }
    private static void set(LauncherMenu.Tween w, float v) { w.a = w.b = v; }
    private void done(float frames) { later(frames, () -> busy = false); }

    // ---- moving between screens (pause-game-ui.js, go()) ----

    /** The pause opens over the frame FrameShot took (the Host captured it first). */
    void open() {
        if (screen != GAME) return;
        MenuText.reset();
        info = host.info();
        z = 0;
        busy = true;
        setVisibility(VISIBLE);
        bringToFront();
        requestFocus();
        screen = PAUSE;
        pauseIn();
        done(14);
    }

    /** pauseIn(): the fight blurs and darkens, the list comes in, the brush word scales in, the badge slides in */
    private void pauseIn() {
        long now = SystemClock.uptimeMillis();
        introT = topInT = now;
        introOpen = true;
        set(openA, 1); set(topA, 1); set(pageA, 1);
        pauseBrush.reset(); optsBrush.reset();
        tween(blurA, blurA.at(now), 1, 0, 12, EASE_OUT);
        tween(softA, softA.at(now), 0, 0, 10, EASE_OUT);
        tween(darkA, 0, 1, 0, 10, EASE_OUT);
        tween(descA, 0, 1, 8, 8, EASE_OUT);
        tween(hintsA, 0, 1, 4, 8, EASE_OUT);
        pageInT = now;
        until(16);
    }

    private void pauseOut() {
        tween(blurA, blurA.at(SystemClock.uptimeMillis()), 0, 0, 10, EASE_OUT);
        tween(openA, 1, 0, 0, 10, MenuAnim.EASE_IN_OUT);
    }

    private void topOut() {
        tween(topA, 1, 0, 0, 10, EASE_OUT);
        tween(descA, 1, 0, 0, 8, EASE_OUT);
        tween(hintsA, 1, 0, 0, 8, EASE_OUT);
    }

    private void topIn() {
        topInT = SystemClock.uptimeMillis();
        introOpen = false;
        set(topA, 1);
        tween(descA, 0, 1, 8, 8, EASE_OUT);
        tween(hintsA, 0, 1, 4, 8, EASE_OUT);
        until(16);
    }

    private void pageOut() { tween(pageA, 1, 0, 0, 10, EASE_OUT); tween(descA, 1, 0, 0, 8, EASE_OUT); tween(hintsA, 1, 0, 0, 8, EASE_OUT); }

    private void pageIn() {
        pageInT = SystemClock.uptimeMillis();
        set(pageA, 1);
        tween(descA, 0, 1, 8, 8, EASE_OUT);
        tween(hintsA, 0, 1, 4, 8, EASE_OUT);
        until(16);
    }

    void go(int to, String arg) {
        if (busy) return;
        busy = true;
        int from = screen;
        if (to == GAME) {                                         /* everything fades out, the fight sharpens */
            pauseOut();
            host.resumeGame();
            later(10, () -> { screen = GAME; busy = false; frame.forget(); setVisibility(GONE); host.changed("closed"); });
        } else if (to == EDIT) {
            editFrom = from;
            pauseOut();
            tween(softA, 0, 1, 0, 10, EASE_OUT);
            later(10, () -> { screen = EDIT; busy = false; host.openEditor(); });
        } else if (to == PAGE) {
            if (from == PAGE) pageOut(); else topOut();
            later(10, () -> {
                page = arg; r = 0; info = host.info(); screen = PAGE;
                pageIn(); done(14);
            });
        } else {                                                  /* pause <-> opts, a page -> opts / pause */
            if (from == PAGE) pageOut(); else topOut();
            later(10, () -> {
                screen = to;
                topIn(); done(14);
            });
        }
        invalidate();
    }

    /** The editor closed: back to where it was opened from, the pause coming in again. */
    void editDone(boolean saved) {
        screen = editFrom;
        busy = true;
        pauseIn();
        if (screen == PAGE) pageIn();
        if (saved) say(MenuText.get(getContext(), "saved"));
        done(14);
        invalidate();
    }

    /** A message in a capsule at the centre for 1.6 s. */
    void say(String text) { msg = text; msgT = SystemClock.uptimeMillis(); until(6); postDelayed(this::invalidate, 1650); }

    /** leaving the game asks first (the fight is lost): A yes, B no */
    private void askLeave(String kind) { ask = kind; askT = SystemClock.uptimeMillis(); msg = null; until(6); }

    private void answer(boolean yes) {
        String kind = ask;
        ask = null;
        invalidate();
        if (!yes) return;
        busy = true;
        leaving = kind;
        tween(fade, 0, 1, 0, 20, LINEAR);                        /* to black, the "now loading", then away */
        later(20, () -> { screen = LEAVE; tween(fade, 1, 0, 0, 15, LINEAR); });
        later(50, () -> host.leave(kind));
    }

    // ---- input (pause-game-ui.js, input()) ----

    private void confirm() {
        String k = items().get(Math.min(z, items().size() - 1));
        switch (k) {
            case "resume": go(GAME, null); break;
            case "poptions": go(OPTS, null); break;
            case "pctl": pageBack = PAUSE; o = 2; go(PAGE, "ctl"); break;
            case "pedit": go(EDIT, null); break;
            case "prestart": askLeave("restart"); break;
            case "phome": askLeave("home"); break;
            default: askLeave("quit"); break;
        }
    }

    void selectZ(int i) { if (i != z) { pauseBrush.move(z); z = i; until(10); } }
    void selectO(int i) { if (i != o) { optsBrush.move(o); o = i; until(10); } }

    void tapItem(int i) { if (z == i) confirm(); else selectZ(i); }
    void tapOpt(int i) { if (o == i) { pageBack = OPTS; go(PAGE, MenuPages.IN_GAME[o]); } else selectO(i); }
    void tapRow(int i) { if (r == i) action(); else { r = i; invalidate(); } }
    void tapArrow(int i, int d) { r = i; step(d); }
    void tapTab(String id) {
        if (busy || id.equals(page)) return;
        for (int i = 0; i < MenuPages.IN_GAME.length; i++) if (MenuPages.IN_GAME[i].equals(id)) o = i;
        go(PAGE, id);
    }
    /** a tap on the pause's dark ground (#z-dark), not on an item or a hint: back to the fight */
    void tapOutside() { if (screen == PAUSE && ask == null && !busy) go(GAME, null); }

    private void step(int d) {
        MenuPages.Row x = row();
        if (MenuPages.step(getContext(), x, d)) applied(x.key);
        invalidate();
    }

    private void applied(String key) {
        if (key.equals("lang")) MenuText.reset();
        if (key.equals("haptics") && "true".equals(Settings.get(getContext(), "haptics"))) performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
        host.changed(key);
    }

    private void action() {
        MenuPages.Row x = row();
        switch (x.type) {
            case TOGGLE: step("true".equals(Settings.get(getContext(), x.key)) ? -1 : 1); break;
            case CHOICE: case RANGE: step(1); break;
            case TEXT: host.askText(x.key); break;
            case ACTION:
                if (x.key.equals("edit")) go(EDIT, null);
                else if (x.key.equals("reset")) { host.resetPositions(); say(MenuText.get(getContext(), "resetdone")); }
                break;
            default: break;
        }
        invalidate();
    }

    /** A text row was written (the dialog closed with OK). */
    void textChanged(String key) { info = host.info(); applied(key); invalidate(); }

    private void defaults() {
        MenuPages.defaults(getContext(), page);
        MenuText.reset();
        host.changed("defaults");
        say(MenuText.get(getContext(), "defaults"));
    }

    /** k: up down left right ok back def prev next start menu (a pad, a keyboard, a tapped hint) */
    @Override
    public void input(String k) {
        if (busy) return;
        if (ask != null) { if (k.equals("ok")) answer(true); else if (k.equals("back") || k.equals("start") || k.equals("menu")) answer(false); return; }
        if (screen == GAME || screen == EDIT || screen == LEAVE) return;
        if (k.equals("start") || k.equals("menu")) { go(GAME, null); return; }
        boolean up = k.equals("up"), down = k.equals("down");
        switch (screen) {
            case PAUSE: {
                int n = items().size();
                if (up || down) selectZ((z + (up ? -1 : 1) + n) % n);
                else if (k.equals("ok")) confirm();
                else if (k.equals("back")) go(GAME, null);
                break;
            }
            case OPTS: {
                int n = MenuPages.IN_GAME.length;
                if (up || down) selectO((o + (up ? -1 : 1) + n) % n);
                else if (k.equals("ok")) { pageBack = OPTS; go(PAGE, MenuPages.IN_GAME[o]); }
                else if (k.equals("back")) go(PAUSE, null);
                break;
            }
            case PAGE: {
                int n = rows().size();
                if (up || down) r = (r + (up ? -1 : 1) + n) % n;
                else if (k.equals("left") || k.equals("right")) step(k.equals("left") ? -1 : 1);
                else if (k.equals("ok")) action();
                else if (k.equals("def")) defaults();
                else if (k.equals("prev") || k.equals("next")) {
                    int i = 0;
                    for (int j = 0; j < MenuPages.IN_GAME.length; j++) if (MenuPages.IN_GAME[j].equals(page)) i = j;
                    o = (i + (k.equals("prev") ? -1 : 1) + MenuPages.IN_GAME.length) % MenuPages.IN_GAME.length;
                    go(PAGE, MenuPages.IN_GAME[o]);
                } else if (k.equals("back")) go(pageBack, null);
                break;
            }
            default: break;
        }
        invalidate();
    }

    /** the hint bar of the screen shown */
    String[][] hints() {
        Context c = getContext();
        if (screen == PAUSE) return new String[][] {{"ok", MenuText.get(c, "h_ok")}, {"back", MenuText.get(c, "h_resume")}};
        if (screen == OPTS) return new String[][] {{"ok", MenuText.get(c, "h_ok")}, {"back", MenuText.get(c, "h_back")}};
        MenuPages.Type t = row().type;
        boolean act = t == MenuPages.Type.ACTION || t == MenuPages.Type.TEXT;
        return new String[][] {{act ? "ok" : "change", MenuText.get(c, act ? "h_ok" : "h_change")}, {"back", MenuText.get(c, "h_back")}, {"def", MenuText.get(c, "h_def")}};
    }

    // ---- drawing: the stage (1080 high, W wide) scaled to the view; hit areas collected while drawing ----

    private final List<RectF> hitBox = new ArrayList<>();
    private final List<Runnable> hitDo = new ArrayList<>();
    private float scale = 1, ox, oy;

    @Override public void hit(float x0, float y0, float x1, float y1, Runnable run) { hitBox.add(new RectF(x0, y0, x1, y1)); hitDo.add(run); }

    @Override
    protected void onDraw(Canvas c) {
        long now = SystemClock.uptimeMillis();
        float vw = getWidth(), vh = getHeight();
        float s = vh / 1080, W = vw / s;
        if (W < 1920) { s = vw / 1920; W = 1920; }                /* narrower than 16:9: the stage centred, the fight all over */
        scale = s; ox = (vw - W * s) / 2; oy = (vh - 1080 * s) / 2;
        hitBox.clear(); hitDo.clear();
        screens.draw(c, now, vw, vh, s, ox, oy, W);
        lastFrame = now;
        if (now < animUntil || (msg != null && now - msgT < 400) || (ask != null && now - askT < 200)) post();
        else if (screen == LEAVE) post();                         /* the loading dot pulses */
    }

    // ---- frames: only while something moves, 60 a second at most ----

    private long lastFrame;
    private boolean posted;
    private final Choreographer.FrameCallback tick = new Choreographer.FrameCallback() {
        @Override public void doFrame(long nanos) {
            posted = false;
            if (SystemClock.uptimeMillis() - lastFrame >= 15) invalidate(); else post();
        }
    };
    private void post() { if (!posted && isAttachedToWindow()) { posted = true; Choreographer.getInstance().postFrameCallback(tick); } }

    @Override
    protected void onDetachedFromWindow() { Choreographer.getInstance().removeFrameCallback(tick); posted = false; super.onDetachedFromWindow(); }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (screen == GAME || screen == EDIT) return false;
        if (e.getActionMasked() != MotionEvent.ACTION_UP) return true;
        float x = (e.getX() - ox) / scale, y = (e.getY() - oy) / scale;
        if (busy) return true;
        for (int i = hitBox.size() - 1; i >= 0; i--) if (hitBox.get(i).contains(x, y)) { hitDo.get(i).run(); invalidate(); return true; }
        if (ask == null && screen == PAUSE) tapOutside();          /* #z-dark: anywhere but an item or a hint */
        invalidate();
        return true;
    }
}
