package io.github.belmantegu.usfivpc;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.ColorMatrixColorFilter;
import android.graphics.Paint;
import android.os.Handler;
import android.os.Looper;
import android.view.PixelCopy;
import android.view.SurfaceView;

/**
 * The fight under the pause (pause-game-ui.js: blur(9px) brightness(.6) saturate(.85) behind the pause, blur(3px)
 * brightness(.8) behind the button editor): the game's last frame copied from SDL's surface (PixelCopy, at a quarter
 * of the screen: the copy is the GPU's own scaling) and filtered once, on small pictures, into those two looks. Drawn
 * stretched over the screen with bilinear filtering, a picture this small is the blur itself: no blur runs per frame,
 * so it costs a weak phone nothing while the pause is up, on any Android version (a RenderEffect cannot reach into a
 * SurfaceView anyway).
 * What it does not do: keep the frame after the pause (forget()), or capture when the copy fails (the pause then
 * dims the live picture instead).
 */
final class FrameShot {
    interface Done { void done(boolean ok); }

    /** the editor's (a quarter of the screen, darker) and the pause's (an eighth, blurred, darker, less saturated) */
    Bitmap soft, blur;

    void take(SurfaceView from, Done done) {
        int w = Math.max(16, from.getWidth() / 4), h = Math.max(16, from.getHeight() / 4);
        if (from.getHolder().getSurface() == null || !from.getHolder().getSurface().isValid()) { done.done(false); return; }
        final Bitmap shot;
        try { shot = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888); } catch (OutOfMemoryError e) { done.done(false); return; }
        try {
            PixelCopy.request(from, shot, result -> {
                boolean ok = result == PixelCopy.SUCCESS;
                if (ok) make(shot);
                shot.recycle();
                done.done(ok);
            }, new Handler(Looper.getMainLooper()));
        } catch (RuntimeException e) {
            shot.recycle();
            done.done(false);
        }
    }

    private void make(Bitmap shot) {
        forget();
        soft = filtered(shot, shot.getWidth(), shot.getHeight(), MenuAnim.brightness(.8f));
        Bitmap small = filtered(shot, Math.max(8, shot.getWidth() / 2), Math.max(8, shot.getHeight() / 2),
                MenuAnim.chain(MenuAnim.brightness(.6f), MenuAnim.saturate(.85f)));
        boxBlur(small, 2);
        boxBlur(small, 2);
        blur = small;
    }

    /** the picture at w x h through a colour matrix (the CSS filter's brightness / saturate) */
    private static Bitmap filtered(Bitmap src, int w, int h, android.graphics.ColorMatrix m) {
        Bitmap out = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        Paint p = new Paint(Paint.FILTER_BITMAP_FLAG);
        p.setColorFilter(new ColorMatrixColorFilter(m));
        new Canvas(out).drawBitmap(src, null, new android.graphics.Rect(0, 0, w, h), p);
        return out;
    }

    /** a box blur of radius r across, then down (twice of it is close to a gaussian); opaque pixels */
    private static void boxBlur(Bitmap b, int r) {
        int w = b.getWidth(), h = b.getHeight();
        int[] px = new int[w * h], tmp = new int[w * h];
        b.getPixels(px, 0, w, 0, 0, w, h);
        pass(px, tmp, w, h, r, 1, w);
        pass(tmp, px, h, w, r, w, 1);
        b.setPixels(px, 0, w, 0, 0, w, h);
    }

    /** one direction: n lines of len pixels, step apart along a line, lineStep from one line to the next */
    private static void pass(int[] in, int[] out, int len, int n, int r, int step, int lineStep) {
        int span = 2 * r + 1;
        for (int l = 0; l < n; l++) {
            int base = l * lineStep, sr = 0, sg = 0, sb = 0;
            for (int i = -r; i <= r; i++) {
                int c = in[base + Math.max(0, Math.min(len - 1, i)) * step];
                sr += (c >> 16) & 255; sg += (c >> 8) & 255; sb += c & 255;
            }
            for (int i = 0; i < len; i++) {
                out[base + i * step] = 0xFF000000 | (sr / span) << 16 | (sg / span) << 8 | (sb / span);
                int a = in[base + Math.max(0, i - r) * step], z = in[base + Math.min(len - 1, i + r + 1) * step];
                sr += ((z >> 16) & 255) - ((a >> 16) & 255);
                sg += ((z >> 8) & 255) - ((a >> 8) & 255);
                sb += (z & 255) - (a & 255);
            }
        }
    }

    boolean has() { return blur != null; }

    /** let go (not recycled: a frame being drawn may still hold them; the GC frees them) */
    void forget() { soft = blur = null; }
}
