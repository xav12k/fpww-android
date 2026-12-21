package io.github.belmantegu.ds.android;

import io.github.belmantegu.ds.core.*;

import android.app.Activity;
import android.os.Build;

import java.io.File;
import java.io.IOException;

/**
 * Report a problem (the Diablo III port's FeedbackFlow, game-agnostic): "How did the game run?", then a review of
 * exactly what the report has, then where it goes: Save .zip (the system file picker), Share (the share sheet, with
 * the game's e-mail address when its manifest gives one) or, only when the manifest gives a feedback endpoint, Send
 * (asks for consent first; the text is redacted). Never automatic, never in the background; every dialog is DsDialog.
 */
public final class ReportFlow {
    public interface Host {
        /** What the report is made of. */
        Diagnostics.Input input();

        /** Save the ZIP: the activity opens the system file picker (ACTION_CREATE_DOCUMENT) and writes it with this rating. */
        void save(String rating);

        void say(String message);
    }

    private ReportFlow() {}

    private static String t(Activity a, String name) { return DsText.get(a, name); }

    public static void start(Activity a, Host host, String endpoint, String email) {
        String[] names = new String[Feedback.RATINGS.length];
        for (int i = 0; i < names.length; ++i) names[i] = t(a, "ds_rate_" + Feedback.RATINGS[i]);
        DsDialog.choose(a, t(a, "ds_report_rate"), names, -1, i -> prepare(a, host, Feedback.RATINGS[i], Feedback.endpoint(endpoint), email));
    }

    private static void prepare(Activity a, Host host, String rating, String endpoint, String email) {
        final DsDialog.Handle wait = DsDialog.progress(a, null, t(a, "ds_diag_busy"));
        wait.setProgress(-1);
        new Thread(() -> {
            String text = Diagnostics.report(a, host.input(), rating);
            a.runOnUiThread(() -> {
                wait.dismiss();
                review(a, host, rating, text, endpoint, email);
            });
        }, "report-build").start();
    }

    private static void review(Activity a, Host host, String rating, String text, String endpoint, String email) {
        DsDialog.Builder d = DsDialog.with(a).icon("file-text").title(t(a, "ds_report_review")).wide()
                .note(t(a, "ds_report_review_note")).scrollText(ReportText.tail(text, 60000));
        if (!endpoint.isEmpty()) d.button("upload", t(a, "ds_report_send"), () -> consent(a, host, rating, text, endpoint));
        if (!email.isEmpty()) d.button("external-link", t(a, "ds_report_email"), () -> share(a, host, rating, email));
        d.button("share-2", t(a, "ds_stats_share"), () -> share(a, host, rating, ""));
        d.button("download", t(a, "ds_stats_save"), () -> host.save(rating));
        d.button("x", t(a, "ds_touch_cancel"), null).stackButtons().show();
    }

    /** The ZIP in the cache, then the share sheet (on the UI thread). */
    public static void share(Activity a, Host host, String rating, String email) {
        final DsDialog.Handle wait = DsDialog.progress(a, null, t(a, "ds_diag_busy"));
        wait.setProgress(-1);
        Diagnostics.Input in = host.input();
        new Thread(() -> {
            File zip = null;
            String error = null;
            try {
                zip = Diagnostics.zipForShare(a, in, rating);
            } catch (IOException | RuntimeException e) {
                error = String.valueOf(e.getMessage());
            }
            final File f = zip;
            final String message = error;
            a.runOnUiThread(() -> {
                wait.dismiss();
                if (f == null) host.say(String.format(t(a, "ds_diag_failed"), message));
                else Diagnostics.share(a, f, String.format(t(a, "ds_diag_subject"), in.brand), email);
            });
        }, "report-share").start();
    }

    private static void consent(Activity a, Host host, String rating, String text, String endpoint) {
        DsDialog.confirm(a, t(a, "ds_report_consent_title"), t(a, "ds_report_consent"), t(a, "ds_report_send"), () -> new Thread(() -> {
            Diagnostics.Input in = host.input();
            String message;
            try {
                java.util.Map<String, String> gpu = Diagnostics.gpu(in);
                String json = Feedback.payload(in.gameId, Build.MANUFACTURER + " " + Build.MODEL, Build.VERSION.RELEASE + " (sdk " + Build.VERSION.SDK_INT + ")",
                        gpu.getOrDefault("name", Build.HARDWARE), gpu.getOrDefault("driver", ""), in.appVersion, rating, Feedback.compress(text, null));
                int code = Feedback.send(endpoint, json, in.gameId + "/" + in.appVersion + " (Android)");
                message = code / 100 == 2 ? t(a, "ds_report_sent") : String.format(t(a, "ds_report_not_sent"), "HTTP " + code);
            } catch (IOException | RuntimeException e) {
                message = String.format(t(a, "ds_report_not_sent"), String.valueOf(e.getMessage()));
            }
            final String m = message;
            a.runOnUiThread(() -> host.say(m));
        }, "report-send").start());
    }
}
