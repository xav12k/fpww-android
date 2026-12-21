package io.github.belmantegu.usfivpc;

import android.content.Context;
import android.net.TrafficStats;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.SystemClock;

import java.io.File;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.NetworkInterface;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;

/**
 * Online play's side of the app (the runtime's network is runtime/src/net_udp.c): the switches GameActivity sets
 * before the game starts (USF_NET, USF_NET_NAME, USF_NET_PEER only when an address is set, and USF_NET_ID: one random
 * id per install, kept, so the other side knows this player again), this device's IPv4 addresses for the ONLINE page
 * (to type on the other side), the Wi-Fi multicast lock while the game runs (phones drop LAN broadcasts without it,
 * and the lobby search is one), and whether a match is going on now (UDP packets arrive at a match's rate: the
 * pause then leaves the game running, as the other player's game cannot wait).
 * In a Station-Z online room (the launcher asks StationOnline and hands the room here as intent extras), online play
 * is on even when the ONLINE page has it off (entering a room is asking for it), the lobby search goes straight to the
 * room's other members (their 10.144.0.N addresses, plus the typed address, if any: the broadcast often does not cross
 * the room's VPN), and the lobby name is the player's Station-Z @ when no name was typed.
 * What it does not do: open any socket itself, or check that an address answers.
 */
final class Online {
    private static final String KEY_ID = "netid";
    /** packets a second above which a match is going on (a match sends ~120 each way; a lobby search a few) */
    private static final long MATCH_RATE = 30;

    private WifiManager.MulticastLock lock;
    private long rx0 = -1, t0, lastRate;

    /** The device's name for the lobby when the player has not typed one: "Galaxy Tab S6 Lite" style, else the model. */
    static String defaultName() {
        String m = Build.MODEL == null ? "" : Build.MODEL.trim();
        if (m.isEmpty()) m = "Android";
        return Settings.clean(m, Settings.NAME_MAX);
    }

    static final String EXTRA_ROOM_PEERS = "stz_room_peers", EXTRA_ROOM_NAME = "stz_room_name";

    /** Puts the Station-Z room [r] on the game's intent [i] (read back by env). */
    static void putRoom(android.content.Intent i, br.com.stationz.cloud.StationOnline.Room r) {
        i.putExtra(EXTRA_ROOM_PEERS, r.peersCsv());
        if (r.name != null) i.putExtra(EXTRA_ROOM_NAME, r.name);
    }

    /**
     * The runtime's switches for this game (null value: unset). dataDir: where the runtime may have kept an id before;
     * game: the game's intent (the Station-Z room, when the launcher found one: putRoom).
     */
    static List<String[]> env(Context c, File dataDir, android.content.Intent game) {
        String roomPeers = game == null ? null : game.getStringExtra(EXTRA_ROOM_PEERS);
        String roomName = game == null ? null : game.getStringExtra(EXTRA_ROOM_NAME);
        boolean inRoom = roomPeers != null;
        List<String[]> e = new ArrayList<>();
        boolean on = inRoom || "true".equals(Settings.get(c, "net"));
        e.add(new String[] {"USF_NET", on ? "1" : "0"});
        e.add(new String[] {"USF_NET_ID", on ? String.valueOf(id(c, dataDir)) : null});
        boolean typedName = !Settings.app(c).getString("netname", "").isEmpty();
        String name = inRoom && !typedName && roomName != null ? Settings.clean(roomName, Settings.NAME_MAX) : Settings.get(c, "netname");
        e.add(new String[] {"USF_NET_NAME", on ? name : null});
        String peer = peers(Settings.get(c, "netpeer"), roomPeers);
        e.add(new String[] {"USF_NET_PEER", on && !peer.isEmpty() ? peer : null});
        return e;
    }

    /** The typed address [typed] and the room's [room] (comma-separated), without repeats; "" when neither. */
    static String peers(String typed, String room) {
        java.util.LinkedHashSet<String> all = new java.util.LinkedHashSet<>();
        for (String list : new String[] {typed, room})
            if (list != null) for (String a : list.split(",")) if (!a.trim().isEmpty()) all.add(a.trim());
        return String.join(",", all);
    }

    /**
     * This install's player id: made once and kept in the preferences. The first time it takes the one the runtime
     * already wrote (<data>/net_id.txt, from a game started before this setting), so the player stays the same.
     */
    static long id(Context c, File dataDir) {
        android.content.SharedPreferences p = c.getSharedPreferences(Settings.APP, Context.MODE_PRIVATE);
        long id = p.getLong(KEY_ID, 0);
        if (id != 0) return id;
        try {
            File f = new File(dataDir, "net_id.txt");
            if (f.isFile()) id = Long.parseLong(new String(Files.readAllBytes(f.toPath()), StandardCharsets.US_ASCII).trim());
        } catch (Exception ignored) {
            id = 0;
        }
        if (id <= 1 || id > 0x7FFFFFFFL) id = (new SecureRandom().nextInt() & 0x7FFFFFFFL) | 0x100;   /* never 1: the offline id */
        p.edit().putLong(KEY_ID, id).commit();
        return id;
    }

    /** This device's IPv4 addresses on its networks (Wi-Fi, a tether, Ethernet), for the other side to type. */
    static List<String> addresses() {
        List<String> out = new ArrayList<>();
        try {
            for (NetworkInterface n : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                if (!n.isUp() || n.isLoopback()) continue;
                for (InetAddress a : Collections.list(n.getInetAddresses()))
                    if (a instanceof Inet4Address && !a.isLoopbackAddress() && !a.isLinkLocalAddress()) out.add(a.getHostAddress());
            }
        } catch (Exception ignored) {
            /* no network: none */
        }
        return out;
    }

    /** The ONLINE page's "this device" value: the addresses, or NO NETWORK. */
    static String shownAddresses(Context c) {
        List<String> a = addresses();
        return a.isEmpty() ? MenuText.get(c, "nonet") : String.join(" · ", a);
    }

    /** While the game runs: LAN broadcasts reach the app (released on stop). */
    void start(Context c) {
        try {
            WifiManager w = (WifiManager) c.getApplicationContext().getSystemService(Context.WIFI_SERVICE);
            if (w == null || lock != null) return;
            lock = w.createMulticastLock("usfiv-lan");
            lock.setReferenceCounted(false);
            lock.acquire();
        } catch (RuntimeException e) {
            lock = null;                                    /* no Wi-Fi service: the broadcast may still work on a tether */
        }
        sample();
    }

    void stop() {
        if (lock != null && lock.isHeld()) lock.release();
        lock = null;
    }

    /** Called every couple of seconds while playing (cheap: a counter read): the rate since the last call. */
    void sample() {
        long rx = TrafficStats.getUidRxPackets(android.os.Process.myUid()), now = SystemClock.elapsedRealtime();
        lastRate = rx >= 0 && rx0 >= 0 && now > t0 ? (rx - rx0) * 1000 / (now - t0) : 0;
        rx0 = rx;
        t0 = now;
    }

    /** Whether packets came at a match's rate lately (the last period, or this one so far); unknown counters: no. */
    boolean inMatch() {
        long rx = TrafficStats.getUidRxPackets(android.os.Process.myUid()), dt = SystemClock.elapsedRealtime() - t0;
        long rate = rx >= 0 && rx0 >= 0 && dt >= 300 ? (rx - rx0) * 1000 / dt : 0;
        return Math.max(rate, lastRate) > MATCH_RATE;
    }
}
