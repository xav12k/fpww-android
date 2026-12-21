// O que do jogo vai para a nuvem (lido do AndroidManifest do jogo): a pasta base do save, os caminhos dentro
// dela que contam (arquivos ou pastas), o que fica de fora e o arquivo (ou pasta) de conquistas. Também o hash do
// conteúdo (para comparar com a nuvem sem depender da data do zip), o zip entregue ao Station-Z, a cópia de
// segurança antes de restaurar e a restauração segura de um zip vindo da nuvem.
package br.com.stationz.cloud;

import android.content.Context;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.os.Bundle;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;

/** O save e as conquistas do jogo e as operações sobre eles. */
public final class SaveFolders {
    /** meta-data com a pasta base do save (obrigatória). */
    public static final String META_SAVE_DIR = "br.com.stationz.cloud.SAVE_DIR";
    /** meta-data opcional: caminhos dentro da base que contam, separados por `;` (sem ele, a base inteira). */
    public static final String META_SAVE_PATHS = "br.com.stationz.cloud.SAVE_PATHS";
    /** meta-data opcional: caminhos dentro da base que ficam de fora, separados por `;`. */
    public static final String META_SAVE_EXCLUDE = "br.com.stationz.cloud.SAVE_EXCLUDE";
    /** meta-data opcional: arquivo JSON de conquistas, ou pasta com os JSON. */
    public static final String META_ACHIEVEMENTS_DIR = "br.com.stationz.cloud.ACHIEVEMENTS_DIR";
    /** Limite do zip compactado, o que vai para a nuvem (o servidor recusa acima de 50 MB). */
    public static final long MAX_BYTES = 50L * 1024 * 1024;
    /**
     * Limite dos arquivos sem compactar (512 MB), nos dois sentidos. Saves costumam compactar muito (os slots de
     * replay do Ultra Street são quase todos zeros); o limite segura um zip malicioso que "explode" ao abrir.
     */
    public static final long MAX_RAW_BYTES = 512L * 1024 * 1024;
    /** Cópias de segurança guardadas antes de restaurar. */
    static final int KEEP_BACKUPS = 3;

    /** Pasta base do save. */
    public final File base;
    /** Caminhos relativos à base que contam (vazio = a base inteira). */
    final List<String> paths;
    /** Caminhos relativos à base que ficam de fora. */
    final List<String> exclude;
    /** Arquivo ou pasta de conquistas (null se o jogo não tiver). */
    public final File achievements;

    SaveFolders(File base, List<String> paths, List<String> exclude, File achievements) {
        this.base = base;
        this.paths = paths;
        this.exclude = exclude;
        this.achievements = achievements;
    }

    /**
     * Lê do AndroidManifest do jogo. Caminhos aceitos para a base e as conquistas: `files:x` (pasta interna do
     * jogo), `external:x` (Android/data/&lt;pacote&gt;/files/x) ou um caminho absoluto.
     *
     * @return a configuração, ou null se o jogo não declarou `SAVE_DIR`.
     */
    public static SaveFolders fromManifest(Context context) {
        try {
            ApplicationInfo info = context.getPackageManager()
                .getApplicationInfo(context.getPackageName(), PackageManager.GET_META_DATA);
            Bundle meta = info.metaData;
            if (meta == null || meta.getString(META_SAVE_DIR) == null) return null;
            String ach = meta.getString(META_ACHIEVEMENTS_DIR);
            return new SaveFolders(resolve(context, meta.getString(META_SAVE_DIR)),
                split(meta.getString(META_SAVE_PATHS)), split(meta.getString(META_SAVE_EXCLUDE)),
                ach == null ? null : resolveFirst(context, ach));
        } catch (PackageManager.NameNotFoundException e) {
            return null;
        }
    }

    /**
     * Vários caminhos separados por `;`: o primeiro que existir. Serve para o jogo que grava o mesmo arquivo em
     * lugares diferentes conforme a permissão (ex.: `documents:` com acesso a todos os arquivos, senão `external:`).
     *
     * @return o primeiro que existe agora, ou o primeiro da lista se nenhum existir.
     */
    static File resolveFirst(Context context, String specs) {
        File first = null;
        for (String spec : specs.split(";")) {
            String t = spec.trim();
            if (t.isEmpty()) continue;
            File f = resolve(context, t);
            if (f.exists()) return f;
            if (first == null) first = f;
        }
        return first;
    }

    /** Resolve `files:`, `external:`, `documents:` (a pasta pública Documents) ou caminho absoluto. */
    static File resolve(Context context, String spec) {
        if (spec.startsWith("files:")) return new File(context.getFilesDir(), spec.substring(6));
        if (spec.startsWith("documents:")) {
            return new File(android.os.Environment.getExternalStoragePublicDirectory(
                android.os.Environment.DIRECTORY_DOCUMENTS), spec.substring(10));
        }
        if (spec.startsWith("external:")) {
            File root = context.getExternalFilesDir(null);
            if (root == null) root = context.getFilesDir();
            return new File(root, spec.substring(9));
        }
        return new File(spec);
    }

    /** Lista separada por `;`, sem vazios, sem `/` nas pontas e sem `..`. */
    static List<String> split(String raw) {
        List<String> out = new ArrayList<>();
        if (raw == null) return out;
        for (String p : raw.split(";")) {
            String t = p.trim().replaceAll("^/+|/+$", "");
            if (!t.isEmpty() && !Arrays.asList(t.split("/")).contains("..")) out.add(t);
        }
        return out;
    }

    /** Se o caminho relativo [rel] está fora (ele ou uma pasta acima dele em `SAVE_EXCLUDE`). */
    boolean excluded(String rel) {
        for (String e : exclude) if (rel.equals(e) || rel.startsWith(e + "/")) return true;
        return false;
    }

    /** Se o caminho relativo [rel] conta (dentro de algum `SAVE_PATHS`, ou tudo se a lista for vazia). */
    boolean included(String rel) {
        if (excluded(rel)) return false;
        if (paths.isEmpty()) return true;
        for (String p : paths) if (rel.equals(p) || rel.startsWith(p + "/")) return true;
        return false;
    }

    /** Arquivos que entram no zip: {nome no zip, caminho}. `save/<relativo>` e `achievements/<json>`, em ordem. */
    List<String[]> entries() {
        List<String[]> out = new ArrayList<>();
        if (paths.isEmpty()) collectSave(base, "", out);
        else for (String p : paths) collectSave(new File(base, p), p, out);
        for (File f : achievementFiles()) out.add(new String[] {"achievements/" + f.getName(), f.getAbsolutePath()});
        Collections.sort(out, (a, b) -> a[0].compareTo(b[0]));
        return out;
    }

    private void collectSave(File f, String rel, List<String[]> out) {
        if (!rel.isEmpty() && excluded(rel)) return;
        if (f.isDirectory()) {
            File[] kids = f.listFiles();
            if (kids == null) return;
            for (File k : kids) collectSave(k, rel.isEmpty() ? k.getName() : rel + "/" + k.getName(), out);
        } else if (f.isFile() && !f.getName().endsWith(".stationz-tmp")) {
            out.add(new String[] {"save/" + rel, f.getAbsolutePath()});
        }
    }

    /** Os JSON de conquistas (o arquivo, ou os `.json` da pasta; ícones e outros arquivos não). */
    List<File> achievementFiles() {
        List<File> out = new ArrayList<>();
        if (achievements == null) return out;
        if (achievements.isFile()) {
            out.add(achievements);
        } else {
            File[] files = achievements.listFiles();
            if (files != null) {
                for (File f : files) {
                    if (f.isFile() && f.getName().toLowerCase().endsWith(".json") && f.length() <= 512 * 1024) out.add(f);
                }
            }
        }
        return out;
    }

    /**
     * Hash SHA-256 do conteúdo (nomes e bytes, em ordem). O mesmo conteúdo dá o mesmo hash em qualquer
     * aparelho. Null se não houver nenhum arquivo de save (só conquistas não conta como save).
     */
    String contentHash() throws IOException {
        List<String[]> list = entries();
        boolean hasSave = false;
        for (String[] e : list) if (e[0].startsWith("save/")) hasSave = true;
        if (!hasSave) return null;
        MessageDigest md = sha256();
        byte[] buf = new byte[64 * 1024];
        for (String[] e : list) {
            md.update(e[0].getBytes("UTF-8"));
            md.update((byte) 0);
            try (InputStream in = new FileInputStream(e[1])) {
                int n;
                while ((n = in.read(buf)) > 0) md.update(buf, 0, n);
            }
            md.update((byte) 0);
        }
        return hex(md.digest());
    }

    /** Data da última mudança (ms) entre os arquivos de save, ou 0. */
    long lastModified() {
        long max = 0;
        for (String[] e : entries()) if (e[0].startsWith("save/")) max = Math.max(max, new File(e[1]).lastModified());
        return max;
    }

    /** Escreve o zip em [out]. */
    void zipTo(OutputStream out) throws IOException {
        byte[] buf = new byte[64 * 1024];
        long raw = 0;
        CountingOutputStream counted = new CountingOutputStream(out);
        try (ZipOutputStream zip = new ZipOutputStream(counted)) {
            // Compressão máxima: o save é pequeno, o tempo extra é pouco e cada byte a menos é custo a menos.
            zip.setLevel(java.util.zip.Deflater.BEST_COMPRESSION);
            for (String[] e : entries()) {
                zip.putNextEntry(new ZipEntry(e[0]));
                try (InputStream in = new FileInputStream(e[1])) {
                    int n;
                    while ((n = in.read(buf)) > 0) {
                        raw += n;
                        if (raw > MAX_RAW_BYTES) throw new IOException("save maior que 512 MB sem compactar");
                        zip.write(buf, 0, n);
                        if (counted.count > MAX_BYTES) throw new IOException("save compactado maior que 50 MB");
                    }
                }
                zip.closeEntry();
            }
            zip.finish();
            if (counted.count > MAX_BYTES) throw new IOException("save compactado maior que 50 MB");
        }
    }

    /** Conta os bytes escritos (o tamanho do zip compactado). */
    private static final class CountingOutputStream extends java.io.FilterOutputStream {
        long count;

        CountingOutputStream(OutputStream out) {
            super(out);
        }

        @Override
        public void write(int b) throws IOException {
            out.write(b);
            count++;
        }

        @Override
        public void write(byte[] b, int off, int len) throws IOException {
            out.write(b, off, len);
            count += len;
        }
    }

    /**
     * Guarda o save atual num zip em [dir] antes de restaurar (ficam os 3 mais novos). O jogo pode usar a cópia
     * para somar conquistas (uma restauração não deve tirar conquista já ganha).
     *
     * @return o zip criado, ou null se não havia save.
     */
    File backup(File dir) throws IOException {
        if (contentHash() == null) return null;
        dir.mkdirs();
        File zip = new File(dir, "antes-da-nuvem-" + System.currentTimeMillis() + ".zip");
        try (OutputStream out = new FileOutputStream(zip)) {
            zipTo(out);
        }
        File[] all = dir.listFiles((d, name) -> name.startsWith("antes-da-nuvem-") && name.endsWith(".zip"));
        if (all != null && all.length > KEEP_BACKUPS) {
            Arrays.sort(all, (a, b) -> b.getName().compareTo(a.getName()));
            for (int i = KEEP_BACKUPS; i < all.length; i++) //noinspection ResultOfMethodCallIgnored
                all[i].delete();
        }
        return zip;
    }

    /**
     * Troca o save pelo do zip [in]. Extrai primeiro numa pasta temporária (um zip quebrado não mexe no save
     * atual), recusa nomes que saiam da base ou que não contem, e só então apaga os arquivos que contam (o que
     * está em `SAVE_EXCLUDE` fica) e põe os novos. As conquistas do zip voltam para o lugar delas.
     */
    void restoreFrom(InputStream in, File tempRoot) throws IOException {
        File tmp = new File(tempRoot, "stationz_restore");
        deleteTree(tmp);
        List<String> saveFiles = new ArrayList<>();
        List<String> achFiles = new ArrayList<>();
        long total = 0;
        byte[] buf = new byte[64 * 1024];
        try (ZipInputStream zip = new ZipInputStream(in)) {
            ZipEntry e;
            while ((e = zip.getNextEntry()) != null) {
                if (e.isDirectory()) continue;
                String name = e.getName();
                if (!safeEntryName(name)) throw new IOException("nome inválido no zip: " + name);
                File dest = new File(tmp, name);
                if (!dest.getCanonicalPath().startsWith(tmp.getCanonicalPath() + File.separator)) {
                    throw new IOException("nome inválido no zip: " + name);
                }
                if (name.startsWith("save/")) {
                    String rel = name.substring(5);
                    if (!included(rel)) continue; // fora do que o jogo declarou: ignora
                    saveFiles.add(rel);
                } else if (name.startsWith("achievements/") && name.indexOf('/', 13) < 0) {
                    achFiles.add(name.substring(13));
                } else {
                    continue;
                }
                File parent = dest.getParentFile();
                if (parent != null) parent.mkdirs();
                try (OutputStream out = new FileOutputStream(dest)) {
                    int n;
                    while ((n = zip.read(buf)) > 0) {
                        total += n;
                        if (total > MAX_RAW_BYTES) throw new IOException("zip maior que 512 MB aberto");
                        out.write(buf, 0, n);
                    }
                }
            }
        }
        if (saveFiles.isEmpty()) {
            deleteTree(tmp);
            throw new IOException("zip sem save");
        }
        // Tira o save atual (só o que conta) e põe o da nuvem.
        for (String[] cur : entries()) if (cur[0].startsWith("save/")) //noinspection ResultOfMethodCallIgnored
            new File(cur[1]).delete();
        // O destino final também é conferido contra a base (não só a pasta temporária).
        String baseCanon = base.getCanonicalPath() + File.separator;
        for (String rel : saveFiles) {
            if (!new File(base, rel).getCanonicalPath().startsWith(baseCanon)) {
                deleteTree(tmp);
                throw new IOException("nome inválido no zip: save/" + rel);
            }
        }
        for (String rel : saveFiles) move(new File(tmp, "save/" + rel), new File(base, rel));
        for (String name : achFiles) {
            if (achievements == null) continue;
            // `ACHIEVEMENTS_DIR` apontando para um .json é o arquivo; senão é a pasta.
            File target = achievements.getName().toLowerCase().endsWith(".json") ? achievements
                : new File(achievements, name);
            move(new File(tmp, "achievements/" + name), target);
        }
        deleteTree(tmp);
    }

    /**
     * Se [name] é um nome de entrada aceitável num zip de save: relativo (não começa com `/` nem `\\`, sem letra
     * de unidade), sem `\\` e sem nenhum trecho `.` ou `..`. Recusa o "zip slip" (um arquivo gravado fora da pasta).
     */
    static boolean safeEntryName(String name) {
        if (name == null || name.isEmpty() || name.startsWith("/") || name.indexOf('\\') >= 0 || name.indexOf(':') >= 0) {
            return false;
        }
        for (String part : name.split("/", -1)) {
            if (part.equals("..") || part.equals(".")) return false;
        }
        return true;
    }

    /** Move [from] para [to] (criando a pasta); copia se o rename falhar (outro sistema de arquivos). */
    private static void move(File from, File to) throws IOException {
        File parent = to.getParentFile();
        if (parent != null) parent.mkdirs();
        if (from.renameTo(to)) return;
        File part = new File(to.getPath() + ".stationz-tmp");
        try (InputStream in = new FileInputStream(from); OutputStream out = new FileOutputStream(part)) {
            byte[] buf = new byte[64 * 1024];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
        }
        if (!part.renameTo(to)) throw new IOException("não consegui gravar " + to);
    }

    /**
     * Junta os JSON de conquistas numa lista só: `{"conquistas": [...]}`. Aceita em cada arquivo
     * `{"conquistas": [...]}`, `{"achievements": [...]}` ou a lista direto. Null sem conquistas configuradas.
     */
    String achievementsJson() {
        if (achievements == null) return null;
        JSONArray all = new JSONArray();
        for (File f : achievementFiles()) {
            try {
                String text = read(f).trim();
                JSONArray list = text.startsWith("[") ? new JSONArray(text) : listOf(new JSONObject(text));
                for (int i = 0; i < list.length(); i++) all.put(list.get(i));
            } catch (Exception ignored) {
                // Arquivo pela metade (o jogo ainda escrevendo): fica para a próxima.
            }
        }
        try {
            return new JSONObject().put("conquistas", all).toString();
        } catch (Exception e) {
            return null;
        }
    }

    private static JSONArray listOf(JSONObject o) {
        JSONArray a = o.optJSONArray("conquistas");
        if (a == null) a = o.optJSONArray("achievements");
        return a == null ? new JSONArray() : a;
    }

    static String read(File f) throws IOException {
        try (InputStream in = new FileInputStream(f)) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) out.write(buf, 0, n);
            return out.toString("UTF-8");
        }
    }

    static void deleteTree(File f) {
        File[] kids = f.listFiles();
        if (kids != null) for (File k : kids) deleteTree(k);
        //noinspection ResultOfMethodCallIgnored
        f.delete();
    }

    static MessageDigest sha256() {
        try {
            return MessageDigest.getInstance("SHA-256");
        } catch (Exception e) {
            throw new IllegalStateException(e);
        }
    }

    static String hex(byte[] bytes) {
        StringBuilder sb = new StringBuilder();
        for (byte b : bytes) sb.append(String.format("%02x", b));
        return sb.toString();
    }
}
