// A pergunta "qual save usar?" no visual do Station-Z: cartão escuro com o raio do app (14), a arte larga do jogo no
// topo escurecendo até a cor do cartão, o logo do jogo centralizado por cima, o título, a pergunta e duas opções
// grandes (a da nuvem com contorno roxo), cada uma com a data e o aparelho embaixo. Desenhada em código (a
// biblioteca não tem recursos), por cima do jogo e sem fechar com o voltar: a pessoa precisa escolher.
// Os textos e os links da arte vêm do app Station-Z (StationCloud.Check); sem arte, o cartão sai só com o texto.
// Não troca nem envia nada: só avisa a escolha por callback.
package br.com.stationz.cloud;

import android.app.Activity;
import android.app.Dialog;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.GradientDrawable;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;

final class CloudChoiceDialog {
    /** Roxo do Station-Z (o mesmo do app). */
    private static final int PURPLE = 0xFF8D39E1;
    private static final int CARD = 0xFF1C1C20;
    private static final int OPTION = 0xFF26262C;
    private static final int MUTED = 0xFF9A9AA3;
    /** Raio do app (cartões e opções). */
    private static final int RADIUS_DP = 14;

    private CloudChoiceDialog() {}

    /**
     * Baixa uma imagem da arte do jogo (fora da thread da tela). Até 3 s e 4 MB; reduzida para no máximo ~1200 px.
     *
     * @return a imagem, ou null (sem link, sem internet, lenta ou inválida).
     */
    static Bitmap download(String url) {
        if (url == null || !url.startsWith("https://")) return null;
        HttpURLConnection c = null;
        try {
            c = (HttpURLConnection) new URL(url).openConnection();
            c.setConnectTimeout(3000);
            c.setReadTimeout(3000);
            if (c.getResponseCode() != 200) return null;
            ByteArrayOutputStream b = new ByteArrayOutputStream();
            try (InputStream in = c.getInputStream()) {
                byte[] buf = new byte[16 * 1024];
                for (int n; (n = in.read(buf)) > 0; ) {
                    b.write(buf, 0, n);
                    if (b.size() > 4 * 1024 * 1024) return null;
                }
            }
            byte[] data = b.toByteArray();
            BitmapFactory.Options o = new BitmapFactory.Options();
            o.inJustDecodeBounds = true;
            BitmapFactory.decodeByteArray(data, 0, data.length, o);
            o.inSampleSize = 1;
            while (o.outWidth / o.inSampleSize > 1200) o.inSampleSize *= 2;
            o.inJustDecodeBounds = false;
            return BitmapFactory.decodeByteArray(data, 0, data.length, o);
        } catch (Exception e) {
            return null;
        } finally {
            if (c != null) c.disconnect();
        }
    }

    /**
     * Mostra a pergunta.
     *
     * @param a          a atividade da entrada (StationCloudGate)
     * @param check      a resposta do app, com os textos (title, body com as linhas da nuvem e do celular, botões)
     * @param background a arte larga do jogo (ou null)
     * @param logo       o logo sem fundo do jogo (ou null)
     * @param onCloud    chamado ao escolher o save da nuvem
     * @param onLocal    chamado ao escolher o save do celular
     */
    static void show(Activity a, StationCloud.Check check, Bitmap background, Bitmap logo,
                     Runnable onCloud, Runnable onLocal) {
        // O corpo vem como "Nuvem: data (aparelho)\nEste celular: data\n\nPergunta?": as duas primeiras linhas viram o
        // detalhe de cada opção e o último parágrafo, a pergunta. Formato diferente: o corpo inteiro vira a pergunta.
        String body = check.body == null ? "" : check.body;
        String[] parts = body.split("\n\n", 2);
        String[] lines = parts[0].split("\n");
        String cloudLine = lines.length >= 2 ? lines[0] : null;
        String localLine = lines.length >= 2 ? lines[1] : null;
        String question = cloudLine != null && parts.length == 2 ? parts[1] : body;

        Dialog d = new Dialog(a);
        d.requestWindowFeature(Window.FEATURE_NO_TITLE);
        d.setCancelable(false);

        // Deitado com pouca altura (o jogo quase sempre está assim): a arte à esquerda e o texto à direita.
        android.util.DisplayMetrics m = a.getResources().getDisplayMetrics();
        boolean wide = m.widthPixels > m.heightPixels && m.heightPixels / m.density < 560 && background != null;
        LinearLayout card = new LinearLayout(a);
        card.setOrientation(wide ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
        card.setBackground(round(CARD, dp(a, RADIUS_DP), 0, 0));
        card.setClipToOutline(true);

        if (background != null) card.addView(hero(a, background, logo, wide));

        LinearLayout box = new LinearLayout(a);
        box.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(a, 22);
        box.setPadding(pad, background != null && !wide ? dp(a, 6) : pad, pad, dp(a, 18));
        if (wide) box.setGravity(Gravity.CENTER_VERTICAL);
        TextView title = text(a, check.title, 20, Color.WHITE, true);
        title.setGravity(Gravity.CENTER_HORIZONTAL);
        box.addView(title);
        TextView q = text(a, question, 14, MUTED, false);
        q.setGravity(Gravity.CENTER_HORIZONTAL);
        q.setPadding(0, dp(a, 6), 0, dp(a, 16));
        box.addView(q);
        box.addView(option(a, check.useCloud, cloudLine, true, v -> { d.dismiss(); onCloud.run(); }));
        box.addView(new View(a), new LinearLayout.LayoutParams(1, dp(a, 10)));
        box.addView(option(a, check.useLocal, localLine, false, v -> { d.dismiss(); onLocal.run(); }));
        card.addView(box, wide
            ? new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1f)
            : new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        d.setContentView(card);
        Window w = d.getWindow();
        if (w != null) {
            w.setBackgroundDrawable(new ColorDrawable(Color.TRANSPARENT));
            w.setDimAmount(0.75f);
            int width = Math.min(dp(a, wide ? 760 : 460), (int) (m.widthPixels * 0.9f));
            w.setLayout(width, ViewGroup.LayoutParams.WRAP_CONTENT);
        }
        d.show();
    }

    /**
     * A arte larga com o logo centralizado. Em pé: no topo, escurecendo para baixo até a cor do cartão. Deitado
     * ([wide]): uma coluna à esquerda, da altura do cartão, escurecendo para a direita.
     */
    private static View hero(Activity a, Bitmap background, Bitmap logo, boolean wide) {
        FrameLayout f = new FrameLayout(a);
        int h = dp(a, 150);
        f.setLayoutParams(wide
            ? new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 0.9f)
            : new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, h));
        int fill = ViewGroup.LayoutParams.MATCH_PARENT;
        ImageView bg = new ImageView(a);
        bg.setScaleType(ImageView.ScaleType.CENTER_CROP);
        bg.setImageBitmap(background);
        f.addView(bg, new FrameLayout.LayoutParams(fill, wide ? fill : h));
        View fade = new View(a);
        fade.setBackground(new GradientDrawable(
            wide ? GradientDrawable.Orientation.LEFT_RIGHT : GradientDrawable.Orientation.TOP_BOTTOM,
            new int[] {0x22000000, 0x661C1C20, CARD}));
        f.addView(fade, new FrameLayout.LayoutParams(fill, wide ? fill : h));
        if (logo != null) {
            ImageView l = new ImageView(a);
            l.setScaleType(ImageView.ScaleType.FIT_CENTER);
            l.setAdjustViewBounds(true);
            l.setImageBitmap(logo);
            l.setMaxHeight(dp(a, 72));
            FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
                (int) (a.getResources().getDisplayMetrics().density * 240), dp(a, 72),
                wide ? Gravity.CENTER : Gravity.CENTER_HORIZONTAL | Gravity.BOTTOM);
            lp.bottomMargin = dp(a, 6);
            f.addView(l, lp);
        }
        return f;
    }

    /** Uma opção: o rótulo grande e, embaixo, a data e o aparelho. [highlight]: contorno roxo (a da nuvem). */
    private static View option(Activity a, String label, String detail, boolean highlight, View.OnClickListener click) {
        LinearLayout o = new LinearLayout(a);
        o.setOrientation(LinearLayout.VERTICAL);
        int p = dp(a, 14);
        o.setPadding(p + dp(a, 2), p, p, p);
        o.setBackground(round(OPTION, dp(a, RADIUS_DP), highlight ? dp(a, 2) : 0, PURPLE));
        o.setClickable(true);
        o.setFocusable(true);
        o.setOnClickListener(click);
        o.addView(text(a, label, 16, Color.WHITE, true));
        if (detail != null) {
            TextView t = text(a, detail, 13, MUTED, false);
            t.setPadding(0, dp(a, 2), 0, 0);
            o.addView(t);
        }
        return o;
    }

    private static TextView text(Activity a, String s, int sp, int color, boolean bold) {
        TextView t = new TextView(a);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.create("sans-serif-medium", Typeface.NORMAL));
        return t;
    }

    private static GradientDrawable round(int fill, int radius, int stroke, int strokeColor) {
        GradientDrawable g = new GradientDrawable();
        g.setColor(fill);
        g.setCornerRadius(radius);
        if (stroke > 0) g.setStroke(stroke, strokeColor);
        return g;
    }

    private static int dp(Activity a, int v) {
        return Math.round(v * a.getResources().getDisplayMetrics().density);
    }
}
