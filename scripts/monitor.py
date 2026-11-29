#!/usr/bin/env python3
"""Print the S3 console for N seconds (default 90), without resetting the chip.
   Reconnects if the port drops (USB-Serial-JTAG re-enumerates after a reset).
   python3 scripts/monitor.py PORT [SECONDS]"""
import sys, time
import serial

port, secs = sys.argv[1], float(sys.argv[2]) if len(sys.argv) > 2 else 90
end = time.time() + secs
while time.time() < end:
    try:
        s = serial.Serial()
        s.port, s.baudrate, s.timeout = port, 115200, 0.2
        s.dtr = s.rts = False
        s.open()
        while time.time() < end:
            data = s.read(4096)
            if data:
                sys.stdout.write(data.decode("utf-8", "replace"))
                sys.stdout.flush()
        s.close()
    except (serial.SerialException, OSError):
        time.sleep(0.3)
