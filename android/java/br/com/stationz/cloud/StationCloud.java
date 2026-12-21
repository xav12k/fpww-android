// Cliente do jogo para a nuvem de saves do Station-Z: conversa com o ContentProvider do app
// (`com.stationz.cloudsaves`). Sem o app instalado, sem login ou sem plano, nada acontece e o jogo
// segue normal. Quem decide plano, limites e conflitos é o app e o servidor.
package br.com.stationz.cloud;

import android.content.ContentProviderClient;
import android.content.Context;
import android.content.SharedPreferences;
import android.net.Uri;
import android.os.Bundle;
import android.os.ParcelFileDescriptor;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;

/** Operações da nuvem chamadas pela entrada (StationCloudGate) e ao sair do jogo. Rode fora da thread da tela. */
public final class StationCloud {
    static final String TAG = "StationCloud";
    /** Autoridades do app: a versão da loja e a de teste. */
    static final String[] AUTHORITIES = {"com.stationz.cloudsaves", "com.stationz.testeoff.cloudsaves"};
    private static final String PREFS = "stationz_cloud";

    private StationCloud() {}

    /** Resposta do `check`: o que fazer e, em `ask`, os textos da pergunta no idioma do app. */
    public static final class Check {
        public final String decision;
        public final String title;
        public final String body;
        public final String useCloud;
        public final String useLocal;
        /** Links da arte do jogo no catálogo (fundo largo e logo sem fundo), ou null. */
        public final String artBackground;
        public final String artLogo;

        Check(Bundle b) {
            decision = b == null ? "none" : b.getString("decision", "none");
            title = b == null ? null : b.getString("title");
            body = b == null ? null : b.getString("body");
            useCloud = b == null ? null : b.getString("use_cloud");
            useLocal = b == null ? null : b.getString("use_local");
            artBackground = b == null ? null : b.getString("art_background");
            artLogo = b == null ? null : b.getString("art_logo");
        }
    }

    /** Conexão com o provider do app e a autoridade que respondeu (a da loja ou a de teste). */
    static final class Conn implements AutoCloseable {
        final ContentProviderClient client;
        final String authority;

        Conn(ContentProviderClient client, String authority) {
            this.client = client;
            this.authority = authority;
        }

        Bundle call(String method, Bundle args) throws Exception {
            return client.call(authority, method, null, args);
        }

        ParcelFileDescriptor open(String path, String mode) throws Exception {
            return client.openFile(Uri.parse("content://" + authority + "/" + path), mode);
        }

        @Override
        public void close() {
            client.close();
        }
    }

    /** Pacote dono de cada autoridade em AUTHORITIES (mesma ordem). */
    static final String[] PACKAGES = {"com.stationz", "com.stationz.testeoff"};

    /**
     * SHA-256 dos certificados do Station-Z: o da versão oficial (CN=Station-Z) e o da versão de teste. Um app que
     * declare a mesma autoridade sem ser o Station-Z (num celular sem o Station-Z) não recebe save, conquistas nem
     * entrega zip ao jogo. Trocou a chave do Station-Z? Acrescente a nova aqui antes (e mantenha a antiga).
     */
    static final String[] TRUSTED_CERTS = {
        "95a844658881382b51219a345e757c24842b83d408c1bdba802436d36cdac420",
        "28c9f31d0f8df94bbfbab11fa1852f78ba7e17e021d8d7567a56bd07bab05596",
    };

    /**
     * A sessão do Station-Z que respondeu: a autoridade (oficial ou teste) e o `session` do `hello` (muda a cada login;
     * vazio num Station-Z antigo ou sem login). Serve de chave para lembrar o que já foi entregue.
     */
    static String session(Conn c, Bundle hello) {
        return c.authority + ":" + (hello == null ? "" : hello.getString("session", ""));
    }

    /** Conecta ao app, ou null se ele não estiver instalado (ou se quem responde não for o Station-Z). */
    static Conn connect(Context context) {
        for (int i = 0; i < AUTHORITIES.length; i++) {
            String a = AUTHORITIES[i];
            if (!trusted(context, a, PACKAGES[i])) continue;
            ContentProviderClient c = context.getContentResolver().acquireUnstableContentProviderClient(a);
            if (c != null) return new Conn(c, a);
        }
        return null;
    }

    /** Se a autoridade [authority] pertence ao pacote [pkg] e ele é assinado com um certificado do Station-Z. */
    @SuppressWarnings("deprecation")
    static boolean trusted(Context context, String authority, String pkg) {
        try {
            android.content.pm.PackageManager pm = context.getPackageManager();
            android.content.pm.ProviderInfo pi = pm.resolveContentProvider(authority, 0);
            if (pi == null || !pkg.equals(pi.packageName)) return false;
            android.content.pm.Signature[] sigs;
            if (android.os.Build.VERSION.SDK_INT >= 28) {
                android.content.pm.SigningInfo si =
                    pm.getPackageInfo(pkg, android.content.pm.PackageManager.GET_SIGNING_CERTIFICATES).signingInfo;
                if (si == null || si.hasMultipleSigners()) return false;
                sigs = si.getSigningCertificateHistory();
            } else {
                sigs = pm.getPackageInfo(pkg, android.content.pm.PackageManager.GET_SIGNATURES).signatures;
            }
            if (sigs == null || sigs.length == 0) return false;
            java.security.MessageDigest md = java.security.MessageDigest.getInstance("SHA-256");
            for (android.content.pm.Signature s : sigs) {
                StringBuilder hex = new StringBuilder();
                for (byte b : md.digest(s.toByteArray())) hex.append(String.format("%02x", b));
                for (String ok : TRUSTED_CERTS) if (ok.contentEquals(hex)) return true;
            }
        } catch (Exception e) {
            Log.i(TAG, "Station-Z não conferido (" + authority + "): " + e.getMessage());
        }
        return false;
    }

    /**
     * Compara o save do celular com o da nuvem (o app busca na rede, até uns 16 s).
     *
     * @return a decisão; `none` em qualquer erro (o jogo abre normal).
     */
    public static Check check(Context context, SaveFolders folders) {
        try (Conn c = connect(context)) {
            if (c == null) return new Check(null);
            Bundle args = new Bundle();
            String hash = folders.contentHash();
            if (hash != null) {
                args.putString("local_hash", hash);
                args.putLong("local_modified", folders.lastModified());
            }
            return new Check(c.call("check", args));
        } catch (Exception e) {
            Log.w(TAG, "check", e);
            return new Check(null);
        }
    }

    /** Baixa o save da nuvem e troca as pastas por ele. Devolve false em erro (o save atual fica). */
    public static boolean restore(Context context, SaveFolders folders) {
        try (Conn c = connect(context)) {
            if (c == null) return false;
            ParcelFileDescriptor pfd = c.open("download", "r");
            if (pfd == null) return false;
            // Cópia do save atual antes de trocar (ficam 3): o jogo pode somar as conquistas dela.
            File backup = folders.backup(backupDir(context));
            try (InputStream in = new FileInputStream(pfd.getFileDescriptor())) {
                folders.restoreFrom(in, context.getCacheDir());
            } finally {
                pfd.close();
            }
            prefs(context).edit().putString("last_backup", backup == null ? null : backup.getPath()).apply();
            String hash = folders.contentHash();
            if (hash != null) {
                Bundle args = new Bundle();
                args.putString("hash", hash);
                c.call("restored", args);
                prefs(context).edit().putString("pushed@" + session(c, c.call("hello", new Bundle())), hash).apply();
            }
            return true;
        } catch (Exception e) {
            Log.w(TAG, "restore", e);
            return false;
        }
    }

    /**
     * Entrega o save e as conquistas ao app, se mudaram desde a última entrega. Chamado sozinho
     * quando o jogo vai para segundo plano (StationCloudInit); o jogo também pode chamar depois de salvar.
     */
    public static void sync(Context context) {
        SaveFolders folders = SaveFolders.fromManifest(context);
        if (folders == null) return;
        try (Conn c = connect(context)) {
            if (c == null) return;
            SharedPreferences p = prefs(context);
            Bundle hello = c.call("hello", new Bundle());
            // O que já foi entregue é lembrado por sessão (qual Station-Z e qual login): trocar de conta, reinstalar o
            // Station-Z ou passar da versão de teste para a oficial entrega tudo de novo.
            String session = session(c, hello);
            String ach = folders.achievementsJson();
            String achHash = ach == null ? null : SaveFolders.hex(SaveFolders.sha256().digest(ach.getBytes("UTF-8")));
            if (achHash != null && !achHash.equals(p.getString("ach@" + session, null))) {
                Bundle args = new Bundle();
                args.putString("json", ach);
                c.call("achievements", args);
                sendIcons(c, folders);
                p.edit().putString("ach@" + session, achHash).apply();
            }
            // Sem login ou sem plano o save fica só no celular: nem monta o zip.
            if (hello == null || !hello.getBoolean("logged") || !hello.getBoolean("can_sync")) return;
            String hash = folders.contentHash();
            if (hash == null || hash.equals(p.getString("pushed@" + session, null))) return;
            ParcelFileDescriptor pfd = c.open("upload", "w");
            if (pfd == null) return;
            try (OutputStream out = new FileOutputStream(pfd.getFileDescriptor())) {
                folders.zipTo(out);
            } finally {
                pfd.close();
            }
            Bundle args = new Bundle();
            args.putString("hash", hash);
            args.putLong("modified", folders.lastModified());
            Bundle res = c.call("commit", args);
            if (res != null && res.getBoolean("queued", false)) p.edit().putString("pushed@" + session, hash).apply();
        } catch (SecurityException e) {
            Log.i(TAG, "jogo não liberado no Station-Z (pacote ou assinatura)");
        } catch (Exception e) {
            Log.w(TAG, "sync", e);
        }
    }

    /**
     * Entrega ao app os ícones locais das conquistas (AchievementIcons), para a tela de conquistas do Station-Z.
     * Um app Station-Z antigo, sem esse recurso, recusa: o resto da entrega (save e conquistas) segue normal.
     */
    private static void sendIcons(Conn c, SaveFolders folders) {
        try {
            java.util.Map<String, java.io.File> icons = AchievementIcons.find(folders.achievementFiles());
            if (icons.isEmpty()) return;
            ParcelFileDescriptor pfd = c.open("icons", "w");
            if (pfd == null) return;
            try (OutputStream out = new FileOutputStream(pfd.getFileDescriptor())) {
                AchievementIcons.zipTo(icons, out);
            } finally {
                pfd.close();
            }
            c.call("icons", new Bundle());
        } catch (Exception e) {
            Log.i(TAG, "ícones das conquistas não entregues: " + e.getMessage());
        }
    }

    /** Rodapé do aviso de conquista: sem o app Station-Z (nenhum rodapé). */
    public static final int FOOTER_NONE = 0;
    /** Rodapé do aviso de conquista: "Só neste celular" (app instalado, sem login ou sem plano). */
    public static final int FOOTER_PHONE = 1;
    /** Rodapé do aviso de conquista: "Salva na nuvem do Station-Z" (logado e com plano). */
    public static final int FOOTER_CLOUD = 2;

    /**
     * Qual rodapé o aviso de conquista mostra (veja sdk/GUIA-VISUAL-CONQUISTAS.md). Pergunta ao app Station-Z,
     * sem rede (o app responde do que já sabe). Chame fora da thread da tela, uma vez ao abrir o jogo, e guarde.
     *
     * @return {@link #FOOTER_NONE}, {@link #FOOTER_PHONE} ou {@link #FOOTER_CLOUD}.
     */
    public static int footerMode(Context context) {
        try (Conn c = connect(context)) {
            if (c == null) return FOOTER_NONE;
            Bundle hello = c.call("hello", new Bundle());
            if (hello == null) return FOOTER_NONE;
            return hello.getBoolean("logged") && hello.getBoolean("can_sync") ? FOOTER_CLOUD : FOOTER_PHONE;
        } catch (SecurityException e) {
            return FOOTER_NONE; // jogo não liberado no catálogo: a nuvem não vale para ele
        } catch (Exception e) {
            return FOOTER_NONE;
        }
    }

    /** Pasta das cópias de segurança feitas antes de restaurar (`files/stationz_cloud/backups`). */
    public static File backupDir(Context context) {
        return new File(context.getFilesDir(), "stationz_cloud/backups");
    }

    /**
     * Cópia de segurança da última restauração (zip com `save/...`), ou null. O jogo usa para não perder conquista
     * ganha: lê o arquivo de conquistas dela e soma com o restaurado (fica a data mais antiga de cada uma).
     */
    public static File lastBackup(Context context) {
        String path = prefs(context).getString("last_backup", null);
        return path == null ? null : new File(path);
    }

    private static SharedPreferences prefs(Context context) {
        return context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
    }
}
