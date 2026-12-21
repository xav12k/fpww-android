#!/bin/sh
# Online test: two instances of the port on this machine play a Ranked Match against each other over our own network
# (runtime/src/net_udp.c), headless and muted, at low priority, 58 s each. Instance 1 ("Ryu-PC1", id 1) creates the
# match (Multiplayer Battle -> Ranked Match -> Create Match), instance 2 ("Ken-PC2", id 2) finds it with Quick Match;
# both press READY, pick the cursor's fighter (Juri / Hakan) and play: the scripted pads walk and press buttons.
# Menus run at twice the speed until the match's input stream starts (USF_TIMESCALE=2, USF_TIMESCALE_UNTIL=battle),
# so a fight fits in the 58 s; the fight itself runs at normal speed. Every fight frame's scene hash is logged
# (USF_SCENE_HASH) and tools/net_sync_check.py compares the two logs; shots of both screens go to <work>/p1, p2.
# Each instance uses its own copy of the data folder (<work>/d1, d2: made once from ~/.local/share/usfiv-pc, or
# $USF_NET_TEST_DATA); the game asks for its benchmark before multiplayer, so the copies get a result line
# (SystemRank=A in config.ini) instead of running it.
# usage: sh tools/net_pair_test.sh <work dir> [binary=private/build/usfiv]
# What it does not do: test across machines, NAT, or a real Steam.
set -u
W=${1:?usage: net_pair_test.sh <work dir> [binary]}
BIN=${2:-$PWD/private/build/usfiv}
SRC=${USF_NET_TEST_DATA:-$HOME/.local/share/usfiv-pc}
mkdir -p "$W"
for d in d1 d2; do
  if [ ! -d "$W/$d" ]; then
    cp -r "$SRC" "$W/$d" || exit 1
    INI="$W/$d/drive_c/Users/player/Documents/CAPCOM/SUPERSTREETFIGHTERIV/config.ini"
    [ -f "$INI" ] && sed -i 's/^SystemSpeed=.*/SystemSpeed=1.00000/; s/^SystemRank=.*/SystemRank=A/' "$INI"
  fi
done
# title (Start), main menu: Multiplayer Battle, the network notice, Ranked Match
BASE="100-780/40:S;860-865:D;920-925:D;980-986:A;1250-1256:A;1450-1456:A"
# 1: Create Match + confirm; READY 90 frames after the other player joined; then A (picks) and, in the fight, walk
#    forward and light punches
IN1="$BASE;1600-1605:D;1660-1665:D;1720-1726:A;1900-1906:A;joined+90-96:A;joined+420-3000/30:A;battle+60-200:R;battle+30-1500/20:X"
# 2: Quick Match; READY when inside; then the same, walking back and medium punches
IN2="$BASE;1950-1956:A;entered+90-96:A;entered+420-3000/30:A;battle+250-400:L;battle+40-1500/25:Y"
SHOTS="battle+420,battle+700,battle+900"
run() {   # id name script out
  mkdir -p "$4"
  USF_EXPORT=0 USF_NO_MOVIES=1 USF_HEADLESS=1 USF_NOVSYNC=1 USF_ALWAYS_FOCUS=1 USF_DATA="$W/d$1" USF_NET_ID=$1 \
  USF_NET_NAME=$2 USF_NET_LOG=1 USF_INPUT="$3" USF_TIMESCALE=2 USF_TIMESCALE_UNTIL=battle USF_SCENE_HASH="battle+0-1500" \
  USF_SHOT="$SHOTS" USF_SHOT_DIR="$4" timeout -s KILL 58 nice -n 19 "$BIN" > "$4/run.log" 2>&1
}
run 1 Ryu-PC1 "$IN1" "$W/p1" &
run 2 Ken-PC2 "$IN2" "$W/p2" &
wait
for p in p1 p2; do
  echo "== $p"
  grep -E 'input event|lobby .* (created|entered)|joined lobby|STOP|NOT IMPLEMENTED' "$W/$p/run.log"
  grep 'usf: p2p ' "$W/$p/run.log" | tail -2
done
[ -x .venv/bin/python ] && .venv/bin/python -I tools/shots_to_jpg.py "$W/p1" "$W/p1/s" > /dev/null 2>&1
[ -x .venv/bin/python ] && .venv/bin/python -I tools/shots_to_jpg.py "$W/p2" "$W/p2/s" > /dev/null 2>&1
python3 -I tools/net_sync_check.py "$W/p1/run.log" "$W/p2/run.log"
