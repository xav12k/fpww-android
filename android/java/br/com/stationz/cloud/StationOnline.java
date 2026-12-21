// A sala online do Station-Z para o jogo (docs/ONLINE_SALAS.md do Station-Z): quando a pessoa entra numa sala pelo
// app e abre o jogo, o app já ligou a LAN virtual (VPN 10.144.0.0/24) com os amigos. Esta classe pergunta ao app em
// que sala o celular está, para o jogo procurar a partida direto nos IPs dos outros membros, sem a pessoa digitar
// endereço (a busca por broadcast muitas vezes não passa pela VPN).
// O que não faz: abrir socket, ligar a VPN ou conferir se os IPs respondem; isso é do app e do próprio jogo.
package br.com.stationz.cloud;

import android.content.ContentProviderClient;
import android.content.Context;
import android.os.Bundle;
import android.util.Log;

import java.util.Arrays;
import java.util.Collections;
import java.util.List;

/** Consulta da sala online. Rode fora da thread da tela (é uma chamada entre apps, rápida, sem rede). */
public final class StationOnline {
    private StationOnline() {}

    /** A sala em que este celular está agora, ligada pelo Station-Z. */
    public static final class Room {
        /** Meu IP na LAN virtual (10.144.0.N). */
        public final String myIp;
        /** IP de quem criou a sala, ou null se o app não informou. */
        public final String hostIp;
        /** Se fui eu que criei a sala (em geral, quem cria a partida no jogo). */
        public final boolean isHost;
        /** IPs dos outros membros (sem o meu), na ordem da sala. */
        public final List<String> peers;
        /** Meu @ no Station-Z (bom nome para o lobby do jogo), ou null. */
        public final String name;
        /** Pacote do jogo escolhido na sala, ou null (sala sem jogo definido). */
        public final String roomGame;

        Room(Bundle b) {
            myIp = b.getString("my_ip");
            hostIp = b.getString("host_ip");
            isHost = b.getBoolean("is_host", false);
            String[] p = b.getStringArray("peers");
            peers = p == null ? Collections.<String>emptyList() : Collections.unmodifiableList(Arrays.asList(p));
            name = b.getString("name");
            roomGame = b.getString("room_game");
        }

        /** Os IPs dos outros membros separados por vírgula ("" sem ninguém), como os jogos costumam pedir. */
        public String peersCsv() {
            StringBuilder s = new StringBuilder();
            for (String ip : peers) {
                if (s.length() > 0) s.append(',');
                s.append(ip);
            }
            return s.toString();
        }

        /** Se a sala é de outro jogo que não o pacote [myPackage] (null = sala sem jogo, vale para qualquer um). */
        public boolean isForOtherGame(String myPackage) {
            return roomGame != null && !roomGame.equals(myPackage);
        }
    }

    /**
     * A sala ligada agora, ou null: sem o app, app antigo (sem a sala), jogo não liberado no catálogo, ou fora de
     * sala. Pergunta a cada versão do app instalada (a da loja e a de teste) e fica com a que está numa sala.
     */
    public static Room room(Context context) {
        for (int i = 0; i < StationCloud.AUTHORITIES.length; i++) {
            String a = StationCloud.AUTHORITIES[i];
            if (!StationCloud.trusted(context, a, StationCloud.PACKAGES[i])) continue;
            ContentProviderClient c = context.getContentResolver().acquireUnstableContentProviderClient(a);
            if (c == null) continue;
            try {
                Bundle b = c.call(a, "online", null, new Bundle());
                if (b != null && b.getBoolean("in_room", false) && b.getString("my_ip") != null) return new Room(b);
            } catch (SecurityException e) {
                Log.i(StationCloud.TAG, "jogo não liberado no Station-Z (" + a + ")");
            } catch (Exception e) {
                // App antigo sem o método `online` (IllegalArgumentException) ou o app caiu: sem sala.
                Log.i(StationCloud.TAG, "sala online indisponível (" + a + "): " + e.getMessage());
            } finally {
                c.close();
            }
        }
        return null;
    }
}
