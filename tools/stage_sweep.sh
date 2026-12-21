#!/bin/sh
# Stage sweep: plays every stage of the stage select in Versus -> CPU vs CPU (both fighters played by the game's own
# AI; default characters, Juri vs Hakan), one run per stage, and takes renderer screenshots: the stage select with the
# stage's name, then the fight every 300 frames. Same method as the Xbox 360 port's tools/stage_sweep.ps1.
# The stage select is a 5-column grid whose cell 0 (top left) is "Random": stage k is k/5 presses down and k%5 right.
# Pictures go to private/sweep/stage_NN/ (s-FFFFF.jpg + sheet.jpg), the log to private/sweep/stage_NN/run.log.
# usage: sh tools/stage_sweep.sh [first=1] [last=28] [parallel=3] [seconds=175]   (USF_SWEEP_RES=2560x1080: that resolution;
#        USF_SWEEP_INI="FrameRate=VARIABLE;VSync=OFF": other config.ini keys)
set -u
FIRST=${1:-1}; LAST=${2:-28}; PAR=${3:-3}; SECS=${4:-175}

menu() {   # title -> save dialogs -> main menu -> Versus -> CPU vs CPU -> settings -> both characters
  m=""
  for f in $(seq 700 150 1500); do m="$m$f-$((f+12)):S;"; done
  for f in 1600 1750 1900 2050; do m="$m$f-$((f+12)):A;"; done
  m="${m}2200-2206:D;2300-2306:A;2500-2506:D;2560-2566:D;2650-2656:A;2850-2856:A;"
  for f in $(seq 3050 200 4650); do m="$m$f-$((f+12)):A;"; done   # character, costume, ultra, handicap, x2
  echo "$m"
}

one() {
  k=$1; d=private/sweep/$(printf stage_%02d "$k")
  rm -rf "$d"; mkdir -p "$d"
  in=$(menu); f=4900
  i=0; while [ $i -lt $((k / 5)) ]; do in="$in$f-$((f+6)):D;"; f=$((f+40)); i=$((i+1)); done
  i=0; while [ $i -lt $((k % 5)) ]; do in="$in$f-$((f+6)):R;"; f=$((f+40)); i=$((i+1)); done
  in="$in$((f+40))-$((f+46)):A;"
  shots="$((f+20)),$(seq -s, $((f+1300)) 300 $((f+3400)))${USF_SWEEP_SHOTS:+,$USF_SWEEP_SHOTS}"   # USF_SWEEP_SHOTS: more frames
  rm -rf "$d.data"; mkdir -p "$d.data"                # own data folder: parallel runs must not share files
  cp -r "$HOME/.local/share/usfiv-pc/drive_c" "$d.data/" 2>/dev/null
  ini="$d.data/drive_c/Users/player/Documents/CAPCOM/SUPERSTREETFIGHTERIV/config.ini"
  [ -n "${USF_SWEEP_RES:-}" ] && sed -i "s/^Resolution=.*/Resolution=$USF_SWEEP_RES/" "$ini"
  for kv in $(echo "${USF_SWEEP_INI:-}" | tr ';' ' '); do      # USF_SWEEP_INI="FrameRate=VARIABLE;VSync=OFF"
    sed -i "s/^${kv%%=*}=.*/$kv/" "$ini"
  done
  USF_DATA="$PWD/$d.data" USF_NO_MOVIES=1 USF_HEADLESS=1 USF_NOVSYNC=1 USF_ALWAYS_FOCUS=1 USF_INPUT="$in" USF_SHOT="$shots" USF_SHOT_DIR="$PWD/$d" \
    timeout -s KILL "$SECS" ./private/build/usfiv > "$d/run.log" 2>&1
  for p in "$d"/*.ppm; do                       # a picture cut short by the kill is dropped
    [ -f "$p" ] && { [ "$(stat -c %s "$p")" -ge 2764800 ] || rm -f "$p"; }   # (a 1280x720 picture or larger)
  done
  .venv/bin/python -I tools/shots_to_jpg.py "$d" "$d/s" > /dev/null
  .venv/bin/python -I tools/contact_sheet.py "$d" "$d/sheet.jpg" > /dev/null
  rm -f "$d"/*.ppm; rm -rf "$d.data"
  echo "$(basename "$d"): $(grep -c -E 'STOP|FATAL' "$d/run.log") stops, $(grep -c 'despejou\|dumped' "$d/run.log") crashes, $(grep fps "$d/run.log" | tail -1)"
}

k=$FIRST
while [ $k -le "$LAST" ]; do
  n=0
  while [ $n -lt "$PAR" ] && [ $k -le "$LAST" ]; do one $k & k=$((k+1)); n=$((n+1)); done
  wait
done
