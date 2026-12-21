#!/bin/sh
# One-command Dual-Mode Android APK build for Watch_Dogs (Disrupt Engine, Win64 DX11, arm64-v8a):
#   Clean-Room Lazy JIT APK (default, zero game files needed):
#     ./build.sh --lazy
#   Self-Build ARM64 AOT APK (with automatic Lazy-JIT fallback, from your own PC copy):
#     ./build.sh --aot "/path/to/Watch_Dogs" [--caps 0|7] [--tso 3]
#     ./build.sh "/path/to/Watch_Dogs"
set -e
ROOT=$(cd "$(dirname "$0")" && pwd)
cd "$ROOT"

MODE="lazy"
GAME=""
EXTRA_AOT_ARGS=""
while [ $# -gt 0 ]; do
  case "$1" in
    --lazy)
      MODE="lazy"; shift ;;
    --aot)
      MODE="aot"; GAME=${2:?--aot requires a path to your Watch_Dogs folder, ZIP, or watch_dogs.exe}; shift 2 ;;
    --caps|--tso|--limit|--jobs)
      EXTRA_AOT_ARGS="$EXTRA_AOT_ARGS $1 ${2:?$1 requires a value}"; shift 2 ;;
    -h|--help)
      echo "usage: ./build.sh [--lazy] | [--aot] <Watch_Dogs folder, ZIP, or watch_dogs.exe> [--caps 0|7] [--tso 3] [--limit N]"
      exit 0 ;;
    *)
      if [ -z "$GAME" ]; then
        MODE="aot"; GAME="$1"; shift
      else
        echo "unknown argument: $1" >&2; exit 2
      fi ;;
  esac
done

IMAGE=${WD_DOCKER_IMAGE:-wdrecomp-build:1}
if ! docker image inspect "$IMAGE" >/dev/null 2>&1; then
  echo "== building Docker image $IMAGE"
  docker build -t "$IMAGE" -f docker/Dockerfile docker
fi

if [ "$MODE" = "lazy" ]; then
  exec docker run --rm -v "$ROOT:/w" -w /w \
    -e JOBS="${JOBS:-}" \
    -e FORCE="${FORCE:-}" \
    -e WD_KEYSTORE="${WD_KEYSTORE:-}" \
    -e WD_KEYSTORE_PASSWORD="${WD_KEYSTORE_PASSWORD:-}" \
    -e WD_KEY_ALIAS="${WD_KEY_ALIAS:-}" \
    -e WD_KEY_PASSWORD="${WD_KEY_PASSWORD:-}" \
    "$IMAGE" sh tools/build.sh --lazy
fi

[ -e "$GAME" ] || { echo "$GAME does not exist" >&2; exit 2; }
if [ -d "$GAME" ]; then
  MOUNT=$(cd "$GAME" && pwd)
  ARG=/game
else
  MOUNT=$(cd "$(dirname "$GAME")" && pwd)
  ARG="/game/$(basename "$GAME")"
fi

# shellcheck disable=SC2086
exec docker run --rm -v "$ROOT:/w" -v "$MOUNT:/game:ro" -w /w \
  -e JOBS="${JOBS:-}" \
  -e FORCE="${FORCE:-}" \
  -e WD_KEYSTORE="${WD_KEYSTORE:-}" \
  -e WD_KEYSTORE_PASSWORD="${WD_KEYSTORE_PASSWORD:-}" \
  -e WD_KEY_ALIAS="${WD_KEY_ALIAS:-}" \
  -e WD_KEY_PASSWORD="${WD_KEY_PASSWORD:-}" \
  "$IMAGE" sh tools/build.sh --aot "$ARG" $EXTRA_AOT_ARGS
