package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.RectF;
import android.os.SystemClock;
import android.view.Choreographer;
import android.view.MotionEvent;
import android.view.View;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

import static io.github.belmantegu.usfivpc.MenuAnim.EASE;
import static io.github.belmantegu.usfivpc.MenuAnim.EASE_IN_OUT;
import static io.github.belmantegu.usfivpc.MenuAnim.EASE_OUT;
import static io.github.belmantegu.usfivpc.MenuAnim.F;
import static io.github.belmantegu.usfivpc.MenuAnim.LINEAR;

/**
 * The home screen: the launcher in the game's own look (docs/mockups/launcher-game.html, approved), drawn natively
 * on a Canvas (hardware accelerated) the way the Rayman Origins port's GameMenu is: the title screen with the ULTRA
 * logo (APERTE START, or the import box while there is no game), the main menu (JOGAR, CONFIGURAÇÕES, CONQUISTAS,
 * ESTATÍSTICAS, ARQUIVOS DO JOGO, SOBRE, SAIR), Options and its pages, the pages of the main menu and the game's
 * "now loading"; MenuScreens draws them, MenuArt holds the game's pieces, the Host does what the items mean.
 * Moving between screens plays launcher-game-ui.js's transitions (fade to black, the city, Ryu sliding in, the
 * strokes, the list; menu <-> options through black; options -> a page: the wall pans, the rows come in).
 * Input: a pad or keyboard through key() (up down left right ok back def prev next start), touch (an item: select,
 * then confirm; a value's arrows; the hints; the tabs). Frames are drawn only while something moves, at most 60 a
 * second (30 for the title's slow wall and blinking).
 * What it does not do: read files or start anything itself (the Host), or draw while the game runs (release()).
 */
final class LauncherMenu extends View implements MenuParts.Owner {
    interface Host {
        boolean gameReady();
        boolean artBusy();
        /** the system's folder picker (access to all files first) */
        void pickFolder();
        /** why JOGAR cannot start now (null: it can) */
        String cannotPlay();
        void play();
        void quit();
        /** an action row (edit, reset, backup, restore, diag, a_export, the a_t* tests, f_again) or a text row (netname, netpeer) */
        void action(String key);
        /** the info rows' values (version, savedir, a_count, s_time, f_dir, ...) */
        Map<String, String> info();
    }

    static final int BOOT = 0, TITLE = 1, MENU = 2, OPTS = 3, PAGE = 4, LOAD = 5;
    static final int MENU_N = MenuPages.MENU.length;

    /** a number moving from a to b (fill both) */
    static final class Tween {
        float a = 1, b = 1, delay, dur = 1;
        long t0;
        float[] ease = EASE_OUT;
        float at(long now) { return MenuAnim.mix(a, b, MenuAnim.p(now, t0, delay, dur, ease)); }
    }

    /** a list's red brush: the selected item's grows in, the one left fades out (CSS transitions .12 s / .16 s) */
    static final class Brush {
        int prev = -1;
        long t;
        float on(int i, int sel, long now) {
            float q = Math.min(1, (now - t) / 120f);
            q = MenuAnim.bezier(EASE, q);
            return i == sel ? q : i == prev ? 1 - q : 0;
        }
        float grow(int i, int sel, long now) {
            float q = MenuAnim.bezier(EASE_OUT, Math.min(1, (now - t) / 160f));
            return i == sel ? q : 1 - q;
        }
        void move(int from) { prev = from; t = SystemClock.uptimeMillis(); }
        void reset() { prev = -1; t = 0; }
    }

    final Host host;
    final MenuArt art;
    private final MenuScreens screens;
    final long born = SystemClock.uptimeMillis();

    int screen = BOOT, m, o, r;
    String page = "gfx";
    private boolean busy;
    long introT, topInT, pageInT;
    final Tween fade = new Tween(), topA = new Tween(), pageA = new Tween(), descA = new Tween(), hintsA = new Tween();
    final Brush menuBrush = new Brush(), optsBrush = new Brush();
    private final float[] wallFrom = {0, 0, 1}, wallTo = {0, 0, 1};
    private long wallT;
    private float wallDur = 1;
    private float[] wallEase = EASE_OUT;
    /* the mock-up's pan, translate(-140px, -60px) scale(1.06), would show the right edge of the wall's part of its
       texture (option_bg_0 is an atlas: the wall is its left 1280 x 960); the same move zoomed from the top right
       corner keeps the wall over the whole screen (as translate x, y and scale about the wall's centre) */
    private static final float[] PANNED = {384 * -.08f, 528 * .08f - 60, 1.08f}, NONE = {0, 0, 1}, OPTS_IN = {384 * -.04f, 528 * .04f - 30, 1.04f};
    private long animUntil;
    String status = "", statusSub, msg;
    /** whether there is a game: the folder is listed only when it may have changed (it can sit on a slow card) */
    boolean ready, statusOk;
    long msgT;
    Map<String, String> info = new HashMap<>();

    LauncherMenu(Context c, MenuArt art, Host host) {
        super(c);
        this.art = art;
        this.host = host;
        screens = new MenuScreens(this, new MenuStyle(art));
        setFocusable(true);
        fade.a = fade.b = 1;
    }

    // ---- moving between screens (launcher-game-ui.js, go()) ----

    /** The first screen, once the art is loaded: the title, or the main menu when coming back from the game. */
    void start(boolean toMenu) {
        titleState();
        go(toMenu && host.gameReady() ? MENU : TITLE, null);
    }

    private void later(float frames, Runnable r) { postDelayed(r, Math.round(frames * F)); }
    private void until(float frames) { animUntil = Math.max(animUntil, SystemClock.uptimeMillis() + Math.round(frames * F)); wake(); }
    private void tween(Tween w, float a, float b, float delay, float dur, float[] ease) {
        w.a = a; w.b = b; w.t0 = SystemClock.uptimeMillis(); w.delay = delay; w.dur = dur; w.ease = ease;
        until(delay + dur);
    }
    private void pan(float[] to, float dur, float[] ease) {
        float[] now = wall(SystemClock.uptimeMillis());
        System.arraycopy(now, 0, wallFrom, 0, 3);
        System.arraycopy(to, 0, wallTo, 0, 3);
        wallT = SystemClock.uptimeMillis(); wallDur = dur; wallEase = ease;
        until(dur);
    }
    /** the options wall: translate x, y and scale now */
    float[] wall(long now) {
        float q = MenuAnim.p(now, wallT, 0, wallDur, wallEase);
        return new float[] {MenuAnim.mix(wallFrom[0], wallTo[0], q), MenuAnim.mix(wallFrom[1], wallTo[1], q), MenuAnim.mix(wallFrom[2], wallTo[2], q)};
    }
    private void wallAt(float[] s) { System.arraycopy(s, 0, wallFrom, 0, 3); System.arraycopy(s, 0, wallTo, 0, 3); }

    private void done(float frames) { later(frames, () -> busy = false); }

    void go(int to, String arg) {
        if (busy) return;
        busy = true;
        int from = screen;
        long now = SystemClock.uptimeMillis();
        if (from == OPTS && to == PAGE) {                         /* the wall pans, the list goes, the rows come in */
            page = arg; r = 0; info = host.info();
            pan(PANNED, 24, EASE_IN_OUT);
            tween(topA, 1, 0, 0, 12, EASE_OUT);
            tween(descA, 1, 0, 0, 8, EASE_OUT);
            tween(hintsA, 1, 0, 0, 8, EASE_OUT);
            later(12, () -> { screen = PAGE; pageIn(); done(14); });
        } else if (from == PAGE && to == PAGE) {                  /* LB / RB: one page out, the next in */
            pageOut();
            later(10, () -> { page = arg; r = 0; info = host.info(); pageIn(); done(14); });
        } else if (from == PAGE && to == OPTS) {
            pageOut();
            later(10, () -> { screen = OPTS; pan(NONE, 20, EASE_OUT); optsIntro(false); done(18); });
        } else {                                                  /* through black */
            Runnable enter = () -> enter(to, arg);
            if (from != BOOT) {
                tween(fade, 0, 1, 0, from == TITLE ? 25 : 20, LINEAR);
                later((from == TITLE ? 25 : 20) + (from == TITLE ? 14 : 4), enter);
            } else { fade.a = fade.b = 1; enter.run(); }
        }
        invalidate();
    }

    private void enter(int to, String arg) {
        screen = to;
        introT = SystemClock.uptimeMillis();
        switch (to) {
            case TITLE: titleState(); tween(fade, 1, 0, 0, 30, LINEAR); done(30); break;
            case MENU:
                menuBrush.reset();
                tween(descA, 0, 1, 54, 8, EASE_OUT); tween(hintsA, 0, 1, 50, 8, EASE_OUT);
                tween(fade, 1, 0, 0, 25, LINEAR); until(62); done(62);
                break;
            case OPTS: optsBrush.reset(); wallAt(NONE); optsIntro(true); done(18); break;
            case PAGE:
                page = arg; r = 0; info = host.info();
                wallAt(PANNED); tween(fade, 1, 0, 0, 15, LINEAR); pageIn(); done(14);
                break;
            case LOAD:                                            /* the game's "now loading", then the game */
                tween(fade, 1, 0, 0, 15, LINEAR);
                later(30, () -> { busy = false; host.play(); });
                return;
            default: break;
        }
    }

    private void optsIntro(boolean fromBlack) {
        topInT = SystemClock.uptimeMillis();
        topA.a = topA.b = 1;
        if (fromBlack) { wallAt(OPTS_IN); pan(NONE, 20, EASE_OUT); }
        tween(descA, 0, 1, 10, 8, EASE_OUT);
        tween(hintsA, 0, 1, 6, 8, EASE_OUT);
        if (fromBlack) tween(fade, 1, 0, 0, 15, LINEAR);
        until(18);
    }

    private void pageIn() {
        pageInT = SystemClock.uptimeMillis();
        pageA.a = pageA.b = 1;
        tween(descA, 0, 1, 8, 8, EASE_OUT);
        tween(hintsA, 0, 1, 4, 8, EASE_OUT);
        until(14);
    }

    private void pageOut() {
        tween(pageA, 1, 0, 0, 10, EASE_OUT);
        tween(descA, 1, 0, 0, 8, EASE_OUT);
        tween(hintsA, 1, 0, 0, 8, EASE_OUT);
    }

    // ---- what the host tells ----

    /**
     * The title's status from the game folder. A ready game shows nothing under the logo (the owner's choice: the title
     * screen stays clean, like the game's own); only a folder without the Ultra DLC keeps its capsule, as a warning.
     */
    void titleState() {
        ready = host.gameReady();
        statusSub = null;
        status = "";
        statusOk = false;
        if (ready) {
            Map<String, String> i = host.info();
            if (!"true".equals(i.get("ultra"))) {
                status = MenuText.get(getContext(), "noultra");
                statusSub = i.get("name");
                statusOk = true;
            }
        }
        invalidate();
    }

    /** A line under the logo (making the pictures, an error); the folder's state comes back with titleState(). */
    void status(String text, boolean ok) { status = text; statusOk = ok; statusSub = null; invalidate(); }

    /** A message in a capsule at the centre for 1.6 s. */
    void say(String text) { msg = text; msgT = SystemClock.uptimeMillis(); until(6); postDelayed(this::invalidate, 1650); }

    /** The values of the info rows again (after a backup, a new folder, coming back to the app). */
    void refresh() { MenuText.reset(); info = host.info(); titleState(); }

    /** New pictures were decoded (MenuArt.load). */
    void artChanged() { screens.reset(); invalidate(); }

    // ---- input ----

    void selectMenu(int i) { if (i != m) { menuBrush.move(m); m = i; until(10); } }
    void selectOpt(int i) { if (i != o) { optsBrush.move(o); o = i; until(10); } }

    void confirmMenu() {
        String k = MenuPages.MENU[m][0];
        switch (k) {
            case "m_play": {
                String why = host.cannotPlay();
                if (why != null) say(why); else go(LOAD, null);
                break;
            }
            case "m_opts": go(OPTS, null); break;
            case "m_quit": say(MenuText.get(getContext(), "quit")); postDelayed(host::quit, 900); break;
            default: go(PAGE, k.equals("m_ach") ? "ach" : k.equals("m_stats") ? "stats" : k.equals("m_files") ? "files" : "about");
        }
    }

    private MenuPages.Row row() { List<MenuPages.Row> rows = MenuPages.PAGES.get(page).rows; return rows.get(Math.min(r, rows.size() - 1)); }

    private void action() {
        MenuPages.Row x = row();
        switch (x.type) {
            case TOGGLE: MenuPages.step(getContext(), x, "true".equals(Settings.get(getContext(), x.key)) ? -1 : 1); break;
            case CHOICE: case RANGE: MenuPages.step(getContext(), x, 1); break;
            case ACTION: case TEXT: host.action(x.key); break;
            default: break;
        }
        MenuText.reset();
        invalidate();
    }

    void tapRow(int i) { if (r == i) action(); else { r = i; invalidate(); } }
    void tapArrow(int i, int d) { r = i; MenuPages.step(getContext(), row(), d); MenuText.reset(); invalidate(); }
    void tapTab(String id) { if (!busy && !id.equals(page)) { for (int i = 0; i < MenuPages.OPT.length; i++) if (MenuPages.OPT[i].equals(id)) o = i; go(PAGE, id); } }

    /** the hint bar of the options screen and its pages */
    String[][] pageHints() {
        Context c = getContext();
        if (screen == OPTS) return new String[][] {{"ok", MenuText.get(c, "h_ok")}, {"back", MenuText.get(c, "h_back")}};
        boolean act = row().type == MenuPages.Type.ACTION || row().type == MenuPages.Type.TEXT;
        return new String[][] {{act ? "ok" : "change", MenuText.get(c, act ? "h_ok" : "h_change")}, {"back", MenuText.get(c, "h_back")}, {"def", MenuText.get(c, "h_def")}};
    }

    /** k: up down left right ok back def prev next start (a pad, a keyboard, a tapped hint) */
    @Override public void input(String k) {
        if (busy) return;
        switch (screen) {
            case TITLE:
                if (k.equals("back")) { host.quit(); return; }
                if (!k.equals("ok") && !k.equals("start")) return;
                if (!host.gameReady()) { host.pickFolder(); status(MenuText.get(getContext(), "picker"), false); }
                else if (!host.artBusy()) go(MENU, null);
                break;
            case MENU:
                if (k.equals("up") || k.equals("down")) selectMenu((m + (k.equals("up") ? -1 : 1) + MENU_N) % MENU_N);
                else if (k.equals("ok") || k.equals("start")) confirmMenu();
                else if (k.equals("back")) go(TITLE, null);
                break;
            case OPTS: {
                int n = MenuPages.OPT.length;
                if (k.equals("up") || k.equals("down")) selectOpt((o + (k.equals("up") ? -1 : 1) + n) % n);
                else if (k.equals("ok")) go(PAGE, MenuPages.OPT[o]);
                else if (k.equals("back")) go(MENU, null);
                break;
            }
            case PAGE: {
                int n = MenuPages.PAGES.get(page).rows.size();
                boolean opt = MenuPages.isOpt(page);
                if (k.equals("up") || k.equals("down")) r = (r + (k.equals("up") ? -1 : 1) + n) % n;
                else if (k.equals("left") || k.equals("right")) MenuPages.step(getContext(), row(), k.equals("left") ? -1 : 1);
                else if (k.equals("ok")) action();
                else if (k.equals("def") && opt) { MenuPages.defaults(getContext(), page); say(MenuText.get(getContext(), "defaults")); }
                else if ((k.equals("prev") || k.equals("next")) && opt) {
                    int i = 0;
                    for (int j = 0; j < MenuPages.OPT.length; j++) if (MenuPages.OPT[j].equals(page)) i = j;
                    o = (i + (k.equals("prev") ? -1 : 1) + MenuPages.OPT.length) % MenuPages.OPT.length;
                    go(PAGE, MenuPages.OPT[o]);
                } else if (k.equals("back")) go(opt ? OPTS : MENU, null);
                break;
            }
            default: break;
        }
        MenuText.reset();
        invalidate();
    }

    // ---- drawing: the stage (1080 high, W wide) scaled to the view; hit areas collected while drawing ----

    private final List<RectF> hitBox = new ArrayList<>();
    private final List<Runnable> hitDo = new ArrayList<>();
    private float scale = 1, ox, oy;
    @Override public void hit(float x0, float y0, float x1, float y1, Runnable r) { hitBox.add(new RectF(x0, y0, x1, y1)); hitDo.add(r); }

    @Override
    protected void onDraw(Canvas c) {
        long now = SystemClock.uptimeMillis();
        float vw = getWidth(), vh = getHeight();
        float s = vh / 1080, W = vw / s;
        if (W < 1920) { s = vw / 1920; W = 1920; }                /* narrower than 16:9: bars above and below */
        scale = s; ox = (vw - W * s) / 2; oy = (vh - 1080 * s) / 2;
        c.drawColor(0xFF000000);
        c.save();
        c.translate(ox, oy);
        c.scale(s, s);
        c.clipRect(0, 0, W, 1080);
        hitBox.clear(); hitDo.clear();
        switch (screen) {
            case TITLE: screens.title(c, now, W); break;
            case MENU: screens.menu(c, now, W); break;
            case OPTS: case PAGE: screens.options(c, now, W); break;
            case LOAD: screens.loading(c, now, W); break;
            default: break;
        }
        screens.message(c, now, W);
        float f = fade.at(now);
        if (f > 0.004f) c.drawColor(Math.round(255 * Math.min(1, f)) << 24);
        c.restore();
        lastFrame = now;
        if (now < animUntil || (msg != null && now - msgT < 400)) wake();
        else if (screen == TITLE || screen == LOAD) idle();
    }

    // ---- frames: only while something moves; 60 a second at most, 30 when only the slow loops run ----

    private long lastFrame;
    private boolean posted;
    private final Choreographer.FrameCallback tick = new Choreographer.FrameCallback() {
        @Override public void doFrame(long nanos) {
            posted = false;
            long now = SystemClock.uptimeMillis(), gap = now < animUntil ? 15 : 31;
            if (now - lastFrame >= gap) invalidate(); else post();
        }
    };
    private void post() { if (!posted && isAttachedToWindow()) { posted = true; Choreographer.getInstance().postFrameCallback(tick); } }
    private void wake() { post(); }
    private void idle() { post(); }

    @Override
    protected void onDetachedFromWindow() { Choreographer.getInstance().removeFrameCallback(tick); posted = false; super.onDetachedFromWindow(); }

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (e.getActionMasked() != MotionEvent.ACTION_UP) return true;
        float x = (e.getX() - ox) / scale, y = (e.getY() - oy) / scale;
        if (busy) return true;
        for (int i = hitBox.size() - 1; i >= 0; i--) if (hitBox.get(i).contains(x, y)) { hitDo.get(i).run(); break; }
        invalidate();
        return true;
    }
}
