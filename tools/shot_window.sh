#!/bin/sh
# Screenshot of the running game's window for docs/media: starts private/build/usfiv with SDL on X11 (XWayland, so
# ImageMagick's `import` can grab the window by its title), waits, captures the window, stops the game.
# usage: sh tools/shot_window.sh <out.jpg> [seconds to wait, default 20]
# The game log of that run goes to private/shot_run.log.
set -u
OUT=${1:?output jpg}
WAIT=${2:-20}
SDL_VIDEO_DRIVER=x11 ${USFIV_BIN:-./private/build/usfiv} > private/shot_run.log 2>&1 &
PID=$!
sleep "$WAIT"
if kill -0 "$PID" 2>/dev/null; then
  import -window "SSFIVAE (USFIV-PC, native)" -quality 90 "$OUT" && echo "wrote $OUT"
  kill "$PID"
else
  echo "the game exited before the screenshot; see private/shot_run.log"
fi
