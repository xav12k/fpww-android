package io.github.belmantegu.usfivpc;

import android.content.Context;

import java.util.HashMap;
import java.util.Locale;
import java.util.Map;

/**
 * The launcher's texts in English and Portuguese (the mockup's), switched at once by Options, Game, Language
 * (Automatic follows the phone). Kept here and not in res/values so the switch needs no restart.
 */
final class Texts {
    private static final Map<String, String> EN = new HashMap<>(), PT = new HashMap<>();

    private static void t(String key, String en, String pt) { EN.put(key, en); PT.put(key, pt); }

    static {
        t("channel", "YouTube channel", "Canal no YouTube");
        t("ready", "Game ready", "Jogo pronto");
        t("missing", "Game files not found", "Arquivos do jogo não encontrados");
        t("meta", "PC • Steam • %1$s files • %2$.1f GB", "PC • Steam • %1$s arquivos • %2$.1f GB");
        t("metaShort", "PC • Steam", "PC • Steam");
        t("metaMissing", "Copy the Steam folder to the phone, or import a .zip", "Copie a pasta da Steam para o celular, ou importe um .zip");
        t("confirm", "CONFIRM", "CONFIRMAR");
        t("back", "BACK", "VOLTAR");
        t("tab", "TAB", "ABA");
        t("version", "Version %s", "Versão %s");
        t("play", "PLAY", "JOGAR");
        t("options", "OPTIONS", "OPÇÕES");
        t("stats", "STATISTICS", "ESTATÍSTICAS");
        t("files", "GAME FILES", "ARQUIVOS DO JOGO");
        t("quit", "QUIT", "SAIR");
        t("dplay", "Fight! Starts the game from your own Steam copy.", "Lute! Inicia o jogo a partir da sua própria cópia da Steam.");
        t("doptions", "The app's settings: movies, frame counter, touch controls and saves.", "As configurações do app: vídeos, contador de quadros, controles na tela e saves.");
        t("dstats", "Play time, sessions and the frame rate of your last fights.", "Tempo de jogo, sessões e a taxa de quadros das suas últimas lutas.");
        t("dfiles", "Import a .zip of the game folder into the app.", "Importa um .zip da pasta do jogo para dentro do app.");
        t("dquit", "Close the app.", "Fecha o app.");
        t("dcreator", "Projeto Belmante on YouTube: the port and its progress.", "Projeto Belmante no YouTube: o port e o seu andamento.");
        t("openTitle", "Open YouTube", "Abrir o YouTube");
        t("openMsg", "This opens youtube.com/@belmante in the YouTube app or your browser. Continue?", "Isto abre youtube.com/@belmante no app do YouTube ou no navegador. Continuar?");
        t("openYes", "Open", "Abrir");
        t("cancel", "Cancel", "Cancelar");
        t("close", "Close", "Fechar");
        t("ok", "OK", "OK");
        t("locked", "Choose the game first", "Escolha o jogo primeiro");
        t("optTitle", "Options", "Opções");
        t("game", "Game", "Jogo");
        t("controls", "Controls", "Controles");
        t("about", "About", "Sobre");
        t("on", "On", "Ligado");
        t("off", "Off", "Desligado");
        t("simple", "Simple", "Simples");
        t("full", "Full", "Completo");
        t("auto", "Automatic", "Automático");
        t("en", "English", "English");
        t("pt", "Português", "Português");
        t("graphics", "Graphics", "Gráficos");
        t("quality", "Quality", "Qualidade");
        t("balanced", "Balanced", "Equilibrado");
        t("performance", "Performance", "Desempenho");
        t("custom", "Custom", "Personalizado");
        t("system", "Phone's", "Do celular");
        t("turnip", "Turnip", "Turnip");
        t("low", "Low", "Baixo");
        t("middle", "Medium", "Médio");
        t("high", "High", "Alto");
        t("s270", "270p · 25%", "270p · 25%");
        t("s360", "360p · 33%", "360p · 33%");
        t("s540", "540p · 50%", "540p · 50%");
        t("s720", "720p · 67%", "720p · 67%");
        t("s900", "900p · 83%", "900p · 83%");
        t("s1080", "1080p · 100%", "1080p · 100%");
        t("choose", "Choose", "Escolher");
        t("save", "Save", "Salvar");
        t("restore", "Restore", "Restaurar");
        t("edit", "Edit", "Editar");
        t("reset", "Reset", "Restaurar");
        t("drag", "Drag to move", "Arraste para mover");
        t("restartBadge", "RESTART", "REINICIAR");
        t("pauseTitle", "Pause", "Pausa");
        t("resume", "RESUME", "CONTINUAR");
        t("poptions", "OPTIONS", "OPÇÕES");
        t("pedit", "BUTTON POSITIONS", "POSIÇÃO DOS BOTÕES");
        t("prestart", "RESTART TO APPLY", "REINICIAR PARA APLICAR");
        t("phome", "HOME SCREEN", "TELA INICIAL");
        t("dresume", "Back to the fight.", "Volta para a luta.");
        t("dpoptions", "The settings that apply while playing.", "As configurações que valem durante o jogo.");
        t("dpedit", "Drag the touch buttons where your thumbs are.", "Arraste os botões de toque para onde ficam os seus dedos.");
        t("dprestart", "Restarts the game with the changed settings (resolution, movies).", "Reinicia o jogo com as configurações alteradas (resolução, vídeos).");
        t("dphome", "Closes the game and goes back to the launcher.", "Fecha o jogo e volta para o launcher.");
        t("statsTitle", "STATISTICS", "ESTATÍSTICAS");
        t("playtime", "Play time", "Tempo de jogo");
        t("sessions", "Sessions", "Sessões");
        t("avg", "Average · fps", "Média · fps");
        t("low", "1% low · fps", "1% mais baixo · fps");
        t("fpsGraph", "Frame rate, last session", "Taxa de quadros, última sessão");
        t("noData", "Play a fight: the numbers come from the game's own frame log.", "Jogue uma luta: os números vêm do registro de quadros do próprio jogo.");
        t("filesSay", "Pick a .zip of the game folder", "Escolha um .zip da pasta do jogo");
        t("folderSet", "Game folder set", "Pasta do jogo definida");
        t("searching", "Looking for the game's folder…", "Procurando a pasta do jogo…");
        t("pickInside", "Not found by itself: open the game's folder (the one with SSFIV.exe) and choose it. Android does not allow the storage's root or Download itself.",
                "Não achei sozinho: entre na pasta do jogo (a que tem o SSFIV.exe) e escolha ela. O Android não deixa escolher a raiz nem a pasta Download.");
        t("allowFiles", "Allow \"access to all files\" (the game folder is read where it is), then come back", "Permita \"acesso a todos os arquivos\" (a pasta é lida onde está) e volte");
        t("notGame", "SSFIV.exe was not found. Pick the game's own folder (Super Street Fighter IV - Arcade Edition), or a .zip of it.", "O SSFIV.exe não foi encontrado. Escolha a própria pasta do jogo (Super Street Fighter IV - Arcade Edition), ou um .zip dela.");
        t("space", "not enough space: %1$.1f GB free needed, the phone has %2$.1f GB", "espaço insuficiente: precisa de %1$.1f GB livres, o celular tem %2$.1f GB");
        t("busyCopy", "Extracting the game files…", "Extraindo os arquivos do jogo…");
        t("busyInstall", "Installing the game…", "Instalando o jogo…");
        t("busyBackup", "Backing up saves…", "Copiando os saves…");
        t("busyRestore", "Restoring saves…", "Restaurando os saves…");
        t("importFailed", "Import failed: %s", "A importação falhou: %s");
        t("noSaves", "No saves yet: play first", "Nenhum save ainda: jogue primeiro");
        t("saved", "Saves backed up", "Saves copiados");
        t("restored", "Saves restored", "Saves restaurados");
        t("confirmRestore", "Replace the saves in this app with the ones in the backup? The current progress will be lost.", "Substituir os saves do app pelos do backup? O progresso atual será perdido.");
        t("savesNone", "No save yet", "Nenhum save ainda");
        t("savesSummary", "%1$d files · %2$.0f KB", "%1$d arquivos · %2$.0f KB");
        t("diagSaved", "Diagnostics saved", "Diagnóstico salvo");
        t("diagFailed", "Could not save: %s", "Não foi possível salvar: %s");
        t("layoutReset", "Buttons back where they start", "Botões de volta à posição inicial");
        t("layoutSaved", "Button positions saved", "Posições dos botões salvas");
        t("autostartFailed", "The last start went wrong, so the home screen is back.", "A última abertura falhou, então a tela inicial voltou.");
        /* the launcher in the game's look (LauncherActivity, LauncherHost): its own texts are in MenuText */
        t("artMaking", "PREPARING THE GAME'S PICTURES… %1$d / %2$d", "PREPARANDO AS IMAGENS DO JOGO… %1$d / %2$d");
        t("artFailed", "THE GAME'S PICTURES COULD NOT BE MADE: %s", "NÃO FOI POSSÍVEL PREPARAR AS IMAGENS DO JOGO: %s");
        t("allowShort", "Allow \"access to all files\", then come back", "Permita \"acesso a todos os arquivos\" e volte");
        t("editionFull", "Full game (16 GB): everything is there", "Jogo completo (16 GB): tudo disponível");
        t("editionLite", "This is the lite version of the game (about 6 GB). Compared with the full Steam folder (16 GB) it lacks:\n\n• the extra costume packs: there is no costume choice on the character select (alternate costumes do not show; an online opponent in one shows in a costume you have)\n• the original movie quality: the movies are re-encoded, smaller\n\nEverything else is the same: the 44 characters, the stages, every mode, online and achievements.",
                "Esta é a versão reduzida do jogo (cerca de 6 GB). Comparada com a pasta completa da Steam (16 GB), ela não tem:\n\n• os pacotes de trajes extras: não há escolha de traje na seleção de personagem (os trajes alternativos não aparecem; um adversário online com um deles aparece com um traje que você tem)\n• os vídeos na qualidade original: estão recomprimidos, menores\n\nTodo o resto é igual: os 44 personagens, os cenários, todos os modos, o online e as conquistas.");
        t("editionNoUltra", "This folder has no Ultra DLC (dlc/04_ae2): the game needs Ultra Street Fighter IV. Copy the folder again with the Ultra update installed on Steam.",
                "Essa pasta não tem a DLC Ultra (dlc/04_ae2): o jogo precisa do Ultra Street Fighter IV. Copie a pasta de novo, com a atualização Ultra instalada na Steam.");
        t("wrongExe", "This SSFIV.exe is another version: the port needs the one from Steam, updated (Ultra Street Fighter IV, 2015). Copy the folder from your Steam installation again.",
                "Esse SSFIV.exe é de outra versão: o port precisa do executável da Steam, atualizado (Ultra Street Fighter IV, de 2015). Copie de novo a pasta da sua instalação da Steam.");
        t("notGameShort", "No SSFIV.exe in that folder", "Essa pasta não tem o SSFIV.exe");
        t("achNone", "No achievements file yet: play once", "Ainda sem arquivo de conquistas: jogue uma vez");
        t("achSaved", "Achievements saved", "Conquistas salvas");
        t("achPackDone", "Achievement pack imported: %d icons", "Pacote de conquistas importado: %d ícones");
        t("achPackOther", "This is not Ultra Street Fighter IV's achievement pack (tools/achievements_pack.py --zip)",
                "Este não é o pacote de conquistas do Ultra Street Fighter IV (tools/achievements_pack.py --zip)");
        t("achPackBig", "The pack is too big (more than 64 MB)", "O pacote é grande demais (mais de 64 MB)");
        t("achPackYes", "IMPORTED", "IMPORTADO");
        t("achPackNo", "NOT IMPORTED", "NÃO IMPORTADO");
    }

    static final String PREFS = "usfiv_app", KEY_LANG = "lang";

    /** "en" or "pt": the chosen language, or the phone's when Automatic. */
    static String lang(Context c) {
        String v = c.getSharedPreferences(PREFS, Context.MODE_PRIVATE).getString(KEY_LANG, "auto");
        if (v.equals("en") || v.equals("pt")) return v;
        return Locale.getDefault().getLanguage().equals("pt") ? "pt" : "en";
    }

    static String get(Context c, String key) {
        String s = (lang(c).equals("pt") ? PT : EN).get(key);
        return s != null ? s : key;
    }

    static String f(Context c, String key, Object... args) { return String.format(Locale.ROOT, get(c, key), args); }
}
