package com.fpww.volvisionmods;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/** The DLC packs in Steam's list of the player's downloads (appmanifest_564230.acf), for the launcher to show. The game gets
 *  its answers from the same file: runtime/src/hle_steam.c. */
final class Dlc {
    private static final String[][] NAMES = {
        {"912460", "New Japan Pro-Wrestling"}, {"775630", "Fire Promoter"}, {"1037890", "NJPW Junior Heavyweight"}, {"766550", "NJPW 2018 Wrestler Pack"},
        {"1104260", "Stardom"}, {"1191162", "Stardom Part 2"}, {"1191160", "Champion Road Beyond"}, {"1121430", "Entrance Craft"}, {"1120540", "Move Craft"},
        {"1120550", "Parts Craft"}, {"758160", "Takayama Charity"}, {"1191161", "Takayama Charity 2"}, {"3932720", "Takayama Charity 3"}};

    static final String FILE = "appmanifest_564230.acf";

    /** the packs' names; null: no list with the game */
    static List<String> of(String game, File data) {
        for (File dir : new File[] {data, new File(game), new File(game, ".."), new File(game, "../..")}) {
            File f = new File(dir, FILE);
            if (!f.isFile() || f.length() > 1 << 18) continue;
            try {
                List<String> l = names(new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8));
                if (l != null) return l;
            } catch (Exception ignored) { }
        }
        return null;
    }

    /** the newest copy of Steam's list on the phone (also "appmanifest_564230 (1).acf", "….acf.txt"), at most 5 folders deep */
    static File find(File... roots) {
        File best = null;
        ArrayDeque<File> dirs = new ArrayDeque<>();
        ArrayDeque<Integer> deep = new ArrayDeque<>();
        for (File r : roots) { if (r.getPath().equals("/")) continue; dirs.add(r); deep.add(0); }
        for (int seen = 0; !dirs.isEmpty() && seen < 6000; seen++) {
            File d = dirs.poll();
            int at = deep.poll();
            File[] in = d.listFiles();
            if (in != null) for (File f : in) {
                String n = f.getName().toLowerCase(Locale.ROOT);
                if (f.isDirectory()) { if (at < 5 && !n.startsWith(".") && !(at == 0 && n.equals("android"))) { dirs.add(f); deep.add(at + 1); } }
                else if (n.startsWith("appmanifest_564230") && f.length() < 1 << 18 && (best == null || f.lastModified() > best.lastModified())) best = f;
            }
        }
        return best;
    }

    static List<String> names(String text) {
        if (!Pattern.compile("\"appid\"\\s+\"564230\"", Pattern.CASE_INSENSITIVE).matcher(text).find()) return null;
        String off = ",";
        for (Matcher m = Pattern.compile("\"DisabledDLC\"\\s+\"([0-9,]*)\"", Pattern.CASE_INSENSITIVE).matcher(text); m.find(); ) off += m.group(1) + ",";
        List<String> out = new ArrayList<>();
        for (Matcher m = Pattern.compile("\"dlcappid\"\\s+\"([0-9]+)\"", Pattern.CASE_INSENSITIVE).matcher(text); m.find(); ) {
            String id = m.group(1), name = "DLC " + id;
            if (off.contains("," + id + ",")) continue;
            for (String[] n : NAMES) if (n[0].equals(id)) name = n[1];
            if (!out.contains(name)) out.add(name);
        }
        return out;
    }
}
