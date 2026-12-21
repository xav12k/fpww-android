// Liga a entrega automática ao sair do jogo: este ContentProvider (não exportado) é criado pelo
// Android quando o processo do jogo abre, antes de qualquer atividade, e registra um observador das
// atividades. Entrega o save e as conquistas ao Station-Z numa thread própria quando a última atividade
// some da tela (jogo minimizado ou fechado) ou quando a atividade do jogo (`GAME_ACTIVITY` no application)
// para, mesmo que a tela inicial do jogo volte. O jogo não precisa chamar nada.
package br.com.stationz.cloud;

import android.app.Activity;
import android.app.Application;
import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;

import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/** Inicialização automática da biblioteca (padrão de bibliotecas Android, sem código no jogo). */
public class StationCloudInit extends ContentProvider {
    /** Uma entrega por vez, em ordem. */
    private static final ExecutorService QUEUE = Executors.newSingleThreadExecutor();

    @Override
    public boolean onCreate() {
        Context ctx = getContext();
        if (ctx == null || SaveFolders.fromManifest(ctx) == null) return true;
        final Context app = ctx.getApplicationContext();
        final String game = gameActivity(app);
        ((Application) app).registerActivityLifecycleCallbacks(new Application.ActivityLifecycleCallbacks() {
            private int started = 0;

            @Override public void onActivityStarted(Activity a) { started++; }

            @Override public void onActivityStopped(Activity a) {
                started = Math.max(0, started - 1);
                // A entrada (StationCloudGate) para antes do jogo abrir: não conta como saída.
                if (a instanceof StationCloudGate) return;
                boolean isGame = game != null && a.getClass().getName().equals(game);
                if (started == 0 || isGame) QUEUE.execute(() -> StationCloud.sync(app));
            }

            @Override public void onActivityCreated(Activity a, Bundle b) {}
            @Override public void onActivityResumed(Activity a) {}
            @Override public void onActivityPaused(Activity a) {}
            @Override public void onActivitySaveInstanceState(Activity a, Bundle b) {}
            @Override public void onActivityDestroyed(Activity a) {}
        });
        return true;
    }

    /** Nome completo da atividade do jogo (meta-data `GAME_ACTIVITY` do application), ou null. */
    private static String gameActivity(Context app) {
        try {
            Bundle meta = app.getPackageManager()
                .getApplicationInfo(app.getPackageName(), android.content.pm.PackageManager.GET_META_DATA).metaData;
            String name = meta == null ? null : meta.getString(StationCloudGate.META_GAME_ACTIVITY);
            if (name == null) return null;
            return name.startsWith(".") ? app.getPackageName() + name : name;
        } catch (Exception e) {
            return null;
        }
    }

    // O resto da interface não é usado.
    @Override public Cursor query(Uri u, String[] p, String s, String[] a, String o) { return null; }
    @Override public String getType(Uri uri) { return null; }
    @Override public Uri insert(Uri uri, ContentValues values) { return null; }
    @Override public int delete(Uri uri, String s, String[] a) { return 0; }
    @Override public int update(Uri uri, ContentValues v, String s, String[] a) { return 0; }
}
