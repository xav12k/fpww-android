package io.github.belmantegu.ds.core;

import java.util.LinkedHashMap;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The text of a diagnostics report (pure Java, JVM-tested; from the Diablo III port's ReportText and LogFiles):
 * titled sections, "key: value" lines, the tail of a long text, and the GPU and Vulkan driver the runtime names in
 * its own log. Every ReXGlue game's log has these lines at start:
 *
 *   Vulkan device 'Adreno (TM) 740': API 1.3.128, vendor 0x5143, device 0x43050A01, driver version 0x802A4001
 *   * driverName: Qualcomm Technologies Inc. Adreno Vulkan Driver
 *   * driverInfo: Driver Build: 3df4c357f0, I515341007c, 1769513954
 */
public final class ReportText {
    private ReportText() {}

    private static final Pattern DEVICE = Pattern.compile("Vulkan device '([^']+)': API ([0-9.]+), vendor (0x[0-9A-Fa-f]+), device (0x[0-9A-Fa-f]+), driver version (0x[0-9A-Fa-f]+)");
    private static final Pattern DRIVER_NAME = Pattern.compile("driverName: ([^\\n]+)");
    private static final Pattern DRIVER_INFO = Pattern.compile("driverInfo: ([^\\n]+)");

    /** A section with a title; an empty body is left out. */
    public static String section(String title, String body) {
        if (body == null || body.trim().isEmpty()) return "";
        return "== " + title + " ==\n" + body.trim() + "\n\n";
    }

    /** "key: value" lines of a map, in its order; empty values are left out. */
    public static String lines(Map<String, String> kv) {
        StringBuilder b = new StringBuilder();
        for (Map.Entry<String, String> e : kv.entrySet()) {
            if (e.getValue() == null || e.getValue().isEmpty()) continue;
            b.append(e.getKey()).append(": ").append(e.getValue()).append('\n');
        }
        return b.toString();
    }

    /** The last `max` characters of a text, starting at a line. */
    public static String tail(String text, int max) {
        if (text == null) return "";
        if (text.length() <= max) return text;
        String t = text.substring(text.length() - max);
        int nl = t.indexOf('\n');
        return nl >= 0 && nl < t.length() - 1 ? t.substring(nl + 1) : t;
    }

    /**
     * The GPU of the runtime's log: name, api, vendor, device, driver (the version number), driverName, driverInfo.
     * Empty when the game never ran (or the log has no such line).
     */
    public static Map<String, String> gpu(String log) {
        Map<String, String> out = new LinkedHashMap<>();
        if (log == null || log.isEmpty()) return out;
        Matcher d = DEVICE.matcher(log);
        if (d.find()) {
            out.put("name", d.group(1));
            out.put("api", d.group(2));
            out.put("vendor", d.group(3));
            out.put("device", d.group(4));
            out.put("driver", d.group(5) + " (" + driverVersion(d.group(3), d.group(5)) + ")");
        }
        Matcher n = DRIVER_NAME.matcher(log);
        if (n.find()) out.put("driverName", n.group(1).trim());
        Matcher i = DRIVER_INFO.matcher(log);
        if (i.find()) out.put("driverInfo", i.group(1).trim());
        return out;
    }

    /**
     * A Vulkan driver version as people read it: Qualcomm (0x5143) packs it as major.minor.patch in 10.10.12 bits
     * like the API version (0x802A4001 = 512.676.1); NVIDIA (0x10DE) as 10.8.8.6 bits; others as the API packing.
     */
    public static String driverVersion(String vendorHex, String versionHex) {
        long v, vendor;
        try {
            v = Long.parseLong(strip(versionHex), 16);
            vendor = Long.parseLong(strip(vendorHex), 16);
        } catch (NumberFormatException e) {
            return versionHex;
        }
        if (vendor == 0x10DE) return ((v >> 22) & 0x3FF) + "." + ((v >> 14) & 0xFF) + "." + ((v >> 6) & 0xFF) + "." + (v & 0x3F);
        return ((v >> 22) & 0x3FF) + "." + ((v >> 12) & 0x3FF) + "." + (v & 0xFFF);
    }

    private static String strip(String hex) { return hex.startsWith("0x") || hex.startsWith("0X") ? hex.substring(2) : hex; }
}
