// Entrada do jogo: antes de o jogo ler o save, pergunta ao Station-Z se há um save na nuvem diferente do
// celular e, se houver, mostra a pergunta "qual save usar" (o dono pediu "sempre perguntar").
// Dois jeitos de usar:
// - como atividade LAUNCHER: depois abre a atividade do jogo (`br.com.stationz.cloud.GAME_ACTIVITY`);
// - chamada pela tela inicial do próprio jogo com `startActivityForResult(StationCloudGate.intent(ctx), n)`:
//   só confere e devolve RESULT_OK (com `EXTRA_RESTORED`), e a tela inicial abre o jogo.
package br.com.stationz.cloud;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.PackageManager;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;

import java.util.concurrent.atomic.AtomicBoolean;

/** Atividade de entrada que confere a nuvem e abre o jogo. */
public class StationCloudGate extends Activity {
    /** meta-data (na própria atividade ou no application) com o nome da atividade do jogo. */
    public static final String META_GAME_ACTIVITY = "br.com.stationz.cloud.GAME_ACTIVITY";
    /** Extra: devolver o resultado em vez de abrir o jogo. */
    public static final String EXTRA_FOR_RESULT = "br.com.stationz.cloud.FOR_RESULT";
    /** Extra do resultado: true se o save da nuvem foi aplicado. */
    public static final String EXTRA_RESTORED = "br.com.stationz.cloud.RESTORED";
    /** Tempo máximo esperando o app responder antes de abrir o jogo mesmo assim. */
    private static final long TIMEOUT_MS = 20_000;

    private final Handler main = new Handler(Looper.getMainLooper());
    private final AtomicBoolean done = new AtomicBoolean(false);
    private volatile boolean restored = false;

    /** Intent para a tela inicial do jogo chamar com `startActivityForResult` antes de abrir o jogo. */
    public static Intent intent(android.content.Context context) {
        return new Intent(context, StationCloudGate.class).putExtra(EXTRA_FOR_RESULT, true);
    }

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        final SaveFolders folders = SaveFolders.fromManifest(this);
        if (folders == null || state != null) {
            openGame();
            return;
        }
        main.postDelayed(this::openGame, TIMEOUT_MS);
        new Thread(() -> {
            StationCloud.Check check = StationCloud.check(this, folders);
            final boolean asking = "ask".equals(check.decision) && check.title != null;
            android.graphics.Bitmap[] art = new android.graphics.Bitmap[2];
            if (asking) {
                // Vai perguntar: o prazo de abrir o jogo sozinho não vale mais (a pessoa decide sem pressa), e dá tempo
                // de baixar a arte do jogo para a pergunta (até 3 s cada; sem ela, a pergunta sai sem imagem).
                main.removeCallbacksAndMessages(null);
                art[0] = CloudChoiceDialog.download(check.artBackground);
                art[1] = CloudChoiceDialog.download(check.artLogo);
            }
            main.post(() -> {
                if (done.get()) return;
                if (asking) ask(folders, check, art[0], art[1]);
                else {
                    if ("push".equals(check.decision)) syncInBackground();
                    openGame();
                }
            });
        }, "stationz-cloud-check").start();
    }

    /** Mostra a pergunta; a resposta troca o save (nuvem) ou envia o do celular. */
    private void ask(SaveFolders folders, StationCloud.Check check, android.graphics.Bitmap background,
                     android.graphics.Bitmap logo) {
        main.removeCallbacksAndMessages(null); // a pessoa decide sem pressa
        // No visual do Station-Z (CloudChoiceDialog), e não na caixa padrão do Android.
        CloudChoiceDialog.show(this, check, background, logo,
            () -> new Thread(() -> {
                boolean ok = StationCloud.restore(this, folders);
                restored = ok;
                if (!ok) Log.w(StationCloud.TAG, "não deu para baixar o save da nuvem; segue o do celular");
                main.post(this::openGame);
            }, "stationz-cloud-restore").start(),
            () -> {
                syncInBackground();
                openGame();
            });
    }

    private void syncInBackground() {
        final android.content.Context app = getApplicationContext();
        new Thread(() -> StationCloud.sync(app), "stationz-cloud-sync").start();
    }

    /** Abre a atividade do jogo (uma vez) e fecha esta. */
    private void openGame() {
        if (!done.compareAndSet(false, true)) return;
        main.removeCallbacksAndMessages(null);
        if (getIntent() != null && getIntent().getBooleanExtra(EXTRA_FOR_RESULT, false)) {
            setResult(RESULT_OK, new Intent().putExtra(EXTRA_RESTORED, restored));
            finish();
            overridePendingTransition(0, 0);
            return;
        }
        String target = gameActivity();
        if (target == null) {
            Log.e(StationCloud.TAG, "falta o meta-data " + META_GAME_ACTIVITY);
            finish();
            return;
        }
        Intent intent = new Intent();
        intent.setClassName(this, target.startsWith(".") ? getPackageName() + target : target);
        Intent from = getIntent();
        if (from != null) {
            if (from.getExtras() != null) intent.putExtras(from.getExtras());
            intent.setData(from.getData());
        }
        startActivity(intent);
        finish();
        overridePendingTransition(0, 0);
    }

    /** Nome da atividade do jogo, do meta-data desta atividade ou do application. */
    String gameActivity() {
        try {
            ActivityInfo info = getPackageManager().getActivityInfo(getComponentName(), PackageManager.GET_META_DATA);
            if (info.metaData != null && info.metaData.getString(META_GAME_ACTIVITY) != null) {
                return info.metaData.getString(META_GAME_ACTIVITY);
            }
            Bundle app = getPackageManager().getApplicationInfo(getPackageName(), PackageManager.GET_META_DATA).metaData;
            return app == null ? null : app.getString(META_GAME_ACTIVITY);
        } catch (PackageManager.NameNotFoundException e) {
            return null;
        }
    }
}
