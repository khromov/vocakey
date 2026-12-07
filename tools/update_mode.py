#!/usr/bin/env python3
"""Find the board's port to flash it, asking a shipping build to restart into its ROM bootloader first.

  update_mode.py [--wait SECONDS]   prints the port, or exits 1 saying why not

tools/flash.sh runs this (with a Python that has pyserial: esptool's own, or python3). The board shows up as one of:
  - 303a:1001, USB-Serial-JTAG: its ROM bootloader, or a bring-up build. esptool resets either into the bootloader
    itself, so this is the port to flash.
  - 303a:4004 named "VocaKey Keyboard": a shipping build. Its console takes one request, "vocakey update"
    (components/core/include/core/updreq.h): the device then asks on its screen, and a tap on Restart brings up the
    bootloader, as 303a:1001 (main/ui/ui_update.h). The computer can only ask, unless the device is set to update
    without asking (Settings, Updates): it then restarts by itself.

Every Espressif board shows up as 303a:1001 in its bootloader, so with more than one candidate plugged in this does
not guess: it says which ports it sees, and flash.sh takes one as its argument.
"""
import argparse
import sys
import time

from serial import Serial, SerialException
from serial.tools import list_ports

ESPRESSIF = 0x303A
JTAG = 0x1001      # USB-Serial-JTAG: the ROM bootloader, or a bring-up build's console
KEYBOARD = 0x4004  # the shipping build's composite keyboard (main/hid_kbd.c, s_desc_device)
PRODUCT = "VocaKey Keyboard"  # its product string (s_str_desc): 303a:4004 alone is any TinyUSB composite device
# Led by a line ending: whatever the console got before (a half line, a modem manager's probe) is ended first, and the
# request is a line of its own
REQUEST = b"\nvocakey update\n"


def ports(pid, product=None):
    return sorted(p.device for p in list_ports.comports()
                  if p.vid == ESPRESSIF and p.pid == pid and (product is None or p.product == product))


def ambiguous(what):
    sys.exit(f"more than one board to flash ({', '.join(what)}): unplug the others, or name the port, as in "
             f"tools/flash.sh {what[0]}")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    # The device withdraws its question after 30 s (UPD_TIMEOUT_MS, main/ui/ui_update.h): a little longer than that
    ap.add_argument("--wait", type=float, default=40, help="seconds to wait for the tap on Restart")
    a = ap.parse_args()
    if a.wait <= 0:
        sys.exit("--wait must be more than 0 seconds")

    jtag, keyboards = ports(JTAG), ports(KEYBOARD, PRODUCT)
    if len(jtag) + len(keyboards) > 1:
        ambiguous(jtag + keyboards)
    if jtag:
        print(jtag[0])
        return 0
    if not keyboards:
        sys.exit("no board found: neither its bootloader or bring-up console (303a:1001) nor the VocaKey keyboard "
                 "(303a:4004). Switch it off (hold PWR until the screen goes dark), then hold BOOT, tap PWR, "
                 "release BOOT, and try again.")
    keyboard = keyboards[0]
    print(f"Asking the device to restart into update mode: tap Restart on its screen (waiting {a.wait:.0f} s; "
          "set to update without asking, it restarts by itself).", file=sys.stderr, flush=True)
    # Not flushed, and what is left unsent is thrown away: firmware from before the request never reads its console,
    # and once its receive buffer is full a flush, or the close, would wait for it forever
    try:
        with Serial(keyboard, timeout=1, write_timeout=2) as s:
            s.write(REQUEST)
            time.sleep(0.3)
            s.reset_output_buffer()
    except SerialException as e:
        sys.exit(f"could not ask the device on {keyboard}: {e}. Close any serial monitor on it and try again.")
    end = time.monotonic() + a.wait
    while time.monotonic() < end:
        time.sleep(0.5)
        new = ports(JTAG)
        if len(new) > 1:
            ambiguous(new)
        if new:
            time.sleep(0.5)  # let the port settle before esptool opens it
            print(new[0])
            return 0
    sys.exit("no answer from the device: Restart was not tapped (or Not now was). Nothing was changed. "
             "Or switch it off (hold PWR until the screen goes dark), then hold BOOT, tap PWR, release BOOT, and "
             "try again.")


if __name__ == "__main__":
    sys.exit(main())
