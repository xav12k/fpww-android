package io.github.belmantegu.usfivpc;

import android.graphics.ColorMatrix;

/**
 * The launcher's timing, as docs/mockups/launcher-game-ui.js does it with Web Animations: a value moves from one
 * state to another over a number of the game's frames (60 fps) after a delay, eased by one of CSS's curves, and holds
 * its first state before and its last after (fill "both"). Also the CSS filters the mock-up uses (brightness,
 * contrast, saturate, sepia, hue-rotate) as Android colour matrices, so the pictures look the same.
 * What it does not do: schedule anything (LauncherMenu keeps the start times and redraws while one runs).
 */
final class MenuAnim {
    /** one game frame, in ms */
    static final float F = 1000f / 60;

    /** CSS's named curves and the mock-up's own one */
    static final float[] LINEAR = null, EASE = {.25f, .1f, .25f, 1}, EASE_OUT = {0, 0, .58f, 1}, EASE_IN_OUT = {.42f, 0, .58f, 1},
            SNAP = {.2f, .8f, .3f, 1};                          /* Ryu's entrance: cubic-bezier(.2,.8,.3,1) */

    private MenuAnim() {}

    /** Progress 0..1 of a run of dur frames that starts delay frames after t0 (now in ms), eased. */
    static float p(long now, long t0, float delayF, float durF, float[] ease) {
        float x = (now - t0 - delayF * F) / Math.max(1, durF * F);
        if (x <= 0) return 0;
        if (x >= 1) return 1;
        return ease == null ? x : bezier(ease, x);
    }

    /** Whether a run that starts at t0 is still going (delay + dur frames). */
    static boolean running(long now, long t0, float endF) { return now - t0 < endF * F; }

    static float mix(float a, float b, float t) { return a + (b - a) * t; }

    /** An endless back-and-forth (CSS "infinite alternate") of period ms, eased each way: 0..1..0. */
    static float alternate(long now, float periodMs, float[] ease, float offsetMs) {
        double cyc = (now + offsetMs) / periodMs;
        if (cyc < 0) cyc += Math.ceil(-cyc / 2) * 2;
        long n = (long) Math.floor(cyc);
        float x = (float) (cyc - n);
        if ((n & 1) == 1) x = 1 - x;
        return bezier(ease, x);
    }

    /** CSS cubic-bezier(x1, y1, x2, y2) at x (Newton steps, then bisection, as browsers do). */
    static float bezier(float[] c, float x) {
        float t = x;
        for (int i = 0; i < 8; i++) {
            float e = bz(c[0], c[2], t) - x;
            if (Math.abs(e) < 1e-4f) return bz(c[1], c[3], t);
            float d = dbz(c[0], c[2], t);
            if (Math.abs(d) < 1e-6f) break;
            t -= e / d;
        }
        float lo = 0, hi = 1;
        t = x;
        for (int i = 0; i < 20; i++) {
            float v = bz(c[0], c[2], t);
            if (Math.abs(v - x) < 1e-4f) break;
            if (v < x) lo = t; else hi = t;
            t = (lo + hi) / 2;
        }
        return bz(c[1], c[3], t);
    }

    private static float bz(float a, float b, float t) { float u = 1 - t; return 3 * a * u * u * t + 3 * b * u * t * t + t * t * t; }
    private static float dbz(float a, float b, float t) { float u = 1 - t; return 3 * a * u * u + 6 * (b - a) * u * t + 3 * (1 - b) * t * t; }

    /** Several keyframes (offsets 0..1, ascending) of one number at an already eased progress p. */
    static float keys(float p, float[] offsets, float[] values) {
        if (p <= offsets[0]) return values[0];
        for (int i = 1; i < offsets.length; i++)
            if (p <= offsets[i]) return mix(values[i - 1], values[i], (p - offsets[i - 1]) / (offsets[i] - offsets[i - 1]));
        return values[values.length - 1];
    }

    // ---- CSS filters (Filter Effects spec), applied in the order given ----

    static ColorMatrix brightness(float b) { return new ColorMatrix(new float[] {b, 0, 0, 0, 0, 0, b, 0, 0, 0, 0, 0, b, 0, 0, 0, 0, 0, 1, 0}); }

    static ColorMatrix contrast(float c) {
        float o = (0.5f - 0.5f * c) * 255;
        return new ColorMatrix(new float[] {c, 0, 0, 0, o, 0, c, 0, 0, o, 0, 0, c, 0, o, 0, 0, 0, 1, 0});
    }

    static ColorMatrix saturate(float s) { ColorMatrix m = new ColorMatrix(); m.setSaturation(s); return m; }

    static ColorMatrix sepia(float a) {
        float k = 1 - a;
        return new ColorMatrix(new float[] {
            .393f + .607f * k, .769f - .769f * k, .189f - .189f * k, 0, 0,
            .349f - .349f * k, .686f + .314f * k, .168f - .168f * k, 0, 0,
            .272f - .272f * k, .534f - .534f * k, .131f + .869f * k, 0, 0,
            0, 0, 0, 1, 0});
    }

    static ColorMatrix hueRotate(float deg) {
        double r = Math.toRadians(deg);
        float c = (float) Math.cos(r), s = (float) Math.sin(r);
        return new ColorMatrix(new float[] {
            .213f + c * .787f - s * .213f, .715f - c * .715f - s * .715f, .072f - c * .072f + s * .928f, 0, 0,
            .213f - c * .213f + s * .143f, .715f + c * .285f + s * .140f, .072f - c * .072f - s * .283f, 0, 0,
            .213f - c * .213f - s * .787f, .715f - c * .715f + s * .715f, .072f + c * .928f + s * .072f, 0, 0,
            0, 0, 0, 1, 0});
    }

    /** filters applied left to right, as in a CSS filter list */
    static ColorMatrix chain(ColorMatrix... ms) {
        ColorMatrix out = new ColorMatrix();
        for (ColorMatrix m : ms) out.postConcat(m);
        return out;
    }
}
