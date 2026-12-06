#!/usr/bin/env python3
"""Find the board's port to flash it, asking a shipping build to restart into its ROM bootloader first.

  update_mode.py [--wait SECONDS]   prints the port, or exits 1 saying why not

tools/flash.sh runs this (with esptool's own Python, which has pyserial). The board shows up as one of:
  - 303a:1001, USB-Serial-JTAG: its ROM bootloader, or a bring-up build. esptool resets either into the bootloader
    itself, so this is the port to flash.
  - 303a:4004, the VocaKey keyboard: a shipping build. Its console takes one request, "vocakey update"
    (components/core/include/core/updreq.h): the device then asks on its screen, and a tap on Restart brings up the
    bootloader, as 303a:1001 (main/ui/ui_update.h). The computer can only ask, unless the device is set to update
    without asking (Settings, Updates): it then restarts by itself.
"""
import argparse
import sys
import time

from serial import Serial
from serial.tools import list_ports

ESPRESSIF = 0x303A
JTAG = 0x1001      # USB-Serial-JTAG: the ROM bootloader, or a bring-up build's console
KEYBOARD = 0x4004  # the shipping build's composite keyboard (main/hid_kbd.c, s_desc_device)
REQUEST = b"vocakey update\n"


def find(pid):
    ports = sorted(p.device for p in list_ports.comports() if p.vid == ESPRESSIF and p.pid == pid)
    return ports[0] if ports else None


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    # The device withdraws its question after 30 s (UPD_TIMEOUT_MS, main/ui/ui_update.h): a little longer than that
    ap.add_argument("--wait", type=float, default=40, help="seconds to wait for the tap on Restart")
    a = ap.parse_args()

    port = find(JTAG)
    if port:
        print(port)
        return 0
    keyboard = find(KEYBOARD)
    if not keyboard:
        sys.exit("no board found: neither its bootloader or bring-up console (303a:1001) nor the VocaKey keyboard "
                 "(303a:4004). Hold BOOT, tap PWR, release BOOT, and try again.")
    with Serial(keyboard, timeout=1) as s:
        s.write(REQUEST)
        s.flush()
    print(f"Asked the device to restart into update mode: tap Restart on its screen (waiting {a.wait:.0f} s; "
          "set to update without asking, it restarts by itself).", file=sys.stderr, flush=True)
    end = time.monotonic() + a.wait
    while time.monotonic() < end:
        time.sleep(0.5)
        port = find(JTAG)
        if port:
            time.sleep(0.5)  # let the port settle before esptool opens it
            print(port)
            return 0
    sys.exit("no answer from the device: Restart was not tapped (or Not now was). Nothing was changed. "
             "Or hold BOOT, tap PWR, release BOOT, and try again.")


if __name__ == "__main__":
    sys.exit(main())
