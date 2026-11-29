#!/usr/bin/env python3
"""Send one command line to the S3's console, then show its replies.
   python3 scripts/console.py PORT WORD [WORD...]     e.g. console.py /dev/cu.usbmodem1101 wifi "My Net" secret
   Each word is quoted for the device, so spaces and quotes survive. Commands: wifi, host, net.

   On macOS, opening the USB-Serial-JTAG port can reset the S3 even with DTR/RTS held low. A line sent
   during boot is lost, so this waits for the device's reply and, if the chip rebooted or stayed silent,
   waits for "PET ready" (console up) and sends the line again."""
import sys, time
import serial

if len(sys.argv) < 3:
    sys.exit(__doc__)
port, words = sys.argv[1], sys.argv[2:]

# First words of every reply the console prints for a command (pet/main/console.c, net.c).
REPLIES = ("wifi saved", "wifi not saved", "net: ", "host saved", "host cleared", "bad host", "commands:", "line too long")
BOOT_MARKS = ("ESP-ROM", "rst:", "app_main")
READY = "PET ready"
ATTEMPTS = 3


def quote(w):
    return '"' + w.replace("\\", "\\\\").replace('"', '\\"') + '"'


line = (" ".join([words[0]] + [quote(w) for w in words[1:]]) + "\n").encode()


def open_port():
    end = time.time() + 15
    while True:
        try:
            s = serial.Serial()
            s.port, s.baudrate, s.timeout = port, 115200, 0.2
            s.dtr = s.rts = False
            s.open()
            return s
        except (serial.SerialException, OSError):
            if time.time() > end:
                raise
            time.sleep(0.3)  # the port re-enumerates after a reset


def read_until(s, done, secs):
    """Read for up to secs; returns (text, matched). Reopens the port if it drops (reset)."""
    buf, end = "", time.time() + secs
    while time.time() < end:
        try:
            data = s.read(4096)
        except (serial.SerialException, OSError):
            s.close()
            s = open_port()
            continue
        if data:
            buf += data.decode("utf-8", "replace")
            if done(buf):
                return s, buf, True
    return s, buf, False


s = open_port()
for attempt in range(1, ATTEMPTS + 1):
    s.reset_input_buffer()
    s.write(line)
    s.flush()
    s, out, ok = read_until(s, lambda b: any(r in b for r in REPLIES), 2.5)
    replies = [l for l in out.splitlines() if l.startswith(REPLIES)]
    if ok:
        # let multi-line replies finish, then print only the console's answer
        s, more, _ = read_until(s, lambda b: False, 0.5)
        replies = [l for l in (out + more).splitlines() if l.startswith(REPLIES)]
        print("\n".join(replies))
        break
    booted = any(m in out for m in BOOT_MARKS)
    print(f"no reply (attempt {attempt}/{ATTEMPTS}{', device rebooted' if booted else ''}); waiting for the console...",
          file=sys.stderr)
    if READY not in out:
        s, _, _ = read_until(s, lambda b: READY in b, 25)
    time.sleep(0.5)  # console task starts just before "PET ready"
else:
    s.close()
    sys.exit("the device never answered: check the port and that desk-pet firmware is running")
s.close()
