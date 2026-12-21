#!/bin/sh
# Unattended play test: runs private/build/usfiv with a scripted pad (Start on the title, then A every 150 frames,
# which walks title -> save dialogs -> main menu -> Arcade -> character select -> a fight), takes renderer screenshots
# every STEP frames and writes a contact sheet. Logs to private/play/run.log, pictures to private/play/.
# usage: sh tools/play_test.sh [seconds=200] [first shot frame=1400] [step=300] [extra USF_INPUT entries]
set -u
SECS=${1:-200}; FIRST=${2:-1400}; STEP=${3:-300}; EXTRA=${4:-}
rm -rf private/play; mkdir -p private/play
IN=""
for f in $(seq 700 150 1500); do IN="$IN$f-$((f+6)):S;"; done
for f in $(seq 1600 150 30000); do IN="$IN$f-$((f+6)):A;"; done
LAST=$((SECS * 60))
USF_NO_MOVIES=1 USF_HEADLESS=1 USF_NOVSYNC=1 USF_ALWAYS_FOCUS=1 USF_INPUT="$EXTRA$IN" USF_SHOT=$(seq -s, "$FIRST" "$STEP" "$LAST") USF_SHOT_DIR=$PWD/private/play \
  timeout -s KILL "$SECS" ./private/build/usfiv > private/play/run.log 2>&1
grep -E "STOP|FATAL" -A3 private/play/run.log | head -6
grep fps private/play/run.log | tail -3
.venv/bin/python -I tools/shots_to_jpg.py private/play private/play/s > /dev/null
.venv/bin/python -I tools/contact_sheet.py private/play private/play/sheet.jpg
