package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.BlendMode;
import android.graphics.Canvas;
import android.graphics.ColorMatrixColorFilter;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Shader;

import java.util.List;

import static io.github.belmantegu.usfivpc.MenuAnim.EASE_OUT;
import static io.github.belmantegu.usfivpc.MenuAnim.p;

/**
 * The pause's screens, as docs/mockups/pause-game.css places them (over launcher-game.css) on the 1080-high stage W
 * wide (Hor+, as the launcher's): under everything the game's frame (FrameShot's blurred copy over the whole screen,
 * the soft one behind the editor), the touch pad on the controls page, the dark gradient (#z-dark), the options'
 * rusty wall faint in multiply (#z-wall) and its bushes (#o-bush); then the brush word on its red stroke, the list
 * (#z-list / #o-list), the ULTRA badge, or a page's tabs and rows; the description, the hints, a message or a
 * question; leaving, the game's "now loading" with what is happening (#s-load).
 * The intro timings are pause-game-ui.js's (frames of the game from PauseMenu's start times).
 * What it does not do: keep state or take input (PauseMenu), or allocate much per frame (the gradient is cached).
 */
final class PauseScreens {
    /** the brush words' cells in the 2 x 7 sheet: the modes (pause-game-ui.js's BRUSH) */
    private static final String[] MODES = {"arcade", "versus", "training", "trial"};
    private static final int[][] CELLS = {{0, 4}, {0, 5}, {1, 0}, {0, 3}};

    private final PauseMenu v;
    private final MenuStyle st;
    private final MenuArt art;
    private final MenuParts parts;
    private final Context ctx;
    private final Paint img = new Paint(Paint.FILTER_BITMAP_FLAG), fill = new Paint();
    private final RectF dst = new RectF();
    private Shader dark;
    private float darkW;

    PauseScreens(PauseMenu v, MenuStyle st) {
        this.v = v; this.st = st; this.art = st.art; this.ctx = v.getContext();
        parts = new MenuParts(v, ctx, st);
    }

    private String t(String k) { return MenuText.get(ctx, k); }

    void draw(Canvas c, long now, float vw, float vh, float s, float ox, float oy, float W) {
        if (v.screen == PauseMenu.LEAVE) { leaving(c, now, vw, vh, s, ox, oy, W); return; }
        float open = v.openA.at(now);
        fight(c, now, vw, vh, open);
        c.save();
        c.translate(ox, oy);
        c.scale(s, s);
        float ex = W - 1920, k = W / 1920;
        float pi = p(now, v.introT, 0, 14, EASE_OUT) * open;
        if (art.get("pwall") != null) {                           /* #z-wall: multiply .3, the launcher's wall */
            c.save(); c.scale(k, 1);
            st.pic(c, art.get("pwall"), null, 0, -240, 3072, 1536, pi, BlendMode.MODULATE, null);
            c.restore();
        }
        if (art.get("obush") != null) {
            float pb = p(now, v.introT, 0, 14, EASE_OUT);
            c.save(); c.scale(k, 1);
            st.pic(c, "obush", -120, 600 + 120 * (1 - pb), 2200, 1100, .6f * pb * open);
            c.restore();
        }
        if (v.screen == PauseMenu.PAUSE || v.screen == PauseMenu.OPTS) top(c, now, W, ex, open);
        else if (v.screen == PauseMenu.PAGE) page(c, now, open);
        if (v.screen != PauseMenu.EDIT) {
            desc(c, now, open);
            parts.hints(c, W, v.hints(), v.hintsA.at(now) * open);
        }
        parts.message(c, now, W, v.msg, v.msgT);
        if (v.ask != null) parts.ask(c, now, W, t("ask_" + v.ask), t("ask_sub"), v.askT);
        c.restore();
        float f = v.fade.at(now);
        if (f > .004f) c.drawColor(Math.round(255 * Math.min(1, f)) << 24);
    }

    /** the game under the pause: its blurred frame (or the live one, dimmed), the pad on the controls page, #z-dark */
    private void fight(Canvas c, long now, float vw, float vh, float open) {
        float blur = v.blurA.at(now), soft = v.softA.at(now);
        FrameShot f = v.frame;
        if (f.has()) {
            frame(c, f.blur, vw, vh, blur);
            frame(c, f.soft, vw, vh, soft);
        } else c.drawColor(Math.round(255 * .4f * Math.max(blur, soft)) << 24);   /* no copy: the live picture, dimmed */
        if (v.screen == PauseMenu.PAGE && v.page.equals("ctl") && open > .004f) {
            int layer = c.saveLayerAlpha(0, 0, vw, vh, Math.round(255 * open * TouchLayout.opacity(ctx) / 100f * v.pageA.at(now)));
            v.host.drawPad(c);
            c.restoreToCount(layer);
        }
        float d = v.darkA.at(now) * open;
        if (d > .004f) {                                          /* linear-gradient(90deg, rgba(8,4,5,.9), .6 at 55%, .45) */
            if (dark == null || darkW != vw) {
                dark = new LinearGradient(0, 0, vw, 0, new int[] {0xE6080405, 0x99080405, 0x73080405}, new float[] {0, .55f, 1}, Shader.TileMode.CLAMP);
                darkW = vw;
            }
            fill.setShader(dark);
            fill.setAlpha(Math.round(255 * Math.min(1, d)));
            c.drawRect(0, 0, vw, vh, fill);
        }
    }

    private void frame(Canvas c, Bitmap b, float vw, float vh, float alpha) {
        if (b == null || alpha <= .004f) return;
        img.setAlpha(Math.round(255 * Math.min(1, alpha)));
        dst.set(0, 0, vw, vh);
        c.drawBitmap(b, null, dst, img);
    }

    /** the brush word and its stroke, the list (the pause's or the settings'), the badge (#z-top) */
    private void top(Canvas c, long now, float W, float ex, float open) {
        float A = v.topA.at(now) * open;
        long T = v.topInT;
        boolean in = v.introOpen;
        float pt = in ? p(now, T, 4, 8, EASE_OUT) : p(now, T, 3, 10, EASE_OUT);
        if (!art.bare()) {
            c.save();
            c.translate(ex, 0);
            c.rotate(5, 860, 86);
            c.clipRect(860, 86, 860 + 1150 * pt, 86 + 288);
            st.pic(c, "tstroke", 860, 86, 1150, 288, pt * A);
            c.restore();
        }
        boolean pause = v.screen == PauseMenu.PAUSE;
        int[] cell = {0, 6};
        String word = "w_opts";
        if (pause) for (int i = 0; i < MODES.length; i++) if (MODES[i].equals(v.mode)) { cell = CELLS[i]; word = "w_" + v.mode; }
        float pw = in ? p(now, T, 6, 6, EASE_OUT) : p(now, T, 2, 12, EASE_OUT);
        c.save();
        if (in) { float sc = 1.5f - .5f * pw; c.scale(sc, sc, 1040 + ex + 400, 42 + 114); }
        ColorMatrixColorFilter cf = in ? null : new ColorMatrixColorFilter(MenuAnim.brightness(.5f + .5f * pw));
        if (art.bare() || !parts.brush(c, cell[0], cell[1], 1040 + ex, 42, 800, 228, pw * A, cf)) parts.word(c, t(word), 1040 + ex, 42, 800, 72, pw * A);
        c.restore();
        float d0 = in ? 2 : 3, dur = in ? 8 : 9;
        if (pause) {
            List<String> it = v.items();
            String[] names = new String[it.size()];
            int gold = -1;
            for (int i = 0; i < names.length; i++) { names[i] = t(it.get(i)); if (it.get(i).equals("prestart")) gold = i; }
            parts.list(c, now, names, 177, -300, Math.min(v.z, names.length - 1), v.pauseBrush, T, d0, 1, dur, -120, A, gold, v::tapItem);
            float pb = p(now, T, 4, 8, EASE_OUT);
            st.badge(c, 1555 + ex + 400 * (1 - pb), 602, null, A);
        } else {
            String[] names = new String[MenuPages.IN_GAME.length];
            for (int i = 0; i < names.length; i++) names[i] = t(MenuPages.PAGES.get(MenuPages.IN_GAME[i]).title);
            parts.list(c, now, names, 177, -300, v.o, v.optsBrush, T, d0, 1, dur, -120, A, -1, v::tapOpt);
        }
    }

    /** a settings page: the tabs (from the left), the rows with the pause's marks */
    private void page(Canvas c, long now, float open) {
        float A = v.pageA.at(now) * open;
        long T = v.pageInT;
        float pt = p(now, T, 1, 8, EASE_OUT);
        c.save();
        c.translate(-60 * (1 - pt), 0);
        parts.tabs(c, MenuPages.IN_GAME, v.page, A * pt, v::tapTab);
        c.restore();
        parts.rows(c, now, v.rows(), v.r, T, A, v.info, v, v::tapRow, v::tapArrow);
    }

    private void desc(Canvas c, long now, float open) {
        float a = v.descA.at(now) * open;
        if (v.screen == PauseMenu.PAUSE) {
            List<String> it = v.items();
            parts.desc(c, t("d_" + it.get(Math.min(v.z, it.size() - 1))), a);
        } else if (v.screen == PauseMenu.OPTS) parts.desc(c, t("pod_" + MenuPages.IN_GAME[v.o]), a);
        else if (v.screen == PauseMenu.PAGE) {
            MenuPages.Row r = v.row();
            parts.desc(c, r.desc(ctx), v.restartOnly(r) ? t("rnote") : null, a);
        }
    }

    /** #s-load: the game's "now loading", what is happening in the middle (TELA INICIAL, REINICIANDO, ...) */
    private void leaving(Canvas c, long now, float vw, float vh, float s, float ox, float oy, float W) {
        c.drawColor(0xFF000000);
        c.save();
        c.translate(ox, oy);
        c.scale(s, s);
        parts.loading(c, now, W, v.born);
        if (v.leaving != null) {
            st.font(art.rodin, 40, MenuStyle.WHITE, 0, Paint.Align.CENTER);
            st.text(c, t("leave_" + v.leaving), W / 2, st.base(470, 0), 1, MenuStyle.GAME);
        }
        c.restore();
        float f = v.fade.at(now);
        if (f > .004f) c.drawColor(Math.round(255 * Math.min(1, f)) << 24);
    }
}
