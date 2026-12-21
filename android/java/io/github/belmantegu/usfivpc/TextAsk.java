package io.github.belmantegu.usfivpc;

import android.app.Activity;
import android.app.Dialog;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.text.InputFilter;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowManager;
import android.view.inputmethod.EditorInfo;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Typing a text setting (the ONLINE page's name and the other player's address), in the launcher's look as far as a
 * system text field goes: a dark capsule with a thin light ring (the message capsule of launcher-game.css #o-msg), the
 * row's label in RodinB, its description in Seurat, the field with a red line, and OK / PADRÃO / CANCELAR buttons
 * (the title screen's dark gradient buttons, OK in the game's red). Android's keyboard opens with it; Enter is OK.
 * The launcher and the pause both use it; the value is written with Settings.set (cleaned there).
 * What it does not do: check an address (the runtime resolves it when the game starts).
 */
final class TextAsk {
    interface Done { void done(); }

    private TextAsk() {}

    /** Asks for the text of row key (netname, netpeer) over a; done runs after OK or PADRÃO wrote it. */
    static void row(Activity a, MenuArt art, String key, Done done) {
        MenuPages.Row row = null;
        for (MenuPages.Row r : MenuPages.PAGES.get("net").rows) if (r.key.equals(key)) row = r;
        if (row == null) return;
        boolean name = key.equals("netname");
        String now = name ? a.getSharedPreferences(Settings.APP, Context.MODE_PRIVATE).getString("netname", "") : Settings.get(a, key);
        show(a, art, row.label(a), row.desc(a).replace('\n', ' '), name ? (now.isEmpty() ? Online.defaultName() : now) : now,
                name ? Online.defaultName() : MenuText.get(a, "t_peer_hint"), name ? Settings.NAME_MAX : 64, !name, v -> {
                    Settings.set(a, key, v);
                    if (done != null) done.done();
                });
    }

    interface Value { void set(String v); }

    static void show(Activity a, MenuArt art, String title, String desc, String value, String hint, int max, boolean address, Value out) {
        Dialog d = new Dialog(a);
        d.requestWindowFeature(Window.FEATURE_NO_TITLE);
        Typeface rodin = art != null ? art.rodin : Typeface.DEFAULT_BOLD, seurat = art != null ? art.seurat : Typeface.DEFAULT;

        LinearLayout box = new LinearLayout(a);
        box.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(a, 26);
        box.setPadding(pad, dp(a, 22), pad, dp(a, 20));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(0xF00A0A0A);
        bg.setCornerRadius(dp(a, 26));
        bg.setStroke(dp(a, 2), 0x59A0A0A0);
        box.setBackground(bg);

        TextView t = text(a, title, rodin, 22, 0xFFFFFFFF);
        box.addView(t);
        TextView s = text(a, desc, seurat, 15, 0xFFCCCCCC);
        s.setPadding(0, dp(a, 6), 0, dp(a, 10));
        box.addView(s);

        EditText e = new EditText(a);
        e.setText(value);
        e.setHint(hint);
        e.setSingleLine(true);
        e.setTypeface(rodin);
        e.setTextSize(TypedValue.COMPLEX_UNIT_SP, 20);
        e.setTextColor(0xFFFFFFFF);
        e.setHintTextColor(0x80FFFFFF);
        e.setBackgroundTintList(ColorStateList.valueOf(0xFFC8141A));
        e.setFilters(new InputFilter[] {new InputFilter.LengthFilter(max)});
        e.setInputType(address ? InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI : InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_WORDS);
        e.setImeOptions(EditorInfo.IME_ACTION_DONE | EditorInfo.IME_FLAG_NO_EXTRACT_UI | EditorInfo.IME_FLAG_NO_FULLSCREEN);
        e.setSelection(e.getText().length());
        box.addView(e, new LinearLayout.LayoutParams(-1, -2));

        LinearLayout buttons = new LinearLayout(a);
        buttons.setGravity(Gravity.END);
        buttons.setPadding(0, dp(a, 16), 0, 0);
        Runnable ok = () -> { out.set(e.getText().toString()); d.dismiss(); };
        buttons.addView(button(a, MenuText.get(a, "t_def"), rodin, false, v -> { out.set(""); d.dismiss(); }));
        buttons.addView(button(a, MenuText.get(a, "t_cancel"), rodin, false, v -> d.dismiss()));
        buttons.addView(button(a, MenuText.get(a, "t_ok"), rodin, true, v -> ok.run()));
        box.addView(buttons);

        e.setOnEditorActionListener((v, id, ev) -> {
            if (id == EditorInfo.IME_ACTION_DONE || (ev != null && ev.getKeyCode() == KeyEvent.KEYCODE_ENTER && ev.getAction() == KeyEvent.ACTION_DOWN)) {
                ok.run();
                return true;
            }
            return false;
        });

        d.setContentView(box);
        Window w = d.getWindow();
        if (w != null) {
            w.setBackgroundDrawable(new ColorDrawable(0));
            int sw = a.getResources().getDisplayMetrics().widthPixels;
            w.setLayout(Math.min(sw * 7 / 10, dp(a, 640)), ViewGroup.LayoutParams.WRAP_CONTENT);
            w.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
            w.setDimAmount(.6f);
            w.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_STATE_ALWAYS_VISIBLE | WindowManager.LayoutParams.SOFT_INPUT_ADJUST_PAN);
            w.setGravity(Gravity.CENTER_HORIZONTAL | Gravity.TOP);
            w.getAttributes().y = dp(a, 24);
        }
        d.setOnShowListener(x -> {
            e.requestFocus();
            if (w != null && w.getInsetsController() != null) w.getInsetsController().hide(WindowInsets.Type.systemBars());
        });
        d.show();
    }

    private static TextView text(Context c, String s, Typeface face, float sp, int color) {
        TextView t = new TextView(c);
        t.setText(s);
        t.setTypeface(face);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        t.setShadowLayer(3, 2, 2, 0xD9000000);
        return t;
    }

    /** the title screen's button (#t-import .pick): a dark gradient capsule with a light ring; OK in the game's red */
    private static TextView button(Context c, String s, Typeface face, boolean primary, View.OnClickListener click) {
        TextView b = text(c, s, face, 16, 0xFFFFFFFF);
        b.setGravity(Gravity.CENTER);
        int h = dp(c, 10), v = dp(c, 7);
        b.setPadding(h * 2, v, h * 2, v);
        GradientDrawable g = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM,
                primary ? new int[] {0xFFE0262A, 0xFF8A0B0E} : new int[] {0xFF3A3A3A, 0xFF111111});
        g.setCornerRadius(dp(c, 22));
        g.setStroke(dp(c, 2), 0x2EFFFFFF);
        b.setBackground(g);
        b.setFocusable(true);
        b.setOnClickListener(click);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-2, -2);
        lp.leftMargin = dp(c, 10);
        b.setLayoutParams(lp);
        return b;
    }

    private static int dp(Context c, float v) { return Math.round(v * c.getResources().getDisplayMetrics().density); }
}
