#!/usr/bin/env bash
# Flash an app built by scripts/idf.sh to the knob's ESP32-S3 from the host (Docker has no USB).
#   scripts/flash.sh PORT [APP]    APP default: pet
# Refuses to run until the S3 factory backup exists in backups/ (scripts/backup-s3.sh, or a symlink to
# desk-arcade/backups).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PORT=${1:?usage: scripts/flash.sh PORT [APP]}
APP=${2:-pet}
B="$ROOT/$APP/build"
[[ -f "$ROOT/backups/esp32-s3r8_factory_16MB.bin" ]] || { echo "no S3 backup in $ROOT/backups: run scripts/backup-s3.sh $PORT, or ln -s ../desk-arcade/backups backups" >&2; exit 1; }
[[ -f "$B/flash_args" ]] || { echo "no build: scripts/idf.sh idf.py build" >&2; exit 1; }
cd "$B"
esptool --chip esp32s3 -p "$PORT" -b 921600 --before default-reset --after hard-reset write-flash @flash_args
