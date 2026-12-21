package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.graphics.BlendMode;
import android.graphics.Canvas;
import android.graphics.ColorMatrixColorFilter;
import android.graphics.LinearGradient;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.RadialGradient;
import android.graphics.RectF;
import android.graphics.Shader;

import java.util.List;

import static io.github.belmantegu.usfivpc.MenuAnim.EASE_IN_OUT;
import static io.github.belmantegu.usfivpc.MenuAnim.EASE_OUT;
import static io.github.belmantegu.usfivpc.MenuAnim.alternate;
import static io.github.belmantegu.usfivpc.MenuAnim.keys;
import static io.github.belmantegu.usfivpc.MenuAnim.p;

/**
 * The launcher's screens, drawn as docs/mockups/launcher-game.css places them on a 1080-high stage W wide (Hor+: W is
 * 1920 at 16:9 and the window's width on wider screens): what the CSS moves by --ex follows the right edge, what it
 * moves by --ex / 2 the centre, and the backgrounds (the CSS's BG list) are stretched sideways by k = W / 1920 as one
 * picture, never tiled nor showing more of a texture. The intros' timings are launcher-game-ui.js's (frames of the
 * game at 60 fps, from LauncherMenu's start times). The plain look (no game art yet) is the mock-up's "bare" page:
 * a dark wall, the titles in words.
 * What it does not do: keep state or take input (LauncherMenu), or allocate much per frame (shaders are cached by
 * MenuStyle; a colour filter is made for the slowly changing title wall).
 */
final class MenuScreens {
    private final LauncherMenu v;
    private final MenuStyle st;
    private final MenuArt art;
    private final Context ctx;
    final MenuParts parts;

    MenuScreens(LauncherMenu v, MenuStyle st) {
        this.v = v; this.st = st; this.art = st.art; this.ctx = v.getContext();
        parts = new MenuParts(v, ctx, st);
    }

    private String t(String k) { return MenuText.get(ctx, k); }

    /** new pictures: the shaders made from the old ones go */
    void reset() { st.reset(); }

    /** the plain look's ground: radial-gradient(ellipse at 30% 30%, #3a1d14, #0b0605) */
    private void bareGround(Canvas c, float W) {
        st.baked(c, "bare", W, () -> new Shader[] {ellipse(W * .3f, 324, W, 1080, new int[] {0xFF3A1D14, 0xFF0B0605}, new float[] {0, 1})});
    }

    /** a CSS radial-gradient(ellipse farthest-corner at cx cy) on a w x h box */
    static Shader ellipse(float cx, float cy, float w, float h, int[] colors, float[] stops) {
        float rx = (float) (Math.sqrt(2) * Math.max(cx, w - cx)), ry = (float) (Math.sqrt(2) * Math.max(cy, h - cy));
        RadialGradient g = new RadialGradient(0, 0, ry, colors, stops, Shader.TileMode.CLAMP);
        Matrix m = new Matrix();
        m.setScale(rx / ry, 1);
        m.postTranslate(cx, cy);
        g.setLocalMatrix(m);
        return g;
    }

    // ---------------- title ----------------

    void title(Canvas c, long now, float W) {
        float ex = W - 1920, k = W / 1920, cx = 960 + ex / 2;
        boolean need = !v.ready, bare = art.get("wall") == null;
        long life = now - v.born;
        if (bare) bareGround(c, W);
        else {
            st.rect(c, 0, 0, W, 1080, 0xFF2B2A24);
            float a = alternate(life, 16000, EASE_IN_OUT, 0), sc = 1 + .03f * a;
            ColorMatrixColorFilter f = new ColorMatrixColorFilter(MenuAnim.chain(MenuAnim.brightness(.95f + .2f * a), MenuAnim.contrast(1.1f - .05f * a)));
            c.save();
            c.scale(k, 1);
            c.translate(0, -180);
            c.scale(sc, sc);
            st.pic(c, art.get("wall"), null, 0, 0, 3072, 1536, 1, null, f);
            c.restore();
            float[][] sm = {{-260, -160, 0}, {1000, -320, 5000}, {600, 420, 9000}};
            for (int i = 0; i < 3; i++) {
                float d = alternate(life, 14000, EASE_IN_OUT, sm[i][2]);
                c.save();
                c.scale(k, 1);
                c.translate(60 * d, 30 * d);
                c.rotate(6 * d, sm[i][0] + 550, sm[i][1] + 550);
                st.pic(c, art.get("sm" + (i + 1)), null, sm[i][0], sm[i][1], 1100, 1100, 1, BlendMode.MODULATE, null);   /* multiply .35 */
                c.restore();
            }
        }
        /* t-vig: darker towards the bottom and the corners */
        st.baked(c, "vig", W, () -> new Shader[] {new LinearGradient(0, 0, 0, 1080, new int[] {0, 0, 0x80000000, 0x80000000},
                new float[] {0, .38f, .72f, 1}, Shader.TileMode.CLAMP), ellipse(W / 2, 432, W, 1080, new int[] {0, 0, 0x4D000000}, new float[] {0, .5f, 1})});

        float in = p(now, v.introT, 0, 30, EASE_OUT), si = 1.04f - .04f * in;
        if (!bare) {
            c.save();
            c.translate(ex / 2, 0);
            if (need) c.scale(.74f, .74f, 227 + 736, 40);           /* importing: the logo smaller and higher */
            st.pic(c, "logoshadow", 227, 40, 1472, 823, .8f * in);
            c.restore();
            c.save();
            c.translate(ex / 2, 0);
            if (need) c.scale(.74f, .74f, 221 + 736, 32);
            c.scale(si, si, 221 + 736, 32 + 411.5f);
            st.pic(c, "logo", 221, 32, 1472, 823, in);
            c.restore();
        } else parts.word(c, t("bare_title"), 0, 330, W, 110, in);

        if (!need) {
            float blink = 1 - .75f * alternate(life, 900, EASE_IN_OUT, 0);
            String press = MenuText.pt(ctx) ? "press_pt" : "press_en";
            if (art.get(press) != null) st.pic(c, press, 586 + ex / 2, 792, 741, 104, blink);
            else parts.word(c, t("press"), 586 + ex / 2, 792, 741, 48, blink);
            v.hit(0, 0, W, 1080, () -> v.input("start"));
        } else importBox(c, ex);

        if (v.statusOk) ready(c, W / 2, v.status, v.statusSub);
        else {
            st.font(art.rodin, need ? 26 : 30, MenuStyle.WHITE, 0, Paint.Align.CENTER);
            st.text(c, v.status, W / 2, st.base(need ? 930 : 878, 0), 1, MenuStyle.GAME);
        }
        float fa = need ? .8f : 1, ft = need ? 1018 : 962;
        st.font(art.seurat, need ? 22 : 28, MenuStyle.WHITE, 0, Paint.Align.LEFT);
        st.text(c, t("foot_l"), 142, st.base(ft, 0), fa, MenuStyle.GAME);
        st.font(art.seurat, need ? 22 : 28, MenuStyle.WHITE, 0, Paint.Align.RIGHT);
        st.text(c, t("foot_r"), W - 140, st.base(ft, 0), fa, MenuStyle.GAME);
        if (!need && bare && !v.host.artBusy()) {                    /* a game without its pictures (no Ultra DLC) */
            st.font(art.seurat, 24, MenuStyle.WHITE, 0, Paint.Align.CENTER);
            float w = st.width(t("noassets")) + 68;
            st.capsule(c, new RectF(W / 2 - w / 2, 1030, W / 2 + w / 2, 1030 + 66), 14, 0xD9780000, 0, 0, 0, 1);
            st.text(c, t("noassets"), W / 2, st.centre(1063), 1, MenuStyle.HINT);
        }
    }

    /**
     * JOGO PRONTO: a capsule like ESCOLHER PASTA's (#t-status .ok): the green tick, the words (RodinB 28), a thin
     * line and the folder's name (Seurat DB 22, grey), centred on cx at top 878.
     */
    private void ready(Canvas c, float cx, String words, String name) {
        st.font(art.rodin, 28, MenuStyle.WHITE, 0, Paint.Align.LEFT);
        float ww = st.width(words), lh = Math.max(34, st.lineHeight());
        st.font(art.seurat, 22, 0xFFBBBBBB, 0, Paint.Align.LEFT);
        boolean sub = name != null && !name.isEmpty();
        float nw = sub ? st.width(name) : 0, sh = st.lineHeight();
        float w = 12 + 33 + 12 + ww + (sub ? 12 + 2 + 14 + nw : 0) + 30, h = lh + 14, x = cx - w / 2, top = 878, cy = top + h / 2;
        st.button(c, new RectF(x, top, x + w, top + h), 30, 8);
        st.icon(c, "check", x + 12, cy, 1);
        st.font(art.rodin, 28, MenuStyle.WHITE, 0, Paint.Align.LEFT);
        st.text(c, words, x + 57, st.centre(cy), 1, MenuStyle.GAME);
        if (sub) {
            float lx = x + 57 + ww + 12;
            st.rect(c, lx, cy - sh / 2, lx + 2, cy + sh / 2, 0x33FFFFFF);
            st.font(art.seurat, 22, 0xFFBBBBBB, 0, Paint.Align.LEFT);
            st.text(c, name, lx + 16, st.centre(cy), 1, MenuStyle.GAME);
        }
    }

    /** IMPORTAR ARQUIVOS DO JOGO: the dark capsule under the logo, its text and the ESCOLHER PASTA button */
    private void importBox(Canvas c, float ex) {
        float x = 430 + ex / 2, cx = 960 + ex / 2;
        st.capsule(c, new RectF(x, 690, x + 1060, 890), 40, 0xB8080808, 0x59787878, 2, 10, 1);
        st.font(art.rodin, 34, MenuStyle.WHITE, 0, Paint.Align.CENTER);
        st.text(c, t("imp_h"), cx, st.centre(722), 1, MenuStyle.GAME);
        st.font(art.seurat, 25, 0xFFDDDDDD, 0, Paint.Align.CENTER);
        List<String> lines = st.wrap(t("imp_s"), 980);
        float lh = 30, y0 = 787 - (lines.size() - 1) * lh / 2;
        for (int i = 0; i < lines.size(); i++) st.text(c, lines.get(i), cx, st.centre(y0 + i * lh), 1, MenuStyle.GAME);
        st.font(art.rodin, 26, MenuStyle.WHITE, 0, Paint.Align.LEFT);
        float tw = st.width(t("imp_pick")), w = 26 + 33 + 8 + tw + 26, bx = cx - w / 2;
        RectF b = new RectF(bx, 834, bx + w, 880);
        st.button(c, b, 23, 0);
        st.icon(c, "ok", bx + 26, 857, 1);
        st.font(art.rodin, 26, MenuStyle.WHITE, 0, Paint.Align.LEFT);
        st.text(c, t("imp_pick"), bx + 26 + 33 + 8, st.centre(857), 1, MenuStyle.GAME);
        v.hit(x, 690, x + 1060, 890, () -> v.input("ok"));
    }

    // ---------------- main menu ----------------

    void menu(Canvas c, long now, float W) {
        float ex = W - 1920, k = W / 1920;
        long T = v.introT;
        boolean bare = art.bare();
        if (bare) bareGround(c, W);
        else {
            st.rect(c, 0, 0, W, 1080, 0xFF1D0B04);
            float pc = p(now, T, 0, 40, EASE_OUT), sc = 1.12f - .12f * pc;
            c.save(); c.scale(k, 1); c.scale(sc, sc, 960, 540);
            st.pic(c, art.get("city"), null, -110, -175, 2140, 1430, pc, null, null);
            c.restore();
            float pg = p(now, T, 0, 60, EASE_OUT), ga = keys(pg, new float[] {0, .5f, .7f, 1}, new float[] {0, 0, 1, .95f}),
                    gs = keys(pg, new float[] {0, .7f, 1}, new float[] {.6f, 1.15f, 1});
            c.save(); c.scale(k, 1); c.scale(gs, gs, 330 + 625, -330 + 625);
            st.pic(c, art.get("glow40"), null, 330, -330, 1250, 1250, ga, BlendMode.SCREEN, null);
            c.restore();
        }
        /* m-shade: the left edge and the bottom darker */
        st.baked(c, "shade", W, () -> new Shader[] {new LinearGradient(0, 0, 0, 1080, new int[] {0, 0, 0x66140400},
                new float[] {0, .6f, 1}, Shader.TileMode.CLAMP), new LinearGradient(0, 0, 384, 0, new int[] {0xD9190804, 0x80190804, 0x00190804},
                new float[] {0, .5f, 1}, Shader.TileMode.CLAMP)});
        if (!bare) menuArt(c, now, W, ex, k, T);
        else parts.word(c, t("m_menu"), 1036 + ex, 44, 770, 72, p(now, T, 52, 6, EASE_OUT));

        float pb = p(now, T, 52, 8, EASE_OUT);
        st.badge(c, 1555 + ex + 400 * (1 - pb), 602, null, 1);

        String[] items = new String[LauncherMenu.MENU_N];
        for (int i = 0; i < items.length; i++) items[i] = t(MenuPages.MENU[i][0]);
        parts.list(c, now, items, 61.5f, -344, v.m, v.menuBrush, T, 50, 1, 8, -90, 1, -1, i -> {
            if (v.m == i) v.confirmMenu(); else v.selectMenu(i);
        });
        parts.desc(c, t(MenuPages.MENU[v.m][1]), v.descA.at(now));
        parts.hints(c, W, new String[][] {{"ok", t("h_ok")}, {"back", t("h_back")}}, v.hintsA.at(now));
    }

    /** the main menu's pictures from the city's glow up to the barbed wire (launcher-game.html's order) */
    private void menuArt(Canvas c, long now, float W, float ex, float k, long T) {
        c.save(); c.scale(k, 1);
        st.pic(c, art.get("glow35"), null, 1380, 0, 1000, 1000, .8f, BlendMode.SCREEN, null);
        st.pic(c, art.get("rays"), null, 80, -200, 1500, 750, .35f, BlendMode.SCREEN, null);
        float pbu = p(now, T, 10, 50, EASE_OUT);
        st.pic(c, art.get("burst"), null, -60, 330, 1300, 650, keys(pbu, new float[] {0, .4f, .6f, 1}, new float[] {0, 0, 1, .55f}), BlendMode.SCREEN, null);
        /* the red strokes: main_menu_7 shown at 2100 px from (0,-700), and at 1750 px from (-1146,-111) */
        float p1 = p(now, T, 40, 14, EASE_OUT);
        c.save();
        c.translate(-700 * (1 - p1), 0);
        c.scale(.5f + .5f * p1, 1, -40 + 540, 360 + 540);
        st.pic(c, art.get("stroke"), new RectF(0, 700 / 2100f * 1024, 1080 / 2100f * 1024, 1780 / 2100f * 1024), -40, 360, 1080, 1080, p1, null, null);
        c.restore();
        float p2 = p(now, T, 44, 14, EASE_OUT);
        c.save();
        c.translate(300 * (1 - p2), -250 * (1 - p2));
        c.rotate(20 * (1 - p2), 1350 + 310, -60 + 410);
        st.pic(c, art.get("stroke"), new RectF(1146 / 1750f * 1024, 111 / 1750f * 1024, 1024, 931 / 1750f * 1024), 1350, -60, 604, 820, p2, null, null);
        c.restore();
        c.restore();

        float pr = p(now, T, 20, 16, MenuAnim.SNAP), rs = 1.12f - .12f * pr;
        c.save();
        c.translate(ex + 420 * (1 - pr), 0);
        c.scale(rs, rs, 386 + 767.5f, -180 + 767.5f);
        c.clipRect(386, -180, 386 + 1535 - 88, -180 + 1535);
        st.pic(c, "ryu", 386, -180, 1535, 1535, pr);
        c.restore();
        float pbl = p(now, T, 30, 24, EASE_OUT), bls = keys(pbl, new float[] {0, .35f, 1}, new float[] {.3f, 1, 1.5f});
        c.save();
        c.translate(ex, 0);
        c.scale(bls, bls, 760, 550);
        st.pic(c, art.get("blast"), null, 260, 300, 1000, 500, keys(pbl, new float[] {0, .35f, 1}, new float[] {0, 1, 0}), BlendMode.SCREEN, null);
        c.restore();

        c.save(); c.scale(k, 1);
        c.scale(-1, 1, -100 + 1050, 0);                               /* m-bush: mirrored, faded on one side */
        st.pic(c, "bush", -100, 660, 2100, 1050, .45f);
        c.restore();
        st.pic(c, art.get("paper"), null, 0, 0, W, 1080, 1, BlendMode.MODULATE, null);          /* multiply .25 */

        float pt = p(now, T, 50, 8, EASE_OUT);
        c.save();
        c.translate(ex, 0);
        c.rotate(4, 860, 95);
        c.clipRect(860, 95, 860 + 1380 * pt, 95 + 345);
        st.pic(c, "tstroke", 860, 95, 1380, 345, pt);
        c.restore();

        float pw = p(now, T, 22, 10, EASE_OUT);
        c.save(); c.scale(k, 1);
        st.pic(c, "wire0", 700, -23, 2048, 256, pw);
        st.pic(c, "wire1", 400, 816, 2048, 256, pw);
        c.save();
        c.scale(-1, 1, -260 + 1024, 0);
        c.rotate(2, -260 + 1024, 905 + 128);                          /* transform: scaleX(-1) rotate(2deg) */
        st.pic(c, "wire0", -260, 905, 2048, 256, .9f * pw);
        c.restore();
        c.restore();

        float ptl = p(now, T, 52, 6, EASE_OUT), ts = 1.5f - .5f * ptl;
        c.save();
        c.translate(ex, 0);
        c.scale(ts, ts, 1036 + 385, 44 + 110);
        parts.brush(c, 0, 0, 1036, 44, 770, 220, ptl, null);
        c.restore();
    }

    // ---------------- options (the top list and its pages share the wall) ----------------

    void options(Canvas c, long now, float W) {
        float ex = W - 1920, k = W / 1920;
        boolean bare = art.bare();
        if (bare) bareGround(c, W);
        else {
            st.rect(c, 0, 0, W, 1080, 0xFF3A2416);
            float[] w = v.wall(now);
            c.save(); c.scale(k, 1);
            c.translate(w[0], w[1]);
            c.scale(w[2], w[2], 1536, -240 + 768);
            st.pic(c, art.get("owall"), null, 0, -240, 3072, 1536, 1, null, null);
            c.restore();
        }
        st.baked(c, "dark", W, () -> new Shader[] {new LinearGradient(0, 0, W * .12f, 0, 0x8C000000, 0, Shader.TileMode.CLAMP),
                ellipse(W / 2, 378, W, 1080, new int[] {0, 0, 0x66000000}, new float[] {0, .4f, 1})});
        if (!bare) {
            c.save(); c.scale(k, 1);
            st.pic(c, "obush", -120, 600, 2200, 1100, .72f);
            c.restore();
        }
        if (v.screen == LauncherMenu.OPTS) optsTop(c, now, W, ex, bare);
        else page(c, now, W);
        parts.hints(c, W, v.pageHints(), v.hintsA.at(now));
    }

    private void optsTop(Canvas c, long now, float W, float ex, boolean bare) {
        float A = v.topA.at(now);
        long T = v.topInT;
        float pt = p(now, T, 6, 10, EASE_OUT);
        if (!bare) {
            c.save();
            c.translate(ex, 0);
            c.rotate(5, 860, 86);
            c.clipRect(860, 86, 860 + 1150 * pt, 86 + 288);
            st.pic(c, "tstroke", 860, 86, 1150, 288, pt * A);
            c.restore();
        }
        float ptl = p(now, T, 4, 14, EASE_OUT);
        if (!bare) parts.brush(c, 0, 6, 1040 + ex, 42, 800, 228, ptl * A, new ColorMatrixColorFilter(MenuAnim.brightness(.5f + .5f * ptl)));
        else parts.word(c, t("m_opts"), 1040 + ex, 42, 800, 72, ptl * A);
        String[] items = new String[MenuPages.OPT.length];
        for (int i = 0; i < items.length; i++) items[i] = t(MenuPages.PAGES.get(MenuPages.OPT[i]).title);
        parts.list(c, now, items, 177, -300, v.o, v.optsBrush, T, 6, 1, 9, -120, A, -1, i -> {
            if (v.o == i) v.input("ok"); else v.selectOpt(i);
        });
        float pb = p(now, T, 4, 8, EASE_OUT);
        st.badge(c, 1555 + ex + 400 * (1 - pb), 602, t("ver"), A);
        parts.desc(c, t("od_" + MenuPages.OPT[v.o]), v.descA.at(now));
    }

    /** a page: the LB / RB tabs (Options' pages), rows of label  < value >, the row's description */
    private void page(Canvas c, long now, float W) {
        float A = v.pageA.at(now);
        long T = v.pageInT;
        MenuPages.Page pg = MenuPages.PAGES.get(v.page);
        if (MenuPages.isOpt(v.page)) parts.tabs(c, MenuPages.OPT, v.page, A * p(now, T, 4, 8, EASE_OUT), v::tapTab);
        parts.rows(c, now, pg.rows, v.r, T, A, v.info, null, v::tapRow, v::tapArrow);
        if (!pg.rows.isEmpty()) parts.desc(c, pg.rows.get(Math.min(v.r, pg.rows.size() - 1)).desc(ctx), v.descA.at(now));
    }

    // ---------------- now loading (JOGAR) ----------------

    void loading(Canvas c, long now, float W) { parts.loading(c, now, W, v.born); }

    // ---------------- over everything ----------------

    /** a message (o-msg): a dark capsule at the centre for 1.6 s */
    void message(Canvas c, long now, float W) { parts.message(c, now, W, v.msg, v.msgT); }
}
