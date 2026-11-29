#!/usr/bin/env bash
# Read the whole 16 MB flash of the knob's ESP32-S3 into backups/ (read-only, never overwrites).
#   scripts/backup-s3.sh PORT      e.g. /dev/cu.usbmodem1101
# Flip the USB-C plug first: one orientation reaches the ESP32 (CH340), the other the S3 (native USB).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PORT=${1:?usage: scripts/backup-s3.sh PORT}
OUT="$ROOT/backups/esp32-s3r8_factory_16MB.bin"
[[ -e $OUT ]] && { echo "refusing: $OUT exists" >&2; exit 1; }
mkdir -p "$ROOT/backups"
esptool --chip esp32s3 -p "$PORT" -b 921600 read-flash 0 ALL "$OUT.part"
mv "$OUT.part" "$OUT"
shasum -a 256 "$OUT"
