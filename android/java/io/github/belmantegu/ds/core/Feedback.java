package io.github.belmantegu.ds.core;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.Base64;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.zip.GZIPOutputStream;

/**
 * The optional feedback report (pure Java, JVM-tested; the Diablo III port's Feedback and FeedbackClient made
 * game-agnostic): the ratings, the redaction of the text, the payload and the one HTTPS call. The address is the
 * game's (the manifest's "feedback": { "endpoint" }); without one nothing is ever sent and the app only saves or
 * shares the diagnostics ZIP. Only ever called after the player agreed and reviewed what goes.
 */
public final class Feedback {
    /** How did the game run? (the answer goes into the report). */
    public static final String[] RATINGS = {"ok", "glitches", "slow", "crash"};
    public static final int MAX_LOG_B64 = 64 * 1024, MAX_BODY = 100 * 1024, TIMEOUT_MS = 15000;

    private Feedback() {}

    /** An https address with no spaces, else "" (= none). */
    public static String endpoint(String raw) {
        String u = raw == null ? "" : raw.trim();
        while (u.endsWith("/")) u = u.substring(0, u.length() - 1);
        return u.startsWith("https://") && u.length() > 12 && u.indexOf(' ') < 0 ? u : "";
    }

    public static boolean validRating(String r) {
        for (String x : RATINGS) if (x.equals(r)) return true;
        return false;
    }

    // ---- redaction ----

    private static final Pattern EMAIL = Pattern.compile("[A-Za-z0-9._%+-]+@[A-Za-z0-9.-]+\\.[A-Za-z]{2,}");
    private static final Pattern MAC = Pattern.compile("\\b(?:[0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}\\b");
    private static final Pattern IPV4 = Pattern.compile("\\b(?:\\d{1,3}\\.){3}\\d{1,3}\\b");
    private static final Pattern HEXID = Pattern.compile("\\b[0-9A-Fa-f]{20,}\\b");
    private static final Pattern PATH = Pattern.compile(
            "(?<![\\w./\\\\:-])(?:[A-Za-z]:)?(?:[\\\\/][^\\s\\\\/:*?\"<>|,;()\\[\\]'=]+){2,}[\\\\/]?");

    /** Removes what could identify the player: paths keep only their last part; e-mail, IPv4, MAC and long hex ids are replaced. */
    public static String redact(String text) {
        if (text == null) return "";
        String s = EMAIL.matcher(text).replaceAll("<email>");
        s = MAC.matcher(s).replaceAll("<mac>");
        s = IPV4.matcher(s).replaceAll("<ip>");
        s = HEXID.matcher(s).replaceAll("<id>");
        Matcher m = PATH.matcher(s);
        StringBuffer out = new StringBuffer();
        while (m.find()) {
            String p = m.group();
            while (p.endsWith("/") || p.endsWith("\\")) p = p.substring(0, p.length() - 1);
            int cut = Math.max(p.lastIndexOf('/'), p.lastIndexOf('\\'));
            m.appendReplacement(out, Matcher.quoteReplacement(cut >= 0 ? p.substring(cut + 1) : p));
        }
        m.appendTail(out);
        return out.toString();
    }

    static String gzB64(String text) throws IOException {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        try (GZIPOutputStream gz = new GZIPOutputStream(bytes)) {
            gz.write(text.getBytes(StandardCharsets.UTF_8));
        }
        return Base64.getEncoder().encodeToString(bytes.toByteArray());
    }

    /** The redacted text, gzip + base64, at most MAX_LOG_B64: a text that does not fit loses its beginning. kept[0] = the text kept. */
    public static String compress(String text, String[] kept) throws IOException {
        String t = redact(text);
        String b64 = gzB64(t);
        while (b64.length() > MAX_LOG_B64 && t.length() > 1024) {
            int drop = Math.max(1024, t.length() / 8), nl = t.indexOf('\n', drop);
            t = t.substring(nl > 0 && nl < t.length() - 1 ? nl + 1 : drop);
            b64 = gzB64(t);
        }
        if (b64.length() > MAX_LOG_B64) {
            t = "";
            b64 = gzB64("");
        }
        if (kept != null) kept[0] = t;
        return b64;
    }

    /** The JSON the endpoint takes (POST /report). */
    public static String payload(String game, String model, String android, String gpu, String driver, String appVersion, String rating, String logGzB64) {
        if (!validRating(rating)) throw new IllegalArgumentException("rating");
        StringBuilder sb = new StringBuilder("{");
        field(sb, "game", game).append(',');
        field(sb, "model", redact(model)).append(',');
        field(sb, "android", redact(android)).append(',');
        field(sb, "gpu", redact(gpu)).append(',');
        field(sb, "driver_version", redact(driver)).append(',');
        field(sb, "app_version", redact(appVersion)).append(',');
        field(sb, "rating", rating).append(',');
        field(sb, "log_gz_b64", logGzB64).append('}');
        String json = sb.toString();
        if (json.getBytes(StandardCharsets.UTF_8).length > MAX_BODY) throw new IllegalArgumentException("body too big");
        return json;
    }

    private static StringBuilder field(StringBuilder sb, String key, String value) {
        sb.append('"').append(key).append("\":\"").append(escape(value == null ? "" : value)).append('"');
        return sb;
    }

    static String escape(String s) {
        StringBuilder sb = new StringBuilder(s.length() + 8);
        for (int i = 0; i < s.length(); ++i) {
            char c = s.charAt(i);
            switch (c) {
                case '"': sb.append("\\\""); break;
                case '\\': sb.append("\\\\"); break;
                case '\n': sb.append("\\n"); break;
                case '\r': sb.append("\\r"); break;
                case '\t': sb.append("\\t"); break;
                default:
                    if (c < 0x20) sb.append(String.format(Locale.ROOT, "\\u%04x", (int) c));
                    else sb.append(c);
            }
        }
        return sb.toString();
    }

    /** POST the payload to <endpoint>/report (blocking: a worker thread). Returns the HTTP status; throws on no connection. */
    public static int send(String endpoint, String json, String userAgent) throws IOException {
        String base = endpoint(endpoint);
        if (base.isEmpty()) throw new IOException("no feedback endpoint");
        HttpURLConnection c = (HttpURLConnection) new URL(base + "/report").openConnection();
        try {
            c.setConnectTimeout(TIMEOUT_MS);
            c.setReadTimeout(TIMEOUT_MS);
            c.setRequestMethod("POST");
            c.setRequestProperty("User-Agent", userAgent);
            c.setRequestProperty("Content-Type", "application/json");
            byte[] bytes = json.getBytes(StandardCharsets.UTF_8);
            c.setDoOutput(true);
            c.setFixedLengthStreamingMode(bytes.length);
            try (OutputStream out = c.getOutputStream()) {
                out.write(bytes);
            }
            int code = c.getResponseCode();
            try (InputStream in = code >= 400 ? c.getErrorStream() : c.getInputStream()) {
                if (in != null) while (in.read() >= 0) { /* drain */ }
            }
            return code;
        } finally {
            c.disconnect();
        }
    }
}
