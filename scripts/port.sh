#!/usr/bin/env bash
# Print the serial port of one of the knob's chips, found by USB vendor ID (other usbmodem
# devices, like a monitor's controls, are ignored).
#   scripts/port.sh        the ESP32-S3 (Espressif 0x303a: USB-Serial/JTAG, also in bootloader mode)
#   scripts/port.sh esp32  the ESP32 behind the CH340 (WCH 0x1a86; the other USB-C plug orientation)
set -euo pipefail
case "${1:-s3}" in
  s3)    vid=0x303a; hint="plug the knob in (USB-C orientation that reaches the S3)" ;;
  esp32) vid=0x1a86; hint="flip the USB-C plug to reach the ESP32 (CH340)" ;;
  *)     echo "usage: scripts/port.sh [s3|esp32]" >&2; exit 2 ;;
esac
port=$(python3 - "$vid" <<'EOF'
import sys
from serial.tools import list_ports
vid = int(sys.argv[1], 16)
for p in list_ports.comports():
    if p.vid == vid and p.device.startswith("/dev/cu."):
        print(p.device)
        break
EOF
)
[[ -n $port ]] || { echo "no knob chip with USB vendor $vid: $hint" >&2; exit 1; }
echo "$port"
