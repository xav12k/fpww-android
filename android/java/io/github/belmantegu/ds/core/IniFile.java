package io.github.belmantegu.ds.core;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Map;
import java.util.TreeMap;

/**
 * A game's settings file, "key=value" per line (the contract of rex/src/settings.cpp): read whole, written
 * whole through a temporary file and a rename, so the game never reads half a file. Only what the player set
 * is stored. Pure Java (java.io), tested on the JVM.
 */
public final class IniFile {
    private final File file;
    private final String header;

    public IniFile(File file, String header) {
        this.file = file;
        this.header = header;
    }

    public File file() { return file; }

    public synchronized Map<String, String> read() {
        Map<String, String> out = new TreeMap<>();
        if (!file.isFile()) return out;
        try {
            for (String line : Files.readAllLines(file.toPath(), StandardCharsets.UTF_8)) {
                line = line.trim();
                int eq = line.indexOf('=');
                if (line.isEmpty() || line.startsWith("#") || line.startsWith(";") || eq <= 0) continue;
                out.put(line.substring(0, eq).trim(), line.substring(eq + 1).trim());
            }
        } catch (IOException ignored) {
            // an unreadable file reads as empty
        }
        return out;
    }

    public synchronized void write(Map<String, String> values) throws IOException {
        File tmp = new File(file.getPath() + ".tmp");
        if (file.getParentFile() != null) file.getParentFile().mkdirs();
        StringBuilder sb = new StringBuilder("# ").append(header).append('\n');
        for (Map.Entry<String, String> e : values.entrySet()) sb.append(e.getKey()).append('=').append(e.getValue()).append('\n');
        try (FileOutputStream out = new FileOutputStream(tmp)) {
            out.write(sb.toString().getBytes(StandardCharsets.UTF_8));
        }
        if (!tmp.renameTo(file)) throw new IOException("cannot replace " + file);
    }

    public synchronized void put(String key, String value) throws IOException {
        Map<String, String> m = read();
        m.put(key, value.replace('\n', ' ').replace('\r', ' ').trim());
        write(m);
    }

    public synchronized void remove(String key) throws IOException {
        Map<String, String> m = read();
        if (m.remove(key) != null) write(m);
    }
}
