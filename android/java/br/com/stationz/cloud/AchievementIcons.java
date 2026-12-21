// Ícones locais das conquistas: o jogo costuma guardar a imagem de cada conquista numa pasta dele, que o app
// Station-Z não consegue ler (Android 11+). Esta classe acha, no arquivo de conquistas, a imagem local de cada
// uma (`imagem_local`, ou `imagem` quando não é link https; caminho absoluto ou relativo à pasta do JSON) e monta um
// zip `<id da conquista>.<extensão>` para entregar ao app, que mostra os ícones na tela de conquistas.
// Os ícones ficam só no celular: nada disso sobe para a nuvem. Imagens grandes (mais de 256 KB) ficam de fora.
package br.com.stationz.cloud;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

final class AchievementIcons {
    /** Maior ícone aceito (o app recusa acima disso). */
    static final long MAX_ICON = 256 * 1024;

    private AchievementIcons() {}

    /**
     * Imagens locais das conquistas dos arquivos [jsonFiles]: id → arquivo. Ignora links, arquivos que não existem,
     * extensões que não são de imagem e ids fora do formato aceito.
     */
    static Map<String, File> find(List<File> jsonFiles) {
        Map<String, File> out = new LinkedHashMap<>();
        for (File json : jsonFiles) {
            try {
                String text = new String(readAll(json), "UTF-8").trim();
                JSONArray list = text.startsWith("[") ? new JSONArray(text) : listOf(new JSONObject(text));
                if (list == null) continue;
                for (int i = 0; i < list.length() && i < 500; i++) {
                    JSONObject a = list.optJSONObject(i);
                    if (a == null) continue;
                    String id = a.optString("id", "");
                    if (!id.matches("[A-Za-z0-9_.:-]{1,64}")) continue;
                    File img = local(json.getParentFile(), a.optString("imagem_local", ""));
                    if (img == null) img = local(json.getParentFile(), a.optString("imagem", a.optString("image", "")));
                    if (img != null) out.put(id, img);
                }
            } catch (Exception ignored) {
                // Um arquivo quebrado não impede os outros.
            }
        }
        return out;
    }

    private static JSONArray listOf(JSONObject o) {
        JSONArray a = o.optJSONArray("conquistas");
        return a != null ? a : o.optJSONArray("achievements");
    }

    /** O arquivo de imagem de [path] (absoluto ou relativo a [base]); null se for link, não existir ou for grande. */
    private static File local(File base, String path) {
        if (path == null || path.isEmpty() || path.equals("null") || path.contains("://")) return null;
        File f = new File(path);
        if (!f.isAbsolute() && base != null) f = new File(base, path);
        String ext = extension(f.getName());
        if (ext == null || !f.isFile() || f.length() > MAX_ICON) return null;
        return f;
    }

    /** Bytes do arquivo [f] (arquivos de conquistas são pequenos; até 512 KB). */
    private static byte[] readAll(File f) throws IOException {
        if (f.length() > 512 * 1024) throw new IOException("grande demais");
        try (InputStream in = new FileInputStream(f)) {
            java.io.ByteArrayOutputStream b = new java.io.ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            for (int n; (n = in.read(buf)) > 0; ) b.write(buf, 0, n);
            return b.toByteArray();
        }
    }

    /** Extensão de imagem aceita (jpg, jpeg, png, webp), em minúsculas, ou null. */
    static String extension(String name) {
        int dot = name.lastIndexOf('.');
        if (dot < 0) return null;
        String ext = name.substring(dot + 1).toLowerCase(Locale.ROOT);
        return ext.equals("jpg") || ext.equals("jpeg") || ext.equals("png") || ext.equals("webp") ? ext : null;
    }

    /** Escreve o zip `<id>.<ext>` das [icons] em [out] (sem compressão: imagens já são comprimidas). */
    static void zipTo(Map<String, File> icons, OutputStream out) throws IOException {
        byte[] buf = new byte[16 * 1024];
        try (ZipOutputStream zip = new ZipOutputStream(out)) {
            zip.setLevel(java.util.zip.Deflater.NO_COMPRESSION);
            for (Map.Entry<String, File> e : icons.entrySet()) {
                zip.putNextEntry(new ZipEntry(e.getKey() + "." + extension(e.getValue().getName())));
                try (InputStream in = new FileInputStream(e.getValue())) {
                    int n;
                    while ((n = in.read(buf)) > 0) zip.write(buf, 0, n);
                }
                zip.closeEntry();
            }
        }
    }
}
