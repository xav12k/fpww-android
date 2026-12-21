package io.github.belmantegu.usfivpc;

import android.content.Context;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * The launcher's pages and their rows (docs/mockups/launcher-game.js's PAGES, with the Android statistics the web
 * launcher showed): Options' GRÁFICOS / JOGO / CONTROLES / ONLINE / SAVES / SOBRE, and the main menu's CONQUISTAS,
 * ESTATÍSTICAS and ARQUIVOS DO JOGO. A row is a toggle, a choice, a range (by 5), an action (the host does it), a
 * text (the host asks for it: the online name, the other player's address) or an info line (the host's value). The
 * values are the app's own (Settings.java, Graphics.java, TouchLayout), read and written at each change, so the game
 * and its pause see them. The pause (docs/mockups/pause-game.js) shows the pages of IN_GAME without the rows that
 * only mean something before the game starts (HOME_ONLY); RESTART are the rows that apply when the game starts.
 * What it does not do: wrap a value around (the game's < > arrows stop at the ends, as the mock-up's do), or draw.
 */
final class MenuPages {
    enum Type { TOGGLE, CHOICE, RANGE, ACTION, TEXT, INFO }

    static final class Row {
        final String key, pt, en, dpt, den;
        final Type type;
        String[] vals;          /* a choice's values */
        int min, max;           /* a range's ends */
        String x = "";          /* an action's caption, an info row's kind */

        Row(String key, Type type, String pt, String en, String dpt, String den) {
            this.key = key; this.type = type; this.pt = pt; this.en = en; this.dpt = dpt; this.den = den;
        }

        String label(Context c) { return MenuText.pt(c) ? pt : en; }
        String desc(Context c) { return MenuText.pt(c) ? dpt : den; }
    }

    static final class Page {
        final String title;     /* MenuText key */
        final List<Row> rows = new ArrayList<>();
        Page(String title) { this.title = title; }
    }

    static final String[] OPT = {"gfx", "game", "ctl", "net", "saves", "about"};
    /** the pause's pages (pause-game.js's OPT_PAGES, with ONLINE) */
    static final String[] IN_GAME = {"gfx", "game", "ctl", "net"};
    /** rows that only apply when the game starts: changed during a game, they get the REINICIAR badge in the pause */
    static final java.util.Set<String> RESTART = new java.util.HashSet<>(java.util.Arrays.asList("movies", "scale", "gmode", "gdriver", "gframes", "gvsync", "gcompat",
            "gshadow", "gsoft", "gblur", "gdof", "gparticle", "gmodel", "gstage", "glean", "net", "netname", "netpeer"));
    private static final java.util.Set<String> HOME_ONLY = new java.util.HashSet<>(java.util.Collections.singletonList("autostart"));
    static final String[][] MENU = {{"m_play", "d_play"}, {"m_opts", "d_opts"}, {"m_ach", "d_ach"}, {"m_stats", "d_stats"},
        {"m_files", "d_files"}, {"m_about", "d_about"}, {"m_quit", "d_quit"}};
    static final Map<String, Page> PAGES = new LinkedHashMap<>();
    private static final Map<String, String> SCALES = new HashMap<>(), DEF = new HashMap<>();
    private static final String[] ON_OFF = {"off", "on"}, LMH = {"low", "middle", "high"}, OLMH = {"off", "low", "middle", "high"};

    private static Page page;
    private static Row row(String key, Type type, String pt, String en, String dpt, String den) {
        Row r = new Row(key, type, pt, en, dpt, den);
        page.rows.add(r);
        return r;
    }
    private static void choice(String key, String pt, String en, String dpt, String den, String... vals) { row(key, Type.CHOICE, pt, en, dpt, den).vals = vals; }
    private static void toggle(String key, String pt, String en, String dpt, String den) { row(key, Type.TOGGLE, pt, en, dpt, den); }
    private static void action(String key, String pt, String en, String dpt, String den, String caption) { row(key, Type.ACTION, pt, en, dpt, den).x = caption; }
    private static void text(String key, String pt, String en, String dpt, String den, String empty) { row(key, Type.TEXT, pt, en, dpt, den).x = empty; }
    private static void info(String key, String pt, String en, String dpt, String den, String kind) { row(key, Type.INFO, pt, en, dpt, den).x = kind; }
    private static void range(String key, String pt, String en, String dpt, String den, int min, int max) {
        Row r = row(key, Type.RANGE, pt, en, dpt, den);
        r.min = min; r.max = max;
    }
    private static void page(String id, String title) { page = new Page(title); PAGES.put(id, page); }

    static {
        String[][] sc = {{"s270", "270p · 25%"}, {"s360", "360p · 33%"}, {"s540", "540p · 50%"}, {"s720", "720p · 67%"}, {"s900", "900p · 83%"}, {"s1080", "1080p · 100%"}};
        for (String[] s : sc) SCALES.put(s[0], s[1]);
        /* the app's defaults (X), where they differ from the mock-up's: LauncherBridge's list */
        String[][] def = {{"lang", "auto"}, {"movies", "true"}, {"fps", "off"}, {"autostart", "false"}, {"touch", "true"}, {"hide", "true"},
            {"opacity", "100"}, {"size", "100"}, {"haptics", "true"}, {"letters", "true"}, {"extras", "true"},
            {"net", "true"}, {"netname", ""}, {"netpeer", ""}};
        for (String[] d : def) DEF.put(d[0], d[1]);

        page("gfx", "o_gfx");
        choice("gmode", "MODO", "MODE", "Qualidade: o jogo como no PC. Desempenho: 60 fps em celulares\nmais fracos. Mudar uma opção abaixo o deixa Personalizado.", "Quality: the game as on PC. Performance: 60 fps on weaker phones.\nChanging an option below makes it Custom.", "quality", "balanced", "performance", "custom");
        choice("gdriver", "DRIVER DA GPU", "GPU DRIVER", "Automático: Turnip nas Adreno cujo driver não tem o formato\nde textura do jogo; senão o do celular.", "Automatic: Turnip on Adrenos whose own driver lacks the game's\ntexture format, else the phone's.", "auto", "system", "turnip");
        choice("gframes", "TAXA DE QUADROS", "FRAME RATE", "30: estável em celulares que não chegam a 60. 120: quadros criados entre os do\njogo (tela de 120 Hz; ~8 ms a mais de atraso). A luta fica sempre na velocidade certa.", "30: even on phones that cannot reach 60. 120: frames made between the game's\n(120 Hz panel; ~8 ms more latency). The fight always keeps its speed.", "f60", "f30", "f120");
        choice("gvsync", "VSYNC", "VSYNC", "Ligado: o ritmo da tela, o mais estável. Desligado: um limitador\nde tempo, sem esperar a tela.", "On: the panel's pace, the steadiest. Off: a time limiter,\nnot waiting for the panel.", "on", "off");
        choice("gcompat", "COMPATIBILIDADE DA GPU", "GPU COMPATIBILITY", "Ligue se aparecer chuvisco ou imagem corrompida. Desliga duas\notimizações da GPU (um pouco mais lento).", "Turn on if noise or a garbled picture shows. Turns off two GPU\nspeed-ups (a little slower).", "off", "on");
        choice("scale", "ESCALA DE RESOLUÇÃO", "RESOLUTION SCALE", "Em que resolução o jogo desenha: menor é mais rápido.\nVale na próxima abertura.", "What the game draws at: lower is faster.\nApplies at the next start.", "s270", "s360", "s540", "s720", "s900", "s1080");
        choice("gshadow", "SOMBRAS", "SHADOWS", "As sombras dos personagens.", "The characters' shadows.", OLMH);
        choice("gsoft", "SOMBRAS SUAVES", "SOFT SHADOWS", "Bordas das sombras desfocadas.", "Blurred shadow edges.", OLMH);
        choice("gblur", "DESFOQUE DE MOVIMENTO", "MOTION BLUR", "Desfoque nos golpes rápidos.", "Blur on fast moves.", OLMH);
        choice("gdof", "PROFUNDIDADE DE CAMPO", "DEPTH OF FIELD", "O fundo levemente fora de foco.", "The background slightly out of focus.", ON_OFF);
        choice("gparticle", "EFEITOS", "EFFECTS", "Faíscas, poeira e efeitos de golpe.", "Sparks, dust and hit effects.", LMH);
        choice("gmodel", "PERSONAGENS", "CHARACTERS", "O detalhe dos personagens.", "The characters' detail.", LMH);
        choice("gstage", "CENÁRIOS", "STAGES", "O detalhe dos cenários.", "The stages' detail.", LMH);
        toggle("glean", "LEITURA DE TEXTURAS LEVE", "LEAN TEXTURE READS", "Leitura de texturas mais simples nos shaders\n(mais rápido em GPUs fracas, a mesma imagem).", "Simpler texture reads in the shaders\n(faster on weak GPUs, the same picture).");

        page("game", "o_game");
        choice("lang", "IDIOMA", "LANGUAGE", "O idioma do launcher. Automático segue o aparelho.", "The launcher's language. Automatic follows the device.", "auto", "en", "pt");
        toggle("movies", "VÍDEOS EM ANIME", "ANIME MOVIES", "As aberturas e finais animados do jogo. Desligado: são pulados.", "The game's animated intros and endings. Off: they are skipped.");
        choice("fps", "CONTADOR DE FPS", "FPS COUNTER", "Mostra a taxa de quadros na tela durante o jogo.", "Shows the frame rate on screen while playing.", "off", "simple", "full");
        toggle("autostart", "ABRIR JOGO DIRETAMENTE", "OPEN GAME DIRECTLY", "Abrir o app já inicia o jogo. Pausa e Tela inicial\ntrazem este menu de volta.", "Opening the app starts the game at once.\nPause, then Home screen, brings this menu back.");

        page("ctl", "o_ctl");
        toggle("touch", "CONTROLES NA TELA", "ON-SCREEN CONTROLS", "A alavanca de arcade e os oito botões (jogador 1).", "The arcade lever and the eight buttons (player 1).");
        toggle("hide", "ESCONDER COM CONTROLE", "HIDE WITH A CONTROLLER", "Escondidos enquanto um controle está conectado.", "Hidden while a controller is connected.");
        range("opacity", "OPACIDADE", "OPACITY", "O quanto os botões são transparentes.", "How see-through the buttons are.", 30, 100);
        range("size", "TAMANHO", "SIZE", "O tamanho da alavanca e dos botões.", "How big the lever and the buttons are.", 70, 130);
        action("edit", "POSIÇÃO DOS BOTÕES", "BUTTON POSITIONS", "Arraste a alavanca e os botões para onde ficam os seus dedos.", "Drag the lever and the buttons where your thumbs are.", "edit");
        action("reset", "RESTAURAR POSIÇÕES", "RESET POSITIONS", "Devolve os botões para a posição inicial.", "Put the buttons back where they start.", "reset");
        toggle("extras", "BOTÕES FOCUS E AGARRÃO", "FOCUS AND THROW BUTTONS", "FOCUS aperta MP + MK (Focus Attack, para o dash cancel);\nAGARRÃO aperta LP + LK.", "FOCUS presses MP + MK (Focus Attack, for dash cancels);\nTHROW presses LP + LK.");
        toggle("haptics", "VIBRAÇÃO", "VIBRATION", "Uma vibração curta a cada toque.", "A short vibration on each press.");
        toggle("letters", "LETRAS DO XBOX", "XBOX LETTERS", "Mostra qual botão do Xbox é cada um (X Y RB LB / A B RT LT),\ncomo nas dicas do jogo.", "Show which Xbox button each one is (X Y RB LB / A B RT LT),\nas the game's hints.");

        page("net", "o_net");
        toggle("net", "ONLINE", "ONLINE", "Partidas pela rede com outro aparelho que rode o port\n(Partida Ranqueada, Partida Rápida). Desligado: só offline.",
               "Matches over the network with another device running the port\n(Ranked Match, Quick Match). Off: offline only.");
        text("netname", "NOME NO ONLINE", "ONLINE NAME", "Como o outro jogador vê você no lobby (até 32 letras).\nToque ou confirme para escrever.",
             "How the other player sees you in the lobby (up to 32 letters).\nTap or confirm to type it.", "");
        text("netpeer", "ENDEREÇO DO OUTRO JOGADOR", "OTHER PLAYER'S ADDRESS", "Opcional: o IP do outro aparelho (host ou host:porta).\nVazio: procura sozinho na rede local.",
             "Optional: the other device's IP (host or host:port).\nEmpty: it searches the local network by itself.", "auto");
        info("netip", "ESTE APARELHO", "THIS DEVICE", "Os endereços deste aparelho na rede: digite um deles\ndo outro lado, em Endereço do outro jogador.",
             "This device's addresses on the network: type one of them\non the other side, in Other player's address.", "");

        page("saves", "o_saves");
        action("backup", "FAZER BACKUP DOS SAVES", "BACK UP SAVES", "Seu progresso em um .zip, onde quiser.", "Your progress as a .zip, anywhere.", "save");
        action("restore", "RESTAURAR SAVES", "RESTORE SAVES", "De um .zip de backup.", "From a backup .zip.", "restore");
        info("savedir", "SAVES", "SAVES", "O que o jogo já salvou neste aparelho (a pasta do app).", "What the game has saved on this device (the app's folder).", "");
        action("diag", "SALVAR DIAGNÓSTICO", "SAVE DIAGNOSTICS", "O aparelho, as configurações e os logs em um .zip\npara relatar um erro.", "The device, the settings and the logs in a .zip\nfor a bug report.", "save");

        page("about", "o_about");
        info("version", "VERSÃO", "VERSION", "A versão deste launcher.", "This launcher's version.", "");
        info("gamever", "JOGO", "GAME", "A versão do jogo que os arquivos importados trazem.", "The game version the imported files carry.", "");
        info("repo", "CÓDIGO", "SOURCE", "github.com/BelmanteGu: o código da recompilação. Os arquivos\ndo jogo são seus e nunca vão para o repositório.", "github.com/BelmanteGu: the recompilation's code. The game's\nfiles are yours and never go into the repository.", "GITHUB");

        page("ach", "m_ach");
        info("a_count", "DESBLOQUEADAS", "UNLOCKED", "Lidas do save do jogo neste aparelho.", "Read from the game's save on this device.", "");
        info("a_last", "ÚLTIMA", "LATEST", "A conquista desbloqueada mais recente.", "The most recently unlocked achievement.", "");
        info("a_pack", "PACOTE DE CONQUISTAS", "ACHIEVEMENT PACK", "Nomes, textos e ícones das conquistas, do seu Steam.\nSem ele, só o código de cada uma e nenhum ícone.", "Names, texts and icons of the achievements, from your Steam.\nWithout it, only each one's code and no icon.", "");
        action("a_import", "IMPORTAR PACOTE", "IMPORT PACK", "O .zip feito no PC: tools/achievements_pack.py --zip\n(também aparece no Station-Z, com os ícones).", "The .zip made on the PC: tools/achievements_pack.py --zip\n(Station-Z shows it too, with the icons).", "restore");
        action("a_export", "EXPORTAR", "EXPORT", "As conquistas em um arquivo para outros apps.", "The achievements as a file for other apps.", "save");

        page("stats", "m_stats");
        info("s_time", "TEMPO DE JOGO", "PLAY TIME", "O tempo com o jogo aberto neste aparelho.", "The time with the game open on this device.", "");
        info("s_sessions", "SESSÕES", "SESSIONS", "Quantas vezes o jogo foi aberto.", "How many times the game was opened.", "");
        info("s_avg", "FPS MÉDIO", "AVERAGE FPS", "A taxa de quadros média da última sessão.", "The last session's average frame rate.", "");
        info("s_low", "1% MAIS BAIXO", "1% LOW", "Os quadros mais lentos da última sessão: quanto mais perto\nda média, mais suave.", "The last session's slowest frames: the closer to the\naverage, the smoother.", "");

        page("files", "m_files");
        info("f_dir", "PASTA DO JOGO", "GAME FOLDER", "A pasta da Steam que o launcher lê (sem cópia).", "The Steam folder the launcher reads (no copy).", "");
        info("f_exe", "SSFIV.exe", "SSFIV.exe", "O executável do jogo, que a recompilação traduziu.", "The game's executable, which the recompilation translated.", "");
        info("f_res", "resource", "resource", "Os personagens, cenários, sons e menus.", "The characters, stages, sounds and menus.", "");
        info("f_edition", "VERSÃO DOS ARQUIVOS", "FILES' VERSION", "Completa: a pasta da Steam (16 GB). Reduzida: o pacote de 6 GB,\nsem os trajes extras e com os vídeos recomprimidos.", "Full: the Steam folder (16 GB). Lite: the 6 GB package,\nwithout the extra costumes and with the movies re-encoded.", "");
        info("f_ultra", "ULTRA (dlc/04_ae2)", "ULTRA (dlc/04_ae2)", "A atualização Ultra: personagens e menus novos.", "The Ultra update: new characters and menus.", "");
        action("f_again", "IMPORTAR DE NOVO", "IMPORT AGAIN", "Escolhe outra pasta do jogo.", "Choose another game folder.", "reimport");
        page = null;
    }

    private MenuPages() {}

    static boolean isOpt(String id) { for (String s : OPT) if (s.equals(id)) return true; return false; }

    /** A page's rows; in the game (the pause) without the ones that only matter before it starts. */
    static List<Row> rows(String id, boolean inGame) {
        List<Row> all = PAGES.get(id).rows;
        if (!inGame) return all;
        List<Row> out = new ArrayList<>();
        for (Row r : all) if (!HOME_ONLY.contains(r.key)) out.add(r);
        return out;
    }

    /** The value shown between the arrows; info rows take the host's (info, already upper case where it should be); a
     *  text its own words, or the row's word for empty (AUTOMÁTICO). */
    static String shown(Context c, Row r, Map<String, String> info) {
        String v = Settings.get(c, r.key);
        switch (r.type) {
            case TOGGLE: return MenuText.get(c, v.equals("true") ? "on" : "off");
            case CHOICE: return r.key.equals("scale") ? (SCALES.containsKey(v) ? SCALES.get(v) : v) : MenuText.get(c, v);
            case RANGE: return v + "%";
            case ACTION: return MenuText.get(c, r.x);
            case TEXT: return v.isEmpty() ? (r.x.isEmpty() ? "—" : MenuText.get(c, r.x)) : v;
            default: {
                String s = info == null ? null : info.get(r.key);
                return s != null ? s : !r.x.isEmpty() ? r.x : "—";
            }
        }
    }

    /** Whether the value can still move left, right: the game's < > arrows. */
    static boolean[] bounds(Context c, Row r) {
        String v = Settings.get(c, r.key);
        switch (r.type) {
            case TOGGLE: { boolean on = v.equals("true"); return new boolean[] {on, !on}; }
            case RANGE: { int n = num(v); return new boolean[] {n > r.min, n < r.max}; }
            case CHOICE: { int i = index(r, v); return new boolean[] {i > 0, i < r.vals.length - 1}; }
            default: return new boolean[] {false, false};
        }
    }

    /** Moves a value by d; false when it is already at that end (or the row has no value). */
    static boolean step(Context c, Row r, int d) {
        String v = Settings.get(c, r.key);
        switch (r.type) {
            case TOGGLE: {
                boolean on = v.equals("true");
                if ((d > 0) == on) return false;
                Settings.set(c, r.key, String.valueOf(!on));
                return true;
            }
            case RANGE: {
                int n = num(v), m = Math.max(r.min, Math.min(r.max, n + 5 * d));
                if (m == n) return false;
                Settings.set(c, r.key, String.valueOf(m));
                return true;
            }
            case CHOICE: {
                int i = index(r, v) + d;
                if (i < 0 || i >= r.vals.length) return false;
                Settings.set(c, r.key, r.vals[i]);
                return true;
            }
            default: return false;
        }
    }

    /** X on an Options page: its rows back to the app's defaults (Graphics: the Performance mode, the automatic driver). */
    static void defaults(Context c, String id) {
        if (id.equals("gfx")) { Settings.set(c, "gmode", "performance"); Settings.set(c, "gdriver", "auto"); Settings.set(c, "gframes", "f60"); Settings.set(c, "gvsync", "on"); Settings.set(c, "gcompat", "off"); }
        Page p = PAGES.get(id);
        if (p != null) for (Row r : p.rows) if (DEF.containsKey(r.key)) Settings.set(c, r.key, DEF.get(r.key));
    }

    private static int index(Row r, String v) { for (int i = 0; i < r.vals.length; i++) if (r.vals[i].equals(v)) return i; return 0; }
    private static int num(String v) { try { return Integer.parseInt(v); } catch (NumberFormatException e) { return 0; } }
}
