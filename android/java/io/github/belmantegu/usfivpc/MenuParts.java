package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.Paint;
import android.graphics.RectF;

import java.util.List;
import java.util.Map;
import java.util.function.Consumer;
import java.util.function.IntConsumer;

import static io.github.belmantegu.usfivpc.MenuAnim.EASE_OUT;
import static io.github.belmantegu.usfivpc.MenuAnim.p;

/**
 * The pieces the launcher (MenuScreens) and the in-game pause (PauseScreens) both draw, as launcher-game.css and
 * pause-game.css place them on the 1080-high stage: a brush word from the 2 x 7 sheet (or the plain look's word), a
 * list of items on the red brush, the description, the hint capsule, the LB / RB tabs, the rows "label  < value >"
 * (with the pause's marks: ↻ after a restart-only label, the REINICIAR badge on one changed since the game started),
 * the message capsule and the yes / no question.
 * Hit areas go to the owner while drawing (owner.hit), a tapped hint to owner.input.
 * What it does not do: keep any state (the owner's), or decide where a screen's own pictures go.
 */
final class MenuParts {
    interface Owner {
        void hit(float x0, float y0, float x1, float y1, Runnable r);
        void input(String k);
    }

    /** The pause's marks on a row (null in the launcher: no marks). */
    interface Marks {
        boolean restartOnly(MenuPages.Row r);
        boolean changed(MenuPages.Row r);
    }

    /** a row tapped on one of its arrows: the row and -1 / 1 */
    interface ArrowTap { void tap(int row, int d); }

    final MenuStyle st;
    final MenuArt art;
    private final Owner v;
    private final Context ctx;

    MenuParts(Owner v, Context ctx, MenuStyle st) { this.v = v; this.ctx = ctx; this.st = st; this.art = st.art; }

    String t(String k) { return MenuText.get(ctx, k); }

    /** a word where the game has a brush picture (the plain look): italic, a red drop */
    void word(Canvas c, String s, float x, float y, float w, float size, float alpha) {
        st.font(art.poster, size, MenuStyle.WHITE, 0, Paint.Align.CENTER);
        st.tp.setTextSkewX(-.2f);
        st.text(c, s, x + w / 2, st.base(y, size * 1.2f), alpha, MenuStyle.POSTER);
        st.tp.setTextSkewX(0);
    }

    /** a cell of the brush-word sheet (2 x 7: MENU PRINCIPAL is (0, 0), OPÇÕES (0, 6), TREINO (1, 0)); false: no sheet */
    boolean brush(Canvas c, int col, int row, float x, float y, float w, float h, float alpha, ColorFilter f) {
        Bitmap b = art.get(MenuText.pt(ctx) ? "brush_pt" : "brush_en");
        if (b == null) return false;
        float cw = b.getWidth() / 2f, ch = b.getHeight() / 7f;
        st.pic(c, b, new RectF(col * cw, row * ch, (col + 1) * cw, (row + 1) * ch), x, y, w, h, alpha, null, f);
        return true;
    }

    /**
     * A list of RodinB items (38.5 px, 55.45 apart), the selected one on the red brush (item_1: scaleX .3 -> 1 and
     * opacity -> .78 when it moves there); each item comes in from dx after delay0 + i * step frames. gold: an item
     * drawn in #ffd27a (the pause's REINICIAR PARA APLICAR), or -1.
     */
    void list(Canvas c, long now, String[] items, float top, float brushX, int sel, LauncherMenu.Brush br, long T, float delay0,
              float step, float dur, float dx0, float alpha, int gold, IntConsumer tap) {
        for (int i = 0; i < items.length; i++) {
            float pi = p(now, T, delay0 + i * step, dur, EASE_OUT), a = pi * alpha, dx = dx0 * (1 - pi);
            float y = top + i * 55.45f;
            float on = br.on(i, sel, now), grow = br.grow(i, sel, now);
            if (on > 0) {
                c.save();
                c.scale(.3f + .7f * grow, 1, 154 + brushX + dx, y + 27.7f);
                st.pic(c, "item", 154 + brushX + dx, y - 52, 973, 160, .78f * on * a);
                c.restore();
            }
            boolean plainSel = art.bare() && i == sel;
            st.font(art.rodin, 38.5f, plainSel ? 0xFFFF5A3C : i == gold ? 0xFFFFD27A : MenuStyle.WHITE, .2f, Paint.Align.LEFT);
            st.text(c, items[i], 154 + dx, st.base(y, 55.45f), a, MenuStyle.GAME);
            final int k = i;
            if (a > .5f) v.hit(0, y, 154 + st.width(items[i]) + 120, y + 55.45f, () -> tap.accept(k));
        }
    }

    /** the description: Seurat 32.8 px, 51 px lines, at (213, 740), wrapped at 1400; note: a last line in #ffb0a0 */
    void desc(Canvas c, String s, String note, float alpha) {
        st.font(art.seurat, 32.8f, MenuStyle.WHITE, 0, Paint.Align.LEFT);
        List<String> lines = st.wrap(s, 1400);
        for (int i = 0; i < lines.size(); i++) st.text(c, lines.get(i), 213, st.base(740 + i * 51, 51), alpha, MenuStyle.DESC);
        if (note == null) return;
        st.font(art.seurat, 32.8f, 0xFFFFB0A0, 0, Paint.Align.LEFT);
        st.text(c, note, 213, st.base(740 + lines.size() * 51, 51), alpha, MenuStyle.DESC);
    }

    void desc(Canvas c, String s, float alpha) { desc(c, s, null, alpha); }

    /** the hint capsule centred at the stage's middle, its top at top (934: the bottom; the editor's: 140) */
    void hints(Canvas c, float W, float top, String[][] list, float alpha) {
        st.hints(c, list, W / 2, top, alpha, (r, key) -> v.hit(r.left, r.top, r.right, r.bottom, () -> v.input(key.equals("change") ? "right" : key)));
    }

    void hints(Canvas c, float W, String[][] list, float alpha) { hints(c, W, 934, list, alpha); }

    /** the game's < > (option_1: both arrows side by side), or ‹ › in the plain look */
    void arrow(Canvas c, boolean show, boolean right, float x, float y, float alpha) {
        if (!show) return;
        Bitmap b = art.get("arrow");
        if (b != null) {
            float hw = b.getWidth() / 2f;
            st.pic(c, b, new RectF(right ? hw : 0, 0, right ? 2 * hw : hw, b.getHeight()), x, y, 32, 20, alpha, null, null);
        } else {
            st.font(art.rodin, 40, MenuStyle.WHITE, 0, Paint.Align.CENTER);
            st.text(c, right ? "›" : "‹", x + 16, st.centre(y + 10), alpha, MenuStyle.GAME);
        }
    }

    /** LB  GRÁFICOS  JOGO  CONTROLES  ...  RB at (154, 92), 26 apart; the page shown in gold */
    void tabs(Canvas c, String[] ids, String page, float alpha, Consumer<String> tap) {
        float x = 154, top = 92;
        x += st.icon(c, "LB", x, top + 13.5f, alpha);
        v.hit(x - 60, top - 20, x + 13, top + 50, () -> v.input("prev"));
        x += 26;
        for (String id : ids) {
            boolean on = id.equals(page);
            String s = t(MenuPages.PAGES.get(id).title);
            st.font(art.rodin, 30, on ? 0xFFFFCF6A : MenuStyle.WHITE, 0, Paint.Align.LEFT);
            float w = st.width(s);
            st.text(c, s, x, st.base(top, 0), alpha * (on ? 1 : .55f), MenuStyle.GAME);
            v.hit(x - 13, top - 20, x + w + 13, top + 50, () -> tap.accept(id));
            x += w + 26;
        }
        float w = st.icon(c, "RB", x, top + 13.5f, alpha);
        v.hit(x - 13, top - 20, x + w + 20, top + 50, () -> v.input("next"));
    }

    /**
     * A page's rows (#p-rows: at (154, 146), 48 apart): the label, then < value > in a column 330 px right of the labels
     * (further for longer ones), the selected row on the red brush; each row comes in from the left. A value wider than
     * its column gets a smaller font, then an ellipsis. marks: the pause's (null: none).
     */
    /** the rows a page shows at once: from y 146, 48 px each, above the description at 740 */
    static final int MAX_ROWS = 11;

    void rows(Canvas c, long now, List<MenuPages.Row> rows, int sel, long T, float A, Map<String, String> info, Marks marks,
              IntConsumer tapRow, ArrowTap tapArrow) {
        st.font(art.rodin, 33, MenuStyle.WHITE, 0, Paint.Align.LEFT);
        float widest = 0, mark = 0;
        for (MenuPages.Row r : rows) widest = Math.max(widest, st.width(r.label(ctx)));
        if (marks != null) { st.font(art.rodin, 26, MenuStyle.WHITE, 0, Paint.Align.LEFT); mark = st.width(" ↻"); }
        float col = 154 + Math.max(330, widest + mark + 40);
        /* at most MAX_ROWS rows above the description (y 740): a longer page scrolls with the selection, ▲ / ▼ mark
           the rows out of sight (Graphics has 14 rows since the frame rate, vsync and GPU compatibility ones) */
        int n = rows.size(), first = n <= MAX_ROWS ? 0 : Math.max(0, Math.min(sel - MAX_ROWS + 2, n - MAX_ROWS));
        int last = Math.min(n, first + MAX_ROWS);
        st.font(art.rodin, 26, MenuStyle.WHITE, 0, Paint.Align.LEFT);
        if (first > 0) st.text(c, "▲", 104, st.base(146, 48), .7f * A, MenuStyle.GAME);
        if (last < n) st.text(c, "▼", 104, st.base(146 + (MAX_ROWS - 1) * 48, 48), .7f * A, MenuStyle.GAME);
        for (int i = first; i < last; i++) {
            MenuPages.Row r = rows.get(i);
            float pi = p(now, T, 3 + (i - first) * .6f, 8, EASE_OUT), a = A * pi, dx = -80 * (1 - pi), top = 146 + (i - first) * 48;
            if (i == sel) st.pic(c, "item", 154 - 300 + dx, top - 48, 973, 150, .78f * a);
            boolean plainSel = art.bare() && i == sel;
            st.font(art.rodin, 33, plainSel ? 0xFFFF5A3C : MenuStyle.WHITE, 0, Paint.Align.LEFT);
            String label = r.label(ctx);
            float lw = st.width(label);
            st.text(c, label, 154 + dx, st.base(top, 48), a, MenuStyle.GAME);
            if (marks != null && marks.restartOnly(r)) {
                st.font(art.rodin, 26, MenuStyle.WHITE, 0, Paint.Align.LEFT);
                st.text(c, " ↻", 154 + dx + lw, st.base(top, 48), .55f * a, MenuStyle.GAME);
            }
            boolean[] b = MenuPages.bounds(ctx, r);
            String val = MenuPages.shown(ctx, r, info);
            arrow(c, b[0], false, col + dx, top + 15, a);
            arrow(c, b[1], true, col + 340 + dx, top + 15, a);
            value(c, val, r.type == MenuPages.Type.ACTION || r.type == MenuPages.Type.TEXT ? 0xFFFFD27A : MenuStyle.WHITE, col + 32 + 154 + dx, top, a);
            if (marks != null && marks.changed(r)) badge(c, t("restart"), col + 400 + dx, top + 7, a);
            if (a > .5f) {
                final int k = i;
                v.hit(0, top, col + 372, top + 48, () -> tapRow.accept(k));
                if (b[0]) v.hit(col - 24, top, col + 56, top + 48, () -> tapArrow.tap(k, -1));
                if (b[1]) v.hit(col + 316, top, col + 400, top + 48, () -> tapArrow.tap(k, 1));
            }
        }
    }

    /** a value centred on cx in its 308 px column: 33 px, 30 when longer than 13 letters, smaller or cut when wider */
    private void value(Canvas c, String val, int color, float cx, float top, float a) {
        float size = val.length() > 13 ? 30 : 33;
        st.font(art.rodin, size, color, 0, Paint.Align.CENTER);
        while (st.width(val) > 330 && size > 22) st.font(art.rodin, size -= 2, color, 0, Paint.Align.CENTER);
        if (st.width(val) > 330) {
            int n = val.length();
            while (n > 1 && st.width(val.substring(0, n) + "…") > 330) n--;
            val = val.substring(0, n) + "…";
        }
        st.text(c, val, cx, st.base(top, 48), a, MenuStyle.GAME);
    }

    /** REINICIAR: a red capsule 34 high (RodinB 20, 1 px apart) with a dark ring, at (x, top) */
    void badge(Canvas c, String s, float x, float top, float alpha) {
        st.font(art.rodin, 20, MenuStyle.WHITE, 1, Paint.Align.LEFT);
        float w = st.width(s) + 28;
        RectF r = new RectF(x, top, x + w, top + 34);
        st.capsule(c, new RectF(r.left - 2, r.top - 2, r.right + 2, r.bottom + 2), 19, 0x80000000, 0, 0, 0, alpha);
        st.capsule(c, r, 17, 0xFFC8141A, 0, 0, 0, alpha);
        st.font(art.rodin, 20, MenuStyle.WHITE, 1, Paint.Align.LEFT);
        st.tp.setAlpha(Math.round(255 * Math.min(1, alpha)));
        c.drawText(s, x + 14, st.centre(top + 18), st.tp);
    }

    /** the game's "now loading": black, the word and its pulsing dot at the bottom right */
    void loading(Canvas c, long now, float W, long born) {
        st.rect(c, 0, 0, W, 1080, 0xFF000000);
        st.pic(c, MenuText.pt(ctx) ? "lword_pt" : "lword_en", W - 140 - 512, 920, 512, 64, 1);
        float a = MenuAnim.alternate(now - born, 900, MenuAnim.EASE_IN_OUT, 0), s = .7f + .4f * a;
        c.save();
        c.scale(s, s, W - 660 - 32, 952);
        st.pic(c, "ldot", W - 660 - 64, 920, 64, 64, .3f + .7f * a);
        c.restore();
    }

    /** a message (o-msg): a dark capsule at the centre for 1.6 s */
    void message(Canvas c, long now, float W, String msg, long msgT) {
        if (msg == null || now - msgT > 1600) return;
        float pm = p(now, msgT, 0, 6, EASE_OUT), s = .9f + .1f * pm;
        st.font(art.rodin, 34, MenuStyle.WHITE, 0, Paint.Align.CENTER);
        List<String> lines = st.wrap(msg, 1280);
        float tw = 0;
        for (String l : lines) tw = Math.max(tw, st.width(l));
        float lh = st.lineHeight(), w = Math.max(700, tw + 120), h = lines.size() * lh + 68;
        c.save();
        c.scale(s, s, W / 2, 470 + h / 2);
        st.capsule(c, new RectF(W / 2 - w / 2, 470, W / 2 + w / 2, 470 + h), 40, 0xE60A0A0A, 0x59A0A0A0, 3, 0, pm);
        for (int i = 0; i < lines.size(); i++) st.text(c, lines.get(i), W / 2, st.base(470 + 34 + i * lh, 0), pm, MenuStyle.GAME);
        c.restore();
    }

    /**
     * A question in the message capsule (pause-game.css #o-msg .ask): the question (RodinB 34), a line under it (Seurat
     * 27, grey), then A SIM  B NÃO (Seurat 30, 40 apart); the answers are tappable (owner.input ok / back).
     */
    void ask(Canvas c, long now, float W, String q, String sub, long T) {
        float pm = p(now, T, 0, 6, EASE_OUT), s = .9f + .1f * pm;
        st.font(art.rodin, 34, MenuStyle.WHITE, 0, Paint.Align.CENTER);
        float qw = st.width(q), qh = st.lineHeight();
        st.font(art.seurat, 27, 0xFFCCCCCC, 0, Paint.Align.CENTER);
        float sw = st.width(sub), sh = st.lineHeight();
        st.font(art.seurat, 30, MenuStyle.WHITE, 0, Paint.Align.LEFT);
        String yes = t("h_yes"), no = t("h_no");
        float yw = 33 + 8 + st.width(yes), nw = 33 + 8 + st.width(no), ah = Math.max(33, st.lineHeight());
        float w = Math.max(700, Math.max(qw, Math.max(sw, yw + 40 + nw)) + 120), h = 34 + qh + 10 + sh + 26 + ah + 34, top = 470;
        c.save();
        c.scale(s, s, W / 2, top + h / 2);
        st.capsule(c, new RectF(W / 2 - w / 2, top, W / 2 + w / 2, top + h), 40, 0xE60A0A0A, 0x59A0A0A0, 3, 0, pm);
        st.font(art.rodin, 34, MenuStyle.WHITE, 0, Paint.Align.CENTER);
        st.text(c, q, W / 2, st.base(top + 34, 0), pm, MenuStyle.GAME);
        st.font(art.seurat, 27, 0xFFCCCCCC, 0, Paint.Align.CENTER);
        st.text(c, sub, W / 2, st.base(top + 34 + qh + 10, 0), pm, MenuStyle.GAME);
        float cy = top + 34 + qh + 10 + sh + 26 + ah / 2, x = W / 2 - (yw + 40 + nw) / 2;
        st.icon(c, "ok", x, cy, pm);
        st.font(art.seurat, 30, MenuStyle.WHITE, 0, Paint.Align.LEFT);
        st.text(c, yes, x + 41, st.centre(cy), pm, MenuStyle.GAME);
        v.hit(x - 20, cy - 30, x + yw + 20, cy + 30, () -> v.input("ok"));
        x += yw + 40;
        st.icon(c, "back", x, cy, pm);
        st.font(art.seurat, 30, MenuStyle.WHITE, 0, Paint.Align.LEFT);
        st.text(c, no, x + 41, st.centre(cy), pm, MenuStyle.GAME);
        v.hit(x - 20, cy - 30, x + nw + 20, cy + 30, () -> v.input("back"));
        c.restore();
    }
}
