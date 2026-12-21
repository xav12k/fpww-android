package io.github.belmantegu.ds.android;

import io.github.belmantegu.ds.core.*;

import android.app.Activity;
import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.net.Uri;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLES20;
import android.os.BatteryManager;
import android.os.Build;
import android.os.PowerManager;
import android.os.StatFs;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.TreeMap;
import java.util.concurrent.TimeUnit;

/**
 * Diagnostics, for any game (the Diablo III port's Diagnostics, LogFiles and ReportText, game-agnostic): what the
 * phone is (model, Android, SoC, the GPU and its Vulkan driver as the game's runtime names them in its log, the
 * OpenGL ES strings, RAM, storage, thermal state, battery, display), the app (version, build), the settings in
 * effect (the game's settings file and the app's preferences), the statistics, the last session's frame lines, why
 * the process last ended, and the logs (the game's own files and the app's Android log tags).
 *
 * report() is the text (report.txt, Copy report); writeZip() is the ZIP the player saves through the system file
 * picker or sends through the share sheet (shareZip, via ShareProvider). Nothing is uploaded from here; no account,
 * no identifiers; paths only inside the app's own folders.
 */
public final class Diagnostics {
    /** What the game tells the report (its layer fills this in from the manifest and its files). */
    public static final class Input {
        public String gameId = "game", brand = "", appVersion = "", build = "", filesStatus = "";
        /** The game's settings file (whole, in the ZIP and the report). */
        public File iniFile;
        /** The folder of the game's own logs (the app's external files folder) and their names. */
        public File logDir;
        public List<String> logs = new ArrayList<>(), tags = new ArrayList<>();
        /** Preference files of the app to list (name -> shown as). */
        public List<String> prefs = new ArrayList<>();
        /** Small extra files (args.txt, env.txt) of logDir that go in whole when present. */
        public List<String> extras = new ArrayList<>();
    }

    private static volatile String glInfo;

    private Diagnostics() {}

    // ---- The device ----

    /** The facts of the device, in report order (the Statistics screen shows a few). */
    public static Map<String, String> device(Context c, Input in) {
        Map<String, String> m = new LinkedHashMap<>();
        m.put("model", Build.MANUFACTURER + " " + Build.MODEL + " (" + Build.DEVICE + ")");
        m.put("android", Build.VERSION.RELEASE + " (SDK " + Build.VERSION.SDK_INT + ")");
        if (Build.VERSION.SDK_INT >= 31) m.put("soc", Build.SOC_MANUFACTURER + " " + Build.SOC_MODEL);
        m.put("hardware", Build.HARDWARE + " / " + Build.BOARD);
        m.put("abi", Arrays.toString(Build.SUPPORTED_ABIS));
        Map<String, String> gpu = gpu(in);
        if (gpu.containsKey("name")) {
            m.put("gpu", gpu.get("name") + " (Vulkan " + gpu.get("api") + ")");
            m.put("driver", gpu.get("driver") + (gpu.containsKey("driverName") ? " · " + gpu.get("driverName") : ""));
        }
        if (gpu.containsKey("driverInfo")) m.put("driver_build", gpu.get("driverInfo"));
        String gl = glInfo();
        if (!gl.isEmpty()) m.put("gles", gl);
        ActivityManager am = (ActivityManager) c.getSystemService(Context.ACTIVITY_SERVICE);
        if (am != null) {
            ActivityManager.MemoryInfo mi = new ActivityManager.MemoryInfo();
            am.getMemoryInfo(mi);
            m.put("ram", String.format(Locale.US, "%.1f GB, %.1f GB free%s", mi.totalMem / 1073741824.0, mi.availMem / 1073741824.0, mi.lowMemory ? " (low)" : ""));
        }
        File dir = in.logDir != null ? in.logDir : c.getFilesDir();
        try {
            StatFs fs = new StatFs(dir.getPath());
            m.put("storage", String.format(Locale.US, "%.1f GB free of %.1f GB", fs.getAvailableBytes() / 1073741824.0, fs.getTotalBytes() / 1073741824.0));
        } catch (IllegalArgumentException ignored) {
            // no such folder yet
        }
        PowerManager pm = (PowerManager) c.getSystemService(Context.POWER_SERVICE);
        if (pm != null) m.put("thermal", thermalName(pm.getCurrentThermalStatus()) + (pm.isPowerSaveMode() ? ", battery saver on" : ""));
        Intent b = c.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (b != null) {
            int level = b.getIntExtra(BatteryManager.EXTRA_LEVEL, -1), scale = b.getIntExtra(BatteryManager.EXTRA_SCALE, 100);
            int status = b.getIntExtra(BatteryManager.EXTRA_STATUS, -1), temp = b.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, 0);
            boolean charging = status == BatteryManager.BATTERY_STATUS_CHARGING || status == BatteryManager.BATTERY_STATUS_FULL;
            m.put("battery", (level >= 0 ? Math.round(100f * level / Math.max(1, scale)) + "%" : "?") + (charging ? ", charging" : "")
                    + String.format(Locale.US, ", %.1f °C", temp / 10f));
        }
        android.util.DisplayMetrics dm = c.getResources().getDisplayMetrics();
        android.view.WindowManager wm = (android.view.WindowManager) c.getSystemService(Context.WINDOW_SERVICE);
        float hz = wm != null ? wm.getDefaultDisplay().getRefreshRate() : 0;
        m.put("display", Math.max(dm.widthPixels, dm.heightPixels) + "x" + Math.min(dm.widthPixels, dm.heightPixels)
                + String.format(Locale.US, " @ %.0f Hz, %d dpi", hz, dm.densityDpi));
        return m;
    }

    /** The GPU and driver the runtime logged (the newest session first, else the start of the log). */
    public static Map<String, String> gpu(Input in) {
        if (in.logDir == null) return new LinkedHashMap<>();
        for (String name : in.logs) {
            File f = new File(in.logDir, name);
            String tail = ZipAssembler.tailText(f, 1L << 20);
            // the newest session's lines first (a log keeps several sessions), then the whole tail, then the log's start
            for (int at = tail.lastIndexOf("Vulkan device '"); at >= 0; at = at > 0 ? tail.lastIndexOf("Vulkan device '", at - 1) : -1) {
                Map<String, String> g = ReportText.gpu(tail.substring(at));
                if (g.containsKey("name")) return g;
            }
            Map<String, String> g = ReportText.gpu(ZipAssembler.headText(f, 256 * 1024));
            if (g.containsKey("name")) return g;
        }
        return new LinkedHashMap<>();
    }

    /** "Adreno (TM) 740 · OpenGL ES 3.2 V@0676.xx" from a throw-away EGL context (once, cached; "" when it fails). */
    public static String glInfo() {
        String g = glInfo;
        if (g != null) return g;
        String out = "";
        EGLDisplay d = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
        try {
            int[] ver = new int[2];
            if (d != EGL14.EGL_NO_DISPLAY && EGL14.eglInitialize(d, ver, 0, ver, 1)) {
                int[] attrs = {EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT, EGL14.EGL_SURFACE_TYPE, EGL14.EGL_PBUFFER_BIT, EGL14.EGL_NONE};
                EGLConfig[] cfg = new EGLConfig[1];
                int[] n = new int[1];
                if (EGL14.eglChooseConfig(d, attrs, 0, cfg, 0, 1, n, 0) && n[0] > 0) {
                    EGLContext ctx = EGL14.eglCreateContext(d, cfg[0], EGL14.EGL_NO_CONTEXT, new int[] {EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE}, 0);
                    EGLSurface s = EGL14.eglCreatePbufferSurface(d, cfg[0], new int[] {EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE}, 0);
                    if (ctx != EGL14.EGL_NO_CONTEXT && s != EGL14.EGL_NO_SURFACE && EGL14.eglMakeCurrent(d, s, s, ctx)) {
                        out = GLES20.glGetString(GLES20.GL_RENDERER) + " · " + GLES20.glGetString(GLES20.GL_VERSION);
                        EGL14.eglMakeCurrent(d, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
                    }
                    if (s != EGL14.EGL_NO_SURFACE) EGL14.eglDestroySurface(d, s);
                    if (ctx != EGL14.EGL_NO_CONTEXT) EGL14.eglDestroyContext(d, ctx);
                }
                EGL14.eglTerminate(d);
            }
        } catch (RuntimeException e) {
            out = "";
        }
        glInfo = out;
        return out;
    }

    private static String thermalName(int s) {
        switch (s) {
            case PowerManager.THERMAL_STATUS_NONE: return "normal";
            case PowerManager.THERMAL_STATUS_LIGHT: return "light";
            case PowerManager.THERMAL_STATUS_MODERATE: return "moderate";
            case PowerManager.THERMAL_STATUS_SEVERE: return "severe";
            case PowerManager.THERMAL_STATUS_CRITICAL: return "critical";
            case PowerManager.THERMAL_STATUS_EMERGENCY: return "emergency";
            case PowerManager.THERMAL_STATUS_SHUTDOWN: return "shutdown";
            default: return "unknown";
        }
    }

    // ---- The report ----

    /** report.txt: everything but the logs. `rating` is the player's answer to "How did the game run?" ("" = none). */
    public static String report(Context c, Input in, String rating) {
        StringBuilder s = new StringBuilder();
        Map<String, String> app = new LinkedHashMap<>();
        app.put("game", in.brand + " (" + in.gameId + ")");
        app.put("app", in.appVersion + " · " + in.build);
        app.put("package", c.getPackageName());
        app.put("date", new SimpleDateFormat("yyyy-MM-dd HH:mm:ss Z", Locale.US).format(new Date()));
        app.put("language", Locale.getDefault().toLanguageTag());
        if (rating != null && !rating.isEmpty()) app.put("rating", rating);
        s.append(ReportText.section("app", ReportText.lines(app)));
        s.append(ReportText.section("device", ReportText.lines(device(c, in))));
        s.append(ReportText.section("game files", in.filesStatus));
        if (in.iniFile != null) {
            String ini = ZipAssembler.tailText(in.iniFile, ZipAssembler.WHOLE_MAX);
            s.append(ReportText.section("settings file " + in.iniFile.getName(), ini.isEmpty() ? "(none: every option at its default)" : ini));
        }
        StringBuilder prefs = new StringBuilder();
        for (String name : in.prefs) {
            Map<String, ?> all = new TreeMap<>(c.getSharedPreferences(name, Context.MODE_PRIVATE).getAll());
            if (all.isEmpty()) continue;
            prefs.append('[').append(name).append("]\n");
            for (Map.Entry<String, ?> e : all.entrySet()) prefs.append(e.getKey()).append('=').append(e.getValue()).append('\n');
        }
        s.append(ReportText.section("app settings", prefs.toString()));
        s.append(ReportText.section("statistics", stats(c)));
        s.append(ReportText.section("process exits", exits(c)));
        s.append(ReportText.section("last session: frame lines", ReportText.tail(PerfLog.lastLines(c), 48 * 1024)));
        return s.toString();
    }

    static String stats(Context c) {
        StringBuilder b = new StringBuilder();
        b.append("play time: ").append(SessionStats.duration(PerfLog.playTime(c))).append('\n');
        b.append("sessions: ").append(PerfLog.sessions(c)).append('\n');
        for (SessionStats.Session s : PerfLog.history(c)) b.append(s.line()).append('\n');
        return b.toString();
    }

    /** The ZIP: report.txt, the settings file, the game's logs (their tails), args / env, the app's log lines. */
    public static void writeZip(Context c, Input in, String rating, OutputStream out) throws IOException {
        List<ZipAssembler.Item> items = new ArrayList<>();
        items.add(ZipAssembler.text("report.txt", report(c, in, rating)));
        if (in.iniFile != null) items.add(ZipAssembler.whole(in.iniFile.getName(), in.iniFile, ZipAssembler.WHOLE_MAX));
        if (in.logDir != null) {
            for (String name : in.logs) items.add(ZipAssembler.tail(name, new File(in.logDir, name), ZipAssembler.LOG_TAIL));
            for (String name : in.extras) items.add(ZipAssembler.whole(name, new File(in.logDir, name), ZipAssembler.WHOLE_MAX));
        }
        String perf = PerfLog.lastLines(c);
        if (!perf.isEmpty()) items.add(ZipAssembler.text("perf_last_session.txt", perf));
        items.add(ZipAssembler.text("logcat.txt", logcat(in.tags)));
        ZipAssembler.write(out, items);
    }

    /** The ZIP in the app's cache, for the share sheet (an older one is replaced). */
    public static File zipForShare(Context c, Input in, String rating) throws IOException {
        File dir = new File(c.getCacheDir(), ShareProvider.DIR);
        if (!dir.isDirectory() && !dir.mkdirs()) throw new IOException("cannot make " + dir.getName());
        File[] old = dir.listFiles();
        if (old != null) for (File f : old) if (f.getName().endsWith(".zip")) f.delete();
        File f = new File(dir, fileName(c, in));
        try (OutputStream out = new FileOutputStream(f)) {
            writeZip(c, in, rating, out);
        }
        return f;
    }

    public static String fileName(Context c, Input in) {
        return ZipAssembler.fileName(in.gameId, new Date(), "pt".equals(Locale.getDefault().getLanguage()));
    }

    /** The system share sheet with the ZIP (e-mail, chat, Drive...). `email` pre-fills the address when given. */
    public static void share(Activity a, File zip, String subject, String email) {
        Uri uri = ShareProvider.uri(a, zip);
        Intent send = new Intent(Intent.ACTION_SEND).setType("application/zip").putExtra(Intent.EXTRA_STREAM, uri)
                .putExtra(Intent.EXTRA_SUBJECT, subject).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        if (email != null && !email.isEmpty()) send.putExtra(Intent.EXTRA_EMAIL, new String[] {email});
        send.setClipData(ClipData.newRawUri(zip.getName(), uri));
        a.startActivity(Intent.createChooser(send, subject).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION));
    }

    public static void copy(Context c, String label, String text) {
        ClipboardManager cm = (ClipboardManager) c.getSystemService(Context.CLIPBOARD_SERVICE);
        if (cm != null) cm.setPrimaryClip(ClipData.newPlainText(label, text));
    }

    // ---- Logs and exits ----

    /** The app's own recent log lines (an app can read only its own): the game's tags and crashes. */
    static String logcat(List<String> tags) {
        List<String> cmd = new ArrayList<>(Arrays.asList("logcat", "-d", "-v", "time", "-s"));
        for (String t : tags) cmd.add(t + ":*");
        if (tags.isEmpty()) cmd.add("AndroidRuntime:*");
        try {
            Process p = new ProcessBuilder(cmd).redirectErrorStream(true).start();
            StringBuilder s = new StringBuilder();
            try (InputStream in = p.getInputStream()) {
                byte[] buf = new byte[1 << 16];
                int n;
                while ((n = in.read(buf)) > 0 && s.length() < (4 << 20)) s.append(new String(buf, 0, n, StandardCharsets.UTF_8));
            }
            p.waitFor(3, TimeUnit.SECONDS);
            return s.toString();
        } catch (IOException | InterruptedException e) {
            return "logcat unavailable: " + e + "\n";
        }
    }

    /** Android 11+: why the last runs of the process ended, with the trace of a crash or ANR when the system kept one. */
    public static String exits(Context c) {
        if (Build.VERSION.SDK_INT < 30) return "";
        ActivityManager am = (ActivityManager) c.getSystemService(Context.ACTIVITY_SERVICE);
        StringBuilder s = new StringBuilder();
        if (am == null) return "";
        int traces = 0;
        for (ApplicationExitInfo i : am.getHistoricalProcessExitReasons(c.getPackageName(), 0, 8)) {
            s.append(new Date(i.getTimestamp())).append(' ').append(i.getProcessName()).append(" reason=").append(reasonName(i.getReason()))
                    .append(" status=").append(i.getStatus()).append(" pss_kb=").append(i.getPss()).append(' ')
                    .append(i.getDescription() == null ? "" : i.getDescription()).append('\n');
            if (traces < 2 && (i.getReason() == ApplicationExitInfo.REASON_ANR || i.getReason() == ApplicationExitInfo.REASON_CRASH_NATIVE)) {
                try (InputStream in = i.getTraceInputStream()) {
                    if (in != null) {
                        ++traces;
                        /* the whole trace, up to 1 MB: a native crash's tombstone lists the threads in no set
                           order, and its first 16 KB (read before) stopped before the crashing one (Galaxy A07) */
                        byte[] buf = new byte[1 << 20];
                        int n = 0;
                        for (int r; n < buf.length && (r = in.read(buf, n, buf.length - n)) > 0; ) n += r;
                        if (n > 0) s.append("--- trace (").append(n >> 10).append(" KB) ---\n").append(new String(buf, 0, n, StandardCharsets.UTF_8)).append("\n--- end ---\n");
                    }
                } catch (IOException ignored) {
                    // no trace kept
                }
            }
        }
        return s.toString();
    }

    private static String reasonName(int r) {
        switch (r) {
            case ApplicationExitInfo.REASON_ANR: return "ANR";
            case ApplicationExitInfo.REASON_CRASH: return "CRASH";
            case ApplicationExitInfo.REASON_CRASH_NATIVE: return "CRASH_NATIVE";
            case ApplicationExitInfo.REASON_EXIT_SELF: return "EXIT_SELF";
            case ApplicationExitInfo.REASON_LOW_MEMORY: return "LOW_MEMORY";
            case ApplicationExitInfo.REASON_SIGNALED: return "SIGNALED";
            case ApplicationExitInfo.REASON_USER_REQUESTED: return "USER_REQUESTED";
            case ApplicationExitInfo.REASON_USER_STOPPED: return "USER_STOPPED";
            case ApplicationExitInfo.REASON_DEPENDENCY_DIED: return "DEPENDENCY_DIED";
            case ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE: return "EXCESSIVE_RESOURCE_USAGE";
            case ApplicationExitInfo.REASON_INITIALIZATION_FAILURE: return "INITIALIZATION_FAILURE";
            case ApplicationExitInfo.REASON_OTHER: return "OTHER";
            default: return "UNKNOWN(" + r + ")";
        }
    }
}
