package io.github.belmantegu.usfivpc;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;

import java.io.File;

/**
 * Runs in its own process (":restart"): GameActivity cannot unload the native
 * game, so it ends its process and this activity, once the process is gone, opens
 * the launcher in a fresh one (EXTRA_PLAY: and starts the game again).
 */
public class RestartActivity extends Activity {
    static final String EXTRA_PID = "pid";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        final int pid = getIntent().getIntExtra(EXTRA_PID, -1);
        final boolean play = getIntent().getBooleanExtra(LauncherActivity.EXTRA_PLAY, false);
        final boolean home = getIntent().getBooleanExtra(LauncherActivity.EXTRA_HOME, false);
        final Handler handler = new Handler(Looper.getMainLooper());
        final long deadline = System.currentTimeMillis() + 5000;
        handler.post(new Runnable() {
            @Override
            public void run() {
                if (pid > 0 && new File("/proc/" + pid).exists() && System.currentTimeMillis() < deadline) {
                    handler.postDelayed(this, 100);
                    return;
                }
                startActivity(new Intent(RestartActivity.this, LauncherActivity.class)
                    .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK)
                    .putExtra(LauncherActivity.EXTRA_PLAY, play)
                    .putExtra(LauncherActivity.EXTRA_HOME, home));
                finish();
            }
        });
    }
}
