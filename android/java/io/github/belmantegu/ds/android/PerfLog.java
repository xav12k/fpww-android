package io.github.belmantegu.ds.android;

import io.github.belmantegu.ds.core.*;

import android.content.Context;
import android.content.SharedPreferences;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;

/**
 * The game's frame statistics, read from its own log (no native code). The game prints a [perf] line every ~2 s
 * under its Android log tag (the manifest's "perfTag"); an app can read its own log, so a worker thread runs
 * `logcat` filtered to that tag while the game is up. It keeps the last lines for the FPS counter (FpsOverlay reads
 * their text), one record per window and the session's raw lines (for the diagnostics report), and saves the
 * session (SessionStats: average, 1% low, worst, GPU, scale, a graph) into a history when the game leaves the
 * screen. Play time and sessions add up in the same preferences ("<game id>_stats").
 */
public final class PerfLog {
    private static final Object LOCK = new Object();
    private static final ArrayDeque<String> tail = new ArrayDeque<>();
    private static final ArrayDeque<String> lines = new ArrayDeque<>();
    private static final List<float[]> windows = new ArrayList<>();
    private static final FpsStats parser = new FpsStats();
    private static final int LINES_MAX = 600;
    private static Thread thread;
    private static Process proc;
    private static long sessionStart, sessionSeconds;
    private static volatile Runnable firstWindow;

    private PerfLog() {}

    /** Called once, on the reader thread, when the session's first [perf] window arrives (the game draws frames). */
    public static void onFirstWindow(Runnable r) { firstWindow = r; }

    public static void start(final String tag) {
        synchronized (LOCK) {
            if (thread != null || tag == null || tag.isEmpty()) return;
            thread = new Thread(() -> {
                try {
                    Process p = new ProcessBuilder("logcat", "-v", "brief", "-T", "1", tag + ":I", "*:S").redirectErrorStream(true).start();
                    synchronized (LOCK) { proc = p; }
                    try (BufferedReader r = new BufferedReader(new InputStreamReader(p.getInputStream()))) {
                        String line;
                        while ((line = r.readLine()) != null) add(line);
                    }
                } catch (Exception e) {
                    android.util.Log.w("DsPerfLog", "log reader stopped", e);
                }
            }, "PerfLog");
            thread.setDaemon(true);
            thread.start();
        }
    }

    public static void stop() {
        synchronized (LOCK) {
            if (proc != null) proc.destroy();
            proc = null;
            thread = null;
        }
    }

    private static void add(String line) {
        Runnable first = null;
        synchronized (LOCK) {
            tail.addLast(line);
            while (tail.size() > 8) tail.removeFirst();
            if (line.contains("[perf]") || line.contains("[pace]")) {
                lines.addLast(line);
                while (lines.size() > LINES_MAX) lines.removeFirst();
            }
            if (parser.feed(line)) {
                windows.add(SessionStats.window(parser));
                if (windows.size() == 1) first = firstWindow;
            }
        }
        if (first != null) first.run();
    }

    /** The last lines of the log, for FpsOverlay (it takes the newest [perf] window in them). */
    public static String tailText() {
        synchronized (LOCK) {
            StringBuilder sb = new StringBuilder();
            for (String s : tail) sb.append(s).append('\n');
            return sb.toString();
        }
    }

    // ---- The session ----

    private static SharedPreferences prefs(Context c) {
        return c.getApplicationContext().getSharedPreferences(DsConfig.theme().id + "_stats", Context.MODE_PRIVATE);
    }

    public static void sessionStarted(Context c) {
        SharedPreferences p = prefs(c);
        p.edit().putLong("sessions", p.getLong("sessions", 0) + 1).apply();
        synchronized (LOCK) {
            sessionStart = System.currentTimeMillis();
            sessionSeconds = 0;
            windows.clear();
            lines.clear();
        }
    }

    public static void addPlayTime(Context c, long seconds) {
        if (seconds <= 0) return;
        SharedPreferences p = prefs(c);
        p.edit().putLong("playtime", p.getLong("playtime", 0) + seconds).apply();
        synchronized (LOCK) { sessionSeconds += seconds; }
    }

    /** Puts this session (so far) at the head of the history; called whenever the game leaves the screen. */
    public static void saveSession(Context c) {
        SessionStats.Session s;
        String raw;
        synchronized (LOCK) {
            if (sessionStart == 0) return;
            s = SessionStats.summarize(new ArrayList<>(windows), sessionStart, sessionSeconds);
            raw = String.join("\n", lines);
        }
        SharedPreferences p = prefs(c);
        List<SessionStats.Session> history = SessionStats.parseHistory(p.getString("history", ""));
        for (int i = history.size() - 1; i >= 0; --i) if (history.get(i).startMs == s.startMs) history.remove(i);
        history = SessionStats.push(history, s);
        p.edit().putString("history", SessionStats.historyJson(history)).apply();
        try (FileOutputStream out = new FileOutputStream(lastLinesFile(c))) {
            out.write(raw.getBytes(StandardCharsets.UTF_8));
        } catch (IOException ignored) {
            // the report then has no raw lines
        }
    }

    private static File lastLinesFile(Context c) { return new File(c.getFilesDir(), "last_session_perf.txt"); }

    /** The [perf] / [pace] lines of the last session, as the game wrote them ("" when none). */
    public static String lastLines(Context c) { return ZipAssembler.tailText(lastLinesFile(c), 256 * 1024); }

    public static List<SessionStats.Session> history(Context c) { return SessionStats.parseHistory(prefs(c).getString("history", "")); }

    public static long playTime(Context c) { return prefs(c).getLong("playtime", 0); }

    public static long sessions(Context c) { return prefs(c).getLong("sessions", 0); }

    public static boolean hasPlayTime(Context c) { return prefs(c).contains("playtime") || prefs(c).contains("sessions"); }
}
