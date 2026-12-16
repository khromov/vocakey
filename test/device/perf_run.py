#!/usr/bin/env python3
"""The measurement harness's host side (test/device/README.md): one command that boots a bring-up board afresh and
collects what the performance work is judged by into a JSON file, a compare mode for several of those, and screen
snapshots with their own compare.

  PY=~/.local/share/uv/tools/esptool/bin/python          # has pyserial; nothing else is needed
  $PY test/device/perf_run.py run -o DIR/NAME.json [--label L] [--stt N] [--stt-secs 5,30] [--gap S] [--stt-db DB]
                                                          [--settle S] [--no-stt] [--no-frames] [--vocakey-server]
  $PY test/device/perf_run.py shots -o DIR [--label L]
  $PY test/device/perf_run.py compare A.json B.json ...           one column per file
  $PY test/device/perf_run.py compare base=DIR_A var=DIR_B ...    one column per group: medians over its runs
  $PY test/device/perf_run.py compare-shots DIR_A DIR_B           exit 0 if every snapshot is pixel-identical
  $PY test/device/perf_run.py listen -o DIR/NAME.log [--secs S]   record the console of any build; typing as it ends
  $PY test/device/perf_run.py typing LOG ...                      ms per typed character from stored logs
  ... [-p /dev/cu.usbmodemXXXX]                                   the port (default: the board's USB-Serial-JTAG)

`run`: resets the board (the USB-Serial-JTAG RTS line, as esptool does: nothing is erased or flashed) and reads the
boot log from its first line; waits for Ready and 30 s more; reads a `diag` line and `sys` twice, 10 s apart (memory,
stacks, CPU at idle); runs `stt bench` N times per clip length (uploads, never types) with the Transcribing screen up,
as in a dictation, and only if the CPU is then at 240 MHz; `sys` again (the lowest heap after the uploads); then in
demo mode the frame rate of four screens and Halo's `bench`. Writes NAME.json and NAME.log (the console, with the
network's name, addresses and the key's tail taken out).

`shots`: resets the board, waits for Ready, and in demo mode with the clock paused takes a `shot` of a fixed list of
screens into DIR (PNG, plus shots.json). A shot keeps 11.8 KB of internal RAM for the rest of that boot: never measure
heap in a boot that took one (`run` resets first, so the next `run` is clean).

`listen`: the console of whichever build runs (a shipping build's CDC port, 303a:4004, too), opened as `run` opens it
and never written to; stored redacted, and each typing, Undo and `kbd type` printed as it ends with its ms per
character (M4 in PERF_REPORT.md). `typing`: the same from stored logs, with medians.

Safety (tools/video/README.md, "Safety first"): only a bring-up build is ever reset (the port must be the
USB-Serial-JTAG one, 303a:1001, and the boot must say USB HID is disabled); synthetic touches go out only after the
board has confirmed demo=1; `pwr`, `power`, `boot`, `flip` and `kbd` are never sent (`pwr long`/`pwr edge` only in
demo mode: they show the countdown and nothing else); demo mode is switched off at the end, and confirmed off.

`stt bench` uploads to the endpoint of the profile in use. A board that was erased, or never given a service, is on
the VocaKey server (vocakey.dev, the firmware's default): the project's free server, which a `run` would send 105 s
of audio, and whose times do not compare with runs against another service. So `stt bench` is not sent while the
console's last `config:` line names that server's host, or while it has named no endpoint: `run` stops, right after
the boot. --vocakey-server sends it all the same; --no-stt measures the rest.
"""
import argparse
import glob
import json
import os
import re
import statistics
import struct
import sys
import time
import zlib
from urllib.parse import urlparse

import serial
from serial.tools import list_ports

W, H = 368, 448

# tools/video/scene.py's DEFAULT_WORLD: what the screens show in demo mode, made up, nothing from the board
DEMO_WORLD = [
    "ui off",
    "ui state ready", "ui setup 0", "ui pending 0", "ui wifi 1", "ui ble 2", "ui bonded 1", "ui host 2",
    "ui usb 1", "ui level off", "ui voice off", "ui clip auto", "ui error", "ui status", "ui batt 82",
    "ui ssid Home", "ui ip 192.168.1.42", "ui pin 482913",
    "ui set layout 0", "ui set sendkey 0", "ui set rotation 0", "ui set bright 6", "ui set alwayson 1",
    "ui set dim 30", "ui set volume 65", "ui set bluetooth 1", "ui set saver 0",
]


class Refused(Exception):
    pass


# -------------------------------------------------------------------------------------------- where a bench uploads

VOCAKEY_HOST = "vocakey.dev"  # VKSERVER_HOST in components/core/include/core/vkserver.h

# config_load()'s line (main/config_store.c), logged at every load of the settings: the profile in use and its
# endpoint, the default spelled out. The network's name comes first and may hold anything; the endpoint and the
# model hold no space
CONFIG = re.compile(r"\bconfig: ssid=.* profile=\d+ stt_url=(\S+)(?: \(any certificate\))? stt_model=\S+ language=")


def vocakey_host(url):
    """Whether an endpoint is at the VocaKey server's host, whatever its scheme, port and path and however the host
    is spelled: vkserver_host() in components/core/vkserver.c, which perf_run_test.py holds this to."""
    m = re.match(r"[A-Za-z0-9+.-]*://", url)
    authority = re.split(r"[/?#]", url[m.end():] if m else url, maxsplit=1)[0]
    host = authority.rsplit("@", 1)[-1].split(":", 1)[0]
    if host.endswith("."):
        host = host[:-1]
    return host.lower() == VOCAKEY_HOST


def bench_endpoint(lines):
    """Where `stt bench` would upload: the endpoint in the console's last `config:` line, or None if it has had
    none. lines: (host_s, text)."""
    for _, t in reversed(lines):
        m = CONFIG.search(t)
        if m:
            return m.group(1)
    return None


def bench_refusal(lines, vocakey_server):
    """Why `stt bench` is not to be sent now, or None. The VocaKey server is the project's free server, and the
    firmware's default: a board that was erased is on it. A run's 105 s of audio is not sent there unasked
    (vocakey_server: --vocakey-server), and its times would not compare with runs against another service."""
    url = bench_endpoint(lines)
    if url is None:
        return ("the console has not said where `stt bench` would upload (no `config:` line with the endpoint): "
                "not sent. --no-stt measures the rest")
    if vocakey_host(url) and not vocakey_server:
        return (f"the board's endpoint is the VocaKey server ({VOCAKEY_HOST}), the project's free server: `stt bench` "
                "is not sent there unasked, and its times would not compare with runs against another service. Put "
                "a profile of your own in use (the settings page: Use my server), or pass --no-stt to measure the "
                "rest, or --vocakey-server to upload to it all the same")
    return None


# ---------------------------------------------------------------------------------------------------------- the port

def find_port():
    """The board's USB-Serial-JTAG port (Espressif 303a:1001): only a bring-up build has it."""
    for p in list_ports.comports():
        if p.vid == 0x303A and p.pid == 0x1001:
            return p.device
    ports = sorted(glob.glob("/dev/cu.usbmodem*"))
    if ports:
        sys.exit(f"{ports[0]} is not the board's USB-Serial-JTAG port (303a:1001): a shipping build? Not touching it")
    sys.exit("no board found")


class Redactor:
    """Takes the network's name, every address and the key's tail out of the log before it is stored or printed."""

    def __init__(self):
        self.ssids = set()

    def __call__(self, s):
        for m in re.finditer(r'ssid=(\S+)|associating with "([^"]*)"|connected with ([^,]+),', s):
            v = m.group(1) or m.group(2) or m.group(3)
            if v and len(v) >= 3:
                self.ssids.add(v)
        s = re.sub(r"ssid=\S+", "ssid=<ssid>", s)
        s = re.sub(r"(pass|api_key|pin)=\S+", r"\1=<redacted>", s, flags=re.I)
        s = re.sub(r'associating with "[^"]*"', 'associating with "<ssid>"', s)
        s = re.sub(r"connected with [^,]+,", "connected with <ssid>,", s)
        s = re.sub(r"\b\d{1,3}(\.\d{1,3}){3}\b", "<ip>", s)
        s = re.sub(r"\b([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}\b", "<mac>", s)
        s = re.sub(r"\bsk-[A-Za-z0-9_.-]+", "<key>", s)
        for v in self.ssids:
            s = s.replace(v, "<ssid>")
        return s


class Dev:
    """The console: lines with the host time they arrived, commands that pass the safety rules."""

    def __init__(self, port, log_path=None):
        self.ser = serial.Serial()
        self.ser.port = port
        self.ser.baudrate = 115200
        self.ser.timeout = 0.05
        # RTS high with DTR low resets the chip; the OS raises both on open, so they come down RTS first (as
        # tools/halo.py does). Opened like this the board keeps running
        self.ser.dtr = True
        self.ser.rts = False
        self.ser.open()
        self.ser.dtr = False
        self.raw = b""
        self.lines = []  # (host monotonic s, text)
        self.demo = False
        self._leaving = False  # demo_off() is sending `ui demo 0`
        self.vocakey_server = False  # --vocakey-server: `stt bench` may upload to the VocaKey server
        self.redact = Redactor()
        self.log = open(log_path, "w") if log_path else None

    def close(self):
        self.ser.close()
        if self.log:
            self.log.close()

    def note(self, s):
        if self.log:
            self.log.write(f"#### {s}\n")
            self.log.flush()

    def _read(self):
        data = self.ser.read(65536)
        if not data:
            return
        now = time.monotonic()
        self.raw += data
        while b"\n" in self.raw:
            line, self.raw = self.raw.split(b"\n", 1)
            text = line.decode("utf-8", "replace").rstrip("\r")
            text = re.sub(r"\x1b\[[0-9;]*m", "", text)
            self.lines.append((now, text))
            if self.log:
                self.log.write(self.redact(text) + "\n")
        if self.log:
            self.log.flush()

    def pump(self, seconds):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            self._read()

    def wait(self, regex, timeout, start=None):
        """The first line from `start` (an index into self.lines) on that matches: (index, match), or (None, None)."""
        rx = re.compile(regex)
        i = len(self.lines) if start is None else start
        end = time.monotonic() + timeout
        while True:
            while i < len(self.lines):
                m = rx.search(self.lines[i][1])
                if m:
                    return i, m
                i += 1
            if time.monotonic() > end:
                return None, None
            self._read()

    def send(self, line):
        w = line.split()
        if not w:
            return
        if w[0] in ("power", "boot", "flip", "kbd"):
            raise Refused(f"never sent: {line}")
        if w[0] == "pwr" and not (self.demo and w[1:] in (["long"], ["edge"])):
            raise Refused(f"never sent: {line}")
        if w[0] in ("tap", "press", "drag", "fling", "swipe") and not self.demo:
            raise Refused(f"a touch outside demo mode: {line}")
        if w[:2] == ["ui", "demo"] and w[2:] != ["1"] and not self._leaving:
            raise Refused(f"demo mode goes off only through demo_off(): {line}")
        if w[:2] == ["stt", "bench"]:
            why = bench_refusal(self.lines, self.vocakey_server)
            if why:
                raise Refused(why)
        self.note(f"> {line}")
        self.ser.write((line + "\n").encode())
        self.ser.flush()
        time.sleep(0.03)  # a 64-byte line buffer on the board: one command at a time

    def reset(self):
        """A chip reset through the USB-Serial-JTAG RTS line: the app boots again, nothing is erased."""
        self.note("reset (RTS)")
        self.ser.rts = True
        time.sleep(0.2)
        self.ser.rts = False
        self.demo = False

    # ---- demo mode
    def ui_info(self):
        """The `ui` command's status line: demo, want, grab, home, frames, clock_us."""
        i = len(self.lines)
        self.send("ui")
        _, m = self.wait(r"^ui: (demo=.*)$", 3, i)
        return {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", m.group(1))} if m else {}

    def ui_status(self):
        return self.ui_info().get("demo")

    def step(self, n):
        """`step n` with the clock paused, returning once the board has computed the n frames (`ui` frames=): they
        follow at the panel's pace, and whatever comes next must land after them, or it lands on another frame
        each time."""
        f0 = self.ui_info().get("frames", 0)
        self.send(f"step {n}")
        deadline = time.monotonic() + 5 + n / 30
        while self.ui_info().get("frames", 0) < f0 + n:
            if time.monotonic() > deadline:
                raise RuntimeError(f"step {n}: the board did not compute its frames")
            self.pump(0.05)

    def go_home(self):
        """Back to the main screen, one screen at a time."""
        for _ in range(8):
            if self.ui_info().get("home") == 1:
                return
            self.send("back")
            self.pump(0.6)
        raise RuntimeError("could not get back to the main screen")

    def demo_on(self):
        self.send("ui demo 1")
        self.send("resume")  # taken at the start of a frame: the clock must run
        self.pump(0.4)
        if self.ui_status() != 1:
            raise Refused("demo mode did not come on: no touches will be sent")
        self.demo = True

    def demo_off(self):
        self.demo = False
        self._leaving = True
        try:
            for c in ("ui off", "ui demo 0", "resume"):
                self.send(c)
        finally:
            self._leaving = False
        self.pump(0.4)
        st = self.ui_status()
        if st != 0:
            print(f"WARNING: demo mode still reads {st}: run `tools/halo.py demo off`", file=sys.stderr)
        return st == 0

    # ---- a whole command's reply
    def sys(self):
        i = len(self.lines)
        self.send("sys")
        j, _ = self.wait(r"^temp ", 5, i)
        if j is None:
            return None
        k, _ = self.wait(r"^sys: up", 0, i)
        return parse_sys([t for _, t in self.lines[k:j + 1]])

    def shot(self):
        """Halo's `shot`: 368x448 RGB565 (low byte first) behind `SHOT 368 448`, then `SHOT END <sum>`."""
        self._read()
        self.raw = b""
        self.ser.reset_input_buffer()
        self.note("> shot")
        self.ser.write(b"shot\n")
        self.ser.flush()
        buf, need, head = b"", None, b"SHOT %d %d\n" % (W, H)
        end = time.monotonic() + 20
        while time.monotonic() < end:
            buf += self.ser.read(65536)
            if need is None:
                i = buf.find(head)
                if i < 0:
                    continue
                buf, need = buf[i + len(head):], W * H * 2
            if len(buf) >= need:
                break
        if need is None or len(buf) < need:
            raise RuntimeError("no screenshot")
        px, tail = buf[:need], buf[need:]
        while tail.count(b"\n") < 2 and time.monotonic() < end:
            tail += self.ser.read(256)
        words = tail.split()
        want = int(words[2]) if len(words) >= 3 and words[:2] == [b"SHOT", b"END"] and words[2].isdigit() else None
        have = sum(struct.unpack("<%dH" % (W * H), px)) & 0xFFFFFFFF
        if want != have:
            raise RuntimeError("the screenshot arrived damaged")
        rest = tail.split(b"\n", 2)
        self.raw = rest[2] if len(rest) > 2 else b""
        return px


# ------------------------------------------------------------------------------------------------------ the parsers

LOGLINE = re.compile(r"^([IWED]) \((\d+)\) ([^:]+): ?(.*)$")
FPS = re.compile(r"^vocakey: (\d+) fps drawn of (\d+) \((\d+)% behind the scan\), frame ([\d.]+) ms \(max ([\d.]+)\), "
                 r"([\d.]+) bands (\d+)% of screen, update ([\d.]+) ms \(max ([\d.]+)\), missed (\d+), late (\d+)")
FPS_IDLE = re.compile(r"^vocakey: idle \((\d+) ticks/s\), update ([\d.]+) ms")
DIAG = re.compile(r"diag: (\S+) \| ui (\d+)/5s audio (\d+)/5s sm (\d+) \| heap (\d+)K \(blk (\d+)K\) dma (\d+)K "
                  r"\(blk (\d+)K\) psram (\d+)K \| host (\S+), ble (\S+)")
TIMING = re.compile(r"timing: connect (\d+) ms, waited for levelling (\d+) ms, body (\d+) ms \((\d+) KB/s\), "
                    r"answer (\d+) ms, total (\d+) ms(?:, FLAC (\d+) of (\d+) bytes \(\d+ %\), encoded in (\d+) ms)?")
LEVEL = re.compile(r"levelled in (\d+) ms: speech (-?[\d.]+) dBFS, floor (-?[\d.]+) dBFS, ([+-]?[\d.]+) dB(.*?); "
                   r"limiter on (\d+) samples, at most ([\d.]+) dB")
BENCH = re.compile(r"bench: stt (\d+)/(\d+) (\d+) s: (OK|EMPTY|FAIL|NO ANSWER)(?: to start)?(?: in (\d+) ms)?:? ?(.*)$")


def parse_sys(lines):
    out = {"tasks": {}}
    for t in lines:
        m = re.match(r"^sys: up ([\d.]+) s, cpu (\d+) MHz, reset: (.*)$", t)
        if m:
            out.update(up_s=float(m.group(1)), cpu_mhz=int(m.group(2)), reset=m.group(3))
        m = re.match(r"^memory: internal free (\d+) KB \(largest (\d+) KB, lowest ever (\d+) KB\), dma (\d+) KB, "
                     r"psram free (\d+) KB of (\d+)", t)
        if m:
            out.update(internal_free_kb=int(m.group(1)), internal_largest_kb=int(m.group(2)),
                       internal_lowest_kb=int(m.group(3)), dma_kb=int(m.group(4)), psram_free_kb=int(m.group(5)))
        m = re.match(r"^  (.+?)\s+(0|1|any)\s+(\d+)\s+(\d+)\s+([\d.]+)\s*$", t)
        if m:
            name = m.group(1).strip()
            k, n = name, 2
            while k in out["tasks"]:  # two tasks of one name (they do happen): name#2
                k, n = f"{name}#{n}", n + 1
            out["tasks"][k] = {"core": m.group(2), "prio": int(m.group(3)), "stack_free": int(m.group(4)),
                               "cpu": float(m.group(5))}
        m = re.match(r"^load: core0 (\d+)%, core1 (\d+)%", t)
        if m:
            out.update(load_core0=int(m.group(1)), load_core1=int(m.group(2)))
    return out


def parse_diag(m):
    return {"state": m.group(1), "ui": int(m.group(2)), "audio": int(m.group(3)), "sm": int(m.group(4)),
            "heap_kb": int(m.group(5)), "heap_blk_kb": int(m.group(6)), "dma_kb": int(m.group(7)),
            "dma_blk_kb": int(m.group(8)), "psram_kb": int(m.group(9)), "host": m.group(10), "ble": m.group(11)}


def parse_fps(t):
    m = FPS.search(t)
    if m:
        g = m.groups()
        return {"fps": int(g[0]), "ticks": int(g[1]), "behind_pct": int(g[2]), "frame_ms": float(g[3]),
                "frame_max_ms": float(g[4]), "bands": float(g[5]), "screen_pct": int(g[6]),
                "update_ms": float(g[7]), "update_max_ms": float(g[8]), "missed": int(g[9]), "late": int(g[10])}
    m = FPS_IDLE.search(t)
    if m:
        return {"fps": 0, "ticks": int(m.group(1)), "update_ms": float(m.group(2)), "idle": True}
    return None


# The boot's milestones: (key, regex). Lines Halo prints itself have no timestamp: their time is estimated from
# when they arrived, against the timestamped lines around them (USB adds well under a millisecond)
MILESTONES = [
    ("bootloader", r"boot: ESP-IDF"),
    ("psram_found", r"esp_psram: Found"),
    ("psram_memtest_start", r"esp_psram: Speed:"),
    ("psram_memtest_ok", r"SPI SRAM memory test OK"),
    ("app_main", r"main_task: Calling app_main"),
    ("vocakey_start", r"^vocakey start"),
    ("display_ok", r"^display: .* ok"),
    ("touch_ok", r"^touch: "),
    ("halo_started", r"^halo: started"),
    ("after_display", r"main: internal heap after display"),
    ("pmic", r"pmic: AXP2101 found"),
    ("wifi_init", r"wifi:wifi driver task"),
    ("speaker_up", r"beep: speaker up"),
    ("bluetooth", r"main: Bluetooth took"),
    ("boot_complete", r"main: boot complete"),
    ("ble_host_connected", r"ble: host connected"),
    ("wifi_connected", r"wifi:connected with"),
    ("got_ip", r"net: got ip"),
    ("ready", r"sm: .*--> IDLE_READY"),
]


def parse_boot(lines):
    """lines: (host_s, text) from the reset on. Device milliseconds per milestone, and the boot's own figures."""
    start = next((i for i, (_, t) in enumerate(lines) if "ESP-ROM" in t or t.startswith("rst:")), 0)
    lines = lines[start:]
    # Through Ready and the end of app_main, whichever is later: with a quick DHCP, Ready comes before the boot is done
    ready = next((i + 1 for i, (_, t) in enumerate(lines) if re.search(r"sm: .*--> IDLE_READY", t)), len(lines))
    done = next((i + 1 for i, (_, t) in enumerate(lines) if "main: boot complete" in t), 0)
    lines = lines[:max(ready, done)]
    # Device time per line: its own timestamp, or for a line without one, the last timestamp plus the host time
    # since that line arrived, but never past the next timestamp (USB delivers lines in bursts)
    dev = [None] * len(lines)
    last = None
    for i, (host, t) in enumerate(lines):
        m = LOGLINE.match(t)
        if m:
            dev[i] = int(m.group(2))
            last = (host, dev[i])
        elif last is not None:
            dev[i] = last[1] + max(0, round((host - last[0]) * 1000))
    nxt = None
    for i in range(len(lines) - 1, -1, -1):
        if LOGLINE.match(lines[i][1]):
            nxt = dev[i]
        elif dev[i] is not None and nxt is not None:
            dev[i] = min(dev[i], nxt)
    out, est = {}, []
    for i, (_, t) in enumerate(lines):
        for key, rx in MILESTONES:
            if key not in out and dev[i] is not None and re.search(rx, t):
                out[key] = dev[i]
                if not LOGLINE.match(t):
                    est.append(key)
    fig = {"wifi_retries": 0}
    for _, t in lines:
        m = re.search(r"main: internal heap after display: (\d+) KB", t)
        if m:
            fig["after_display_kb"] = int(m.group(1))
        m = re.search(r"^halo: started, free internal (\d+) KB", t)
        if m:
            fig["halo_started_free_kb"] = int(m.group(1))
        m = re.search(r"main: Bluetooth took (\d+) KB internal; (\d+) KB left \(largest block (\d+) KB\)", t)
        if m:
            fig.update(bt_took_kb=int(m.group(1)), bt_left_kb=int(m.group(2)), bt_left_blk_kb=int(m.group(3)))
        m = re.search(r"main: boot complete, free heap (\d+) KB", t)
        if m:
            fig["boot_free_kb"] = int(m.group(1))
        m = re.search(r"main: VocaKey (\S+) \(idf (\S+)\)", t)
        if m:
            fig.update(version=m.group(1), idf=m.group(2))
        if "USB HID disabled (CONFIG_VOCAKEY_ENABLE_HID=n)" in t:
            fig["bringup"] = True
        if re.search(r"net: disconnected, reason", t):
            fig["wifi_retries"] += 1
    if "psram_memtest_start" in out and "psram_memtest_ok" in out:
        fig["psram_memtest_ms"] = out["psram_memtest_ok"] - out["psram_memtest_start"]
    if "wifi_connected" in out and "got_ip" in out:
        fig["dhcp_ms"] = out["got_ip"] - out["wifi_connected"]
    return {"ms": out, "estimated": sorted(est), **fig}


def parse_stt(lines):
    """The `stt bench` runs in these lines: what the level stage, the request and the bench said about each."""
    runs, cur = [], {}
    for _, t in lines:
        m = LEVEL.search(t)
        if m:
            cur.update(level_ms=int(m.group(1)), speech_dbfs=float(m.group(2)), floor_dbfs=float(m.group(3)),
                       gain_db=float(m.group(4)), limited=int(m.group(6)), max_reduction_db=float(m.group(7)))
        m = re.search(r"stt: POST (\d+) bytes of audio to (\S+) using (\S+) \((?:(\d+) total|as (FLAC), chunked)\)", t)
        if m:
            cur.update(wav_bytes=int(m.group(1)), host=urlparse(m.group(2)).hostname, model=m.group(3),
                       format="flac" if m.group(5) else "wav")
            if m.group(4):
                cur["body_bytes"] = int(m.group(4))
        m = re.search(r"bench: stt \d+/\d+: levelled clip crc32 ([0-9a-f]{8})", t)
        if m:
            cur["clip_crc"] = m.group(1)
        m = TIMING.search(t)
        if m:
            cur.update(connect_ms=int(m.group(1)), waited_ms=int(m.group(2)), body_ms=int(m.group(3)),
                       kbps=int(m.group(4)), answer_ms=int(m.group(5)), total_ms=int(m.group(6)))
            if m.group(7):
                cur.update(flac_bytes=int(m.group(7)), encode_ms=int(m.group(9)))
        if re.search(r"bench: stt \d+/\d+: .*not a measurement", t):
            cur["void"] = True  # a press came while the run levelled: its recording went over the upload
        m = BENCH.search(t)
        if m:
            cur.update(run=int(m.group(1)), runs=int(m.group(2)), secs=int(m.group(3)), result=m.group(4))
            if m.group(5):
                cur["end_to_end_ms"] = int(m.group(5))
            rest = m.group(6) or ""
            if cur["result"] == "OK":
                cur["transcript"] = rest.strip().strip('"')
            elif rest:
                cur["error"] = rest.strip()
            runs.append(cur)
            cur = {}
    return runs


# ----------------------------------------------------------------------------------------------------------- run

def wait_ready(dev, start):
    i, _ = dev.wait(r"sm: .*--> IDLE_READY", 120, start)
    return i


def boot(dev):
    """Reset, read the boot through Ready and `boot complete`. The boot's lines start at the returned index."""
    dev.pump(0.3)
    start = len(dev.lines)
    dev.reset()
    if wait_ready(dev, start) is None:
        raise RuntimeError("no Ready within 120 s of the reset (Wi-Fi? see the log)")
    # With a quick DHCP, Ready comes before app_main has finished, and with it the line that says what build this is
    if dev.wait(r"main: boot complete", 30, start)[0] is None:
        raise RuntimeError("no `boot complete` within 30 s of Ready (see the log)")
    b = parse_boot(dev.lines[start:])
    if not b.get("bringup"):
        raise Refused("the boot does not say it is a bring-up build: stopping")
    return start, b


def frames(dev, settle):
    """Frame statistics per screen in demo mode: Halo's 5 s fps lines (the first one after a change is a mixed
    window and is skipped) and its `bench` (the whole frame drawn on one core, no output)."""
    out = {}
    dev.demo_on()
    try:
        for c in DEMO_WORLD:
            dev.send(c)
        dev.go_home()
        dev.pump(2)

        def window(name, n=2, action=None, before_bench=None):
            i = len(dev.lines)
            samples = []
            j = i
            while len(samples) < n + 1:
                if action:
                    action()
                k, m = dev.wait(r"^vocakey: ", 1.6 if action else 7, j)
                if k is None:
                    if action:
                        continue
                    break
                samples.append(parse_fps(dev.lines[k][1]))
                j = k + 1
            if before_bench:
                before_bench()
            i2 = len(dev.lines)
            dev.send("bench")
            _, m = dev.wait(r"bench: full frame on one core ([\d.]+) ms", 5, i2)
            out[name] = {"samples": samples[1:], "bench_ms": float(m.group(1)) if m else None}

        dev.send("ui state ready")
        dev.pump(settle)
        window("ready")
        dev.send("ui state listening")
        dev.send("ui voice 1")
        window("listening")
        dev.send("ui voice off")
        dev.send("ui state transcribing")
        window("transcribing")
        dev.send("ui state ready")
        dev.pump(2)
        phase = {"open": False, "at": 0.0}

        def settings_toggle():  # the gear, then back, every 1.5 s
            if time.monotonic() - phase["at"] < 1.5:
                return
            dev.send("back" if phase["open"] else "tap 104 362")
            phase["open"], phase["at"] = not phase["open"], time.monotonic()

        def settings_settled():  # `bench` draws what is up: the list, at rest
            if not phase["open"]:
                dev.send("tap 104 362")
                phase["open"], phase["at"] = True, time.monotonic()
            dev.pump(max(0.0, 1.5 - (time.monotonic() - phase["at"])))

        window("settings", action=settings_toggle, before_bench=settings_settled)
        dev.send("back")
    finally:
        dev.pump(1)
        dev.demo_off()
    return out


def cmd_run(a):
    port = a.port or find_port()
    log_path = os.path.splitext(a.out)[0] + ".log"
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    dev = Dev(port, log_path)
    dev.vocakey_server = a.vocakey_server
    res = {"kind": "run", "label": a.label, "date": time.strftime("%Y-%m-%d %H:%M:%S"),
           "stt_runs": a.stt, "stt_secs": a.stt_secs, "gap_s": a.gap, "stt_db": a.stt_db}
    try:
        print("resetting the board, reading the boot ...")
        start, b = boot(dev)
        res["boot"] = b
        print(f"  {b.get('version')}: Ready at {b['ms'].get('ready')} ms")
        # Where the benches would upload, said by the boot: a run that may not bench stops here, not three minutes
        # in (Dev.send() holds every `stt bench` to the same rule, at the moment it is sent)
        why = None if a.no_stt else bench_refusal(dev.lines[start:], a.vocakey_server)
        if why:
            raise Refused(why)
        ready_host = dev.lines[wait_ready(dev, start)][0]
        wait = a.settle - (time.monotonic() - ready_host)
        print(f"waiting {max(0, wait):.0f} s at Ready ...")
        dev.pump(max(0, wait))
        k, m = dev.wait(DIAG.pattern, 7)
        res["idle_diag"] = parse_diag(DIAG.search(dev.lines[k][1])) if k is not None else None
        res["idle_sys_first"] = dev.sys()  # its CPU column covers the whole boot; the next one only 10 s
        dev.pump(10)
        res["idle_sys"] = dev.sys()
        if not a.no_stt:
            res["stt"] = []
            # As in a dictation: the Transcribing screen up, its animation on core 1 beside the level stage, and so
            # the screen lit and the CPU at 240 MHz. Dimmed by now (Ready + 40 s), the CPU would run at 80, which no
            # dictation does: then no numbers
            dev.send("ui state transcribing")
            dev.pump(0.5)
            s = dev.sys()
            res["stt_cpu_mhz"] = s.get("cpu_mhz") if s else None
            secs_list = [int(s) for s in a.stt_secs.split(",") if s]
            if res["stt_cpu_mhz"] != 240:
                print(f"stt bench: NOT RUN: the CPU is at {res['stt_cpu_mhz']} MHz with the Transcribing screen up, "
                      "not 240", file=sys.stderr)
                secs_list = []
            for secs in secs_list:
                print(f"stt bench: {a.stt} x {secs} s ...")
                i = len(dev.lines)
                dev.send(f"stt bench {a.stt} {secs} {a.gap}" + (f" {a.stt_db}" if a.stt_db else ""))
                j, m = dev.wait(r"bench: stt: done, (\d+) of (\d+) ok", a.stt * (secs + 90 + a.gap) + 30, i)
                if j is None:
                    print("  no end of the bench seen", file=sys.stderr)
                    j = len(dev.lines) - 1
                runs = parse_stt(dev.lines[i:j + 1])
                res["stt"] += runs
                for r in runs:
                    print(f"  {r.get('secs')} s: {r.get('result')} connect {r.get('connect_ms')} body {r.get('body_ms')}"
                          f" ({r.get('kbps')} KB/s) answer {r.get('answer_ms')} end-to-end {r.get('end_to_end_ms')} ms")
                refused = [t for _, t in dev.lines[i:j + 1] if "refused" in t or "not a measurement" in t]
                if refused:
                    print("  " + refused[0], file=sys.stderr)
            hosts = {r.get("host") for r in res["stt"] if r.get("host")}
            res["endpoint_host"] = ",".join(sorted(hosts))
            dev.pump(6)
            res["sys_after_stt"] = dev.sys()  # still 240 MHz (cpu_mhz) if the screen stayed up all along
            dev.send("ui state real")
        if not a.no_frames:
            print("frames, in demo mode ...")
            res["frames"] = frames(dev, 3)
        res["sys_end"] = dev.sys()
    finally:
        dev.close()
        with open(a.out, "w") as f:
            json.dump(res, f, indent=1)
        print(f"wrote {a.out} and {log_path}")


# --------------------------------------------------------------------------------------------------------- shots

def png_write(path, rgb565):
    rows = []
    for y in range(H):
        row = bytearray(1 + 3 * W)  # filter byte 0, then RGB
        o = y * W * 2
        for x in range(W):
            v = rgb565[o + 2 * x] | rgb565[o + 2 * x + 1] << 8
            row[1 + 3 * x] = (v >> 11) * 255 // 31
            row[2 + 3 * x] = ((v >> 5) & 63) * 255 // 63
            row[3 + 3 * x] = (v & 31) * 255 // 31
        rows.append(bytes(row))

    def chunk(t, d):
        return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)) +
                chunk(b"IDAT", zlib.compress(b"".join(rows), 6)) + chunk(b"IEND", b""))


def png_read(path):
    """RGB rows of a PNG this tool wrote (8-bit RGB, filter 0 on every row)."""
    data = open(path, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", path
    i, idat, w = 8, b"", 0
    while i < len(data):
        n = struct.unpack(">I", data[i:i + 4])[0]
        t, d = data[i + 4:i + 8], data[i + 8:i + 8 + n]
        if t == b"IHDR":
            w, h = struct.unpack(">II", d[:8])
            if d[8:10] != b"\x08\x02":
                raise ValueError(f"{path}: not 8-bit RGB")
        elif t == b"IDAT":
            idat += d
        i += 12 + n
    raw = zlib.decompress(idat)
    stride = 1 + 3 * w
    rows = [raw[y * stride:(y + 1) * stride] for y in range(len(raw) // stride)]
    if any(r[0] != 0 for r in rows):
        raise ValueError(f"{path}: not written by this tool (filtered rows)")
    return w, [r[1:] for r in rows]


# The screens, each from the one before, with the clock paused: the same frames every boot. (name, commands)
# One exception: the PWR countdown's ring starts from halo_ms() | 1 at the moment the button task hears the press,
# and the clock paused at a different millisecond each boot, so its end can move by a fraction of a pixel: up to
# JITTER pixels of its anti-aliasing may differ between two boots of the same firmware.
SHOTS = [
    ("ready", []),
    ("listening", ["ui state listening", "ui level 60", "ui clip 4200"]),
    ("transcribing", ["ui level off", "ui clip auto", "ui state transcribing"]),
    ("settings", ["ui state ready", "step 60", "tap 104 362"]),
    ("settings-wifi", ["tap 184 188"]),
    ("layout-picker", ["back", "step 60", "drag 184 330 184 200 350", "step 60", "tap 184 282"]),
    ("pwr-countdown", ["back", "step 60", "back", "step 60", "pwr long"]),
    ("setup", ["pwr edge", "step 90", "ui hotspot VocaKey-5E1A 27183645", "ui setup 3"]),
]


JITTER = {"pwr-countdown": 200}


def cmd_shots(a):
    port = a.port or find_port()
    os.makedirs(a.out, exist_ok=True)
    for old in glob.glob(os.path.join(a.out, "*.png")):
        os.remove(old)
    dev = Dev(port, os.path.join(a.out, "device.log"))
    man = {"kind": "shots", "label": a.label, "date": time.strftime("%Y-%m-%d %H:%M:%S"), "shots": []}
    try:
        if not a.no_reset:
            print("resetting the board, waiting for Ready ...")
            _, b = boot(dev)
            man["version"] = b.get("version")
            dev.pump(3)
        dev.demo_on()
        for c in DEMO_WORLD:
            dev.send(c)
        dev.go_home()
        dev.send("pause")
        dev.step(120)
        for n, (name, cmds) in enumerate(SHOTS):
            for c in cmds:
                if c.startswith("step "):
                    dev.step(int(c.split()[1]))
                else:
                    dev.send(c)
                    if c.startswith("pwr"):
                        dev.pump(0.3)  # the button task hears of it in real time: before the next frame, always
            dev.step(90)
            px = dev.shot()
            path = os.path.join(a.out, f"{n:02d}-{name}.png")
            png_write(path, px)
            man["shots"].append({"name": name, "file": os.path.basename(path),
                                 "adler32": zlib.adler32(px) & 0xFFFFFFFF})
            print(f"  {path}")
        dev.send("ui setup 0")
        dev.step(30)
    finally:
        try:
            dev.send("resume")
            dev.pump(0.5)
            dev.demo_off()
        finally:
            dev.close()
            with open(os.path.join(a.out, "shots.json"), "w") as f:
                json.dump(man, f, indent=1)


def cmd_compare_shots(a):
    names = lambda d: {os.path.basename(p) for p in glob.glob(os.path.join(d, "*.png"))}
    na, nb = names(a.a), names(a.b)
    same = True
    for n in sorted(na | nb):
        if n not in na or n not in nb:
            print(f"  {n}: only in {'A' if n in na else 'B'}")
            same = False
            continue
        _, ra = png_read(os.path.join(a.a, n))
        _, rb = png_read(os.path.join(a.b, n))
        diff, box = 0, [W, H, -1, -1]
        for y, (x1, x2) in enumerate(zip(ra, rb)):
            if x1 == x2:
                continue
            for x in range(W):
                if x1[3 * x:3 * x + 3] != x2[3 * x:3 * x + 3]:
                    diff += 1
                    box = [min(box[0], x), min(box[1], y), max(box[2], x), max(box[3], y)]
        jitter = JITTER.get(re.sub(r"^\d+-|\.png$", "", n), 0)
        if diff and diff <= jitter:
            print(f"  {n}: {diff} pixels differ, within x {box[0]}..{box[2]}, y {box[1]}..{box[3]}: within this "
                  f"screen's boot-to-boot jitter (<= {jitter})")
        elif diff:
            same = False
            print(f"  {n}: {diff} pixels differ, within x {box[0]}..{box[2]}, y {box[1]}..{box[3]}")
        else:
            print(f"  {n}: identical")
    sys.exit(0 if same else 1)


# ------------------------------------------------------------------------------------------------------- compare

def load_groups(specs):
    groups = []
    for spec in specs:
        name, _, paths = spec.rpartition("=")
        files = []
        for p in paths.split(","):
            if os.path.isdir(p):
                files += sorted(glob.glob(os.path.join(p, "*.json")))
            else:
                files += sorted(glob.glob(p)) or [p]
        runs = []
        for f in files:
            with open(f) as fh:
                d = json.load(fh)
            if d.get("kind") == "run":
                runs.append(d)
        if not runs:
            sys.exit(f"no runs in {spec}")
        groups.append((name or os.path.splitext(os.path.basename(paths.rstrip('/')))[0], runs))
    return groups


def med(vals):
    vals = [v for v in vals if isinstance(v, (int, float))]
    return statistics.median(vals) if vals else None


def metrics(run):
    """One run, flattened: metric name -> number (per-run medians over its uploads and fps windows)."""
    m = {}
    b = run.get("boot") or {}
    for k, v in (b.get("ms") or {}).items():
        m[f"boot ms: {k}{' (est)' if k in b.get('estimated', []) else ''}"] = v
    for k in ("psram_memtest_ms", "dhcp_ms", "wifi_retries", "after_display_kb", "halo_started_free_kb", "bt_took_kb",
              "bt_left_kb", "bt_left_blk_kb", "boot_free_kb"):
        if k in b:
            m[f"boot: {k}"] = b[k]
    d = run.get("idle_diag") or {}
    for k in ("heap_kb", "heap_blk_kb", "dma_kb", "dma_blk_kb", "psram_kb", "ui", "audio"):
        if k in d:
            m[f"idle diag: {k}"] = d[k]
    for tag, key in (("idle sys", "idle_sys"), ("after stt sys", "sys_after_stt"), ("end sys", "sys_end")):
        s = run.get(key) or {}
        for k in ("internal_free_kb", "internal_largest_kb", "internal_lowest_kb", "dma_kb", "psram_free_kb"):
            if k in s:
                m[f"{tag}: {k}"] = s[k]
        if key == "idle_sys":
            for k in ("load_core0", "load_core1"):
                if k in s:
                    m[f"{tag}: {k} %"] = s[k]
            for name, t in sorted((s.get("tasks") or {}).items()):
                m[f"stack free: {name}"] = t["stack_free"]
                m[f"idle cpu %: {name}"] = t["cpu"]
        if key == "sys_end":
            for name, t in sorted((s.get("tasks") or {}).items()):
                m[f"stack free at end: {name}"] = t["stack_free"]
    stt = run.get("stt") or []
    if run.get("stt_cpu_mhz") is not None:
        m["stt: cpu MHz, Transcribing up"] = run["stt_cpu_mhz"]
    for secs in sorted({r.get("secs") for r in stt if r.get("secs")}):
        rs = [r for r in stt if r.get("secs") == secs]
        ok = [r for r in rs if r.get("result") == "OK" and not r.get("void")]
        m[f"stt {secs:>2} s: ok of runs"] = f"{len(ok)}/{len(rs)}"
        for k in ("level_ms", "connect_ms", "waited_ms", "body_ms", "kbps", "answer_ms", "total_ms",
                  "end_to_end_ms", "limited"):
            v = med([r.get(k) for r in ok])
            if v is not None:
                m[f"stt {secs:>2} s: {k}"] = v
    for state, f in (run.get("frames") or {}).items():
        smp = [s for s in f.get("samples") or [] if s]
        for k in ("frame_ms", "frame_max_ms", "fps", "update_ms", "behind_pct", "missed", "late"):
            v = med([s.get(k) for s in smp])
            if v is not None:
                m[f"frames {state}: {k}"] = v
        if f.get("bench_ms") is not None:
            m[f"frames {state}: bench_ms"] = f["bench_ms"]
    return m


def cmd_compare(a):
    groups = load_groups(a.specs)
    cols = []
    for name, runs in groups:
        ms = [metrics(r) for r in runs]
        keys = {k for x in ms for k in x}
        col = {}
        for k in keys:
            vals = [x.get(k) for x in ms]
            if any(isinstance(v, str) for v in vals):
                col[k] = " ".join(str(v) for v in vals if v is not None)
            else:
                col[k] = med(vals)
        cols.append((f"{name} (n={len(runs)})", col))
    keys = sorted({k for _, c in cols for k in c}, key=sort_key)
    w0 = max(len(k) for k in keys)
    ws = [max(12, len(n)) for n, _ in cols]
    print(" " * w0 + "  " + "  ".join(n.rjust(w) for (n, _), w in zip(cols, ws)) + ("   last-first" if len(cols) > 1 else ""))
    section = None
    for k in keys:
        sec = k.split(":")[0]
        if sec != section and section is not None and sec.split()[0] != section.split()[0]:
            print()
        section = sec
        vals = [c.get(k) for _, c in cols]
        cells = [fmt(v).rjust(w) for v, w in zip(vals, ws)]
        delta = ""
        if len(vals) > 1 and all(isinstance(v, (int, float)) for v in (vals[0], vals[-1])):
            delta = f"   {vals[-1] - vals[0]:+.1f}"
        print(k.ljust(w0) + "  " + "  ".join(cells) + delta)
    # What each build uploaded and transcribed: a change in what the server hears shows here
    for name, runs in groups:
        seen, crcs = {}, {}
        for r in runs:
            for s in r.get("stt") or []:
                if s.get("transcript"):
                    seen.setdefault((s.get("secs"), s["transcript"]), 0)
                    seen[(s.get("secs"), s["transcript"])] += 1
                if s.get("clip_crc"):
                    key = (s.get("secs"), r.get("stt_db") or 0, s["clip_crc"])
                    crcs[key] = crcs.get(key, 0) + 1
        if crcs:
            print(f"\n{name}: levelled clips (crc32)")
            for (secs, db, c), n in sorted(crcs.items(), key=lambda x: (x[0][0] or 0, x[0][1], -x[1])):
                print(f"  {secs:>2} s {db:+d} dB x{n}: {c}")
        print(f"\n{name}: transcripts")
        for (secs, t), n in sorted(seen.items(), key=lambda x: (x[0][0] or 0, -x[1])):
            print(f"  {secs:>2} s x{n}: {t[:150]}{'...' if len(t) > 150 else ''}")


# ------------------------------------------------------------------------------------------------- typing (M4)

# Typing, Undo and `kbd type` in a console log: ESP-IDF's `I (ms) tag: text` lines, the device's own clock
TYPING_START = re.compile(r"\((\d+)\) sm: \S+ --(STT_OK--> TYPING|UNDO--> SENDING)")
TYPING_END = re.compile(r"\((\d+)\) hid: (?:typed \d+ bytes \((\d+) undoable characters\) over (.+)|undid (\d+) characters)")
TYPING_BENCH = re.compile(r"\((\d+)\) bench: kbd: typed (\d+) characters in (\d+) ms")
TYPING_LAYOUT = re.compile(r"hid: typing with the (\S+) layout")
TYPING_TROUBLE = re.compile(r"hid: (typing aborted|undo aborted|send chord .* aborted|HID endpoint never became ready|"
                            r"operation ended with a key down|\d+ characters could not be typed)|ble: report not sent")


class TypingLog:
    """Feeds on console lines, one at a time; each typing, Undo and `kbd type` that ends becomes a result."""

    def __init__(self):
        self.start = None  # (device ms, "type" or "undo")
        self.layout = "?"
        self.link = "?"  # where the last dictation went: Undo goes the same way
        self.results = []  # dicts
        self.trouble = []

    def feed(self, line):
        """The result this line completes, if any (and keeps it); or a problem the line reports, as a string."""
        m = TYPING_LAYOUT.search(line)
        if m:
            self.layout = m.group(1)
        m = TYPING_START.search(line)
        if m:
            self.start = (int(m.group(1)), "type" if m.group(2).startswith("STT_OK") else "undo")
            return None
        m = TYPING_TROUBLE.search(line)
        if m:
            self.trouble.append(line.strip())
            self.start = None if "aborted" in line else self.start
            return line.strip()
        m = TYPING_END.search(line)
        if m and self.start is not None:
            t0, kind = self.start
            self.start = None
            if m.group(2) is not None:
                n, self.link = int(m.group(2)), m.group(3).strip()
            else:
                n = int(m.group(4))
            return self._result(kind, self.link, n, int(m.group(1)) - t0)
        m = TYPING_BENCH.search(line)
        if m:
            return self._result("kbd type", "bench", int(m.group(2)), int(m.group(3)))
        return None

    def _result(self, kind, link, n, ms):
        r = {"what": kind, "link": link, "layout": self.layout, "chars": n, "ms": ms,
             "ms_per_char": round(ms / n, 2) if n else None}
        self.results.append(r)
        return r


def typing_line(r):
    per = f"{r['ms_per_char']:6.2f} ms per character" if r["ms_per_char"] is not None else "(no characters)"
    return f"{r['what']:8} {r['link']:9} {r['layout']:7} {r['chars']:4} characters in {r['ms']:6} ms  {per}"


def typing_summary(results, trouble):
    groups = {}
    for r in results:
        if r["ms_per_char"] is not None:
            groups.setdefault((r["what"], r["link"], r["layout"]), []).append(r["ms_per_char"])
    print("\nmedian ms per character (runs)")
    for (what, link, layout), v in sorted(groups.items()):
        print(f"  {what:8} {link:9} {layout:7} {statistics.median(v):6.2f}  ({len(v)}: {', '.join(f'{x:.2f}' for x in v)})")
    print(f"\n{len(trouble)} problem line(s)" + (":" if trouble else ""))
    for t in trouble:
        print("  " + t)


def cmd_typing(a):
    """From saved console logs (`listen`'s, or any capture of the device's console)."""
    log = TypingLog()
    for path in a.logs:
        print(f"# {path}")
        with open(path, errors="replace") as f:
            for line in f:
                r = log.feed(line)
                if isinstance(r, dict):
                    print("  " + typing_line(r))
                elif r:
                    print("  !! " + r)
    typing_summary(log.results, log.trouble)


def find_console():
    """The board's console, whichever build runs: a shipping build's CDC port (303a:4004) or a bring-up build's
    USB-Serial-JTAG port (303a:1001)."""
    for p in list_ports.comports():
        if p.vid == 0x303A and p.pid in (0x4004, 0x1001):
            return p.device
    sys.exit("no board console found (303a:4004, 303a:1001)")


def cmd_listen(a):
    """Records the console (redacted) and prints each typing as it ends. Sends nothing; opened as `run` opens it,
    which resets nothing on either port."""
    port = a.port or find_console()
    dev = Dev(port, a.out)
    log = TypingLog()
    print(f"listening on {port} into {a.out}" + (f" for {a.secs:.0f} s" if a.secs else "") + "; Ctrl-C ends")
    end = time.monotonic() + a.secs if a.secs else None
    seen = 0
    try:
        while end is None or time.monotonic() < end:
            dev._read()
            for _, text in dev.lines[seen:]:
                r = log.feed(dev.redact(text))
                if isinstance(r, dict):
                    print(typing_line(r))
                elif r:
                    print("!! " + r)
            seen = len(dev.lines)
    except KeyboardInterrupt:
        pass
    finally:
        dev.close()
    typing_summary(log.results, log.trouble)


ORDER = ["boot ms", "boot:", "idle diag", "idle sys", "after stt sys", "end sys", "stt", "frames", "stack free:",
         "stack free at end", "idle cpu"]


def sort_key(k):
    for i, p in enumerate(ORDER):
        if k.startswith(p):
            if p == "boot ms":
                names = [n for n, _ in MILESTONES]
                base = k.split(": ", 1)[1].replace(" (est)", "")
                return (i, names.index(base) if base in names else 99, k)
            return (i, 0, k)
    return (99, 0, k)


def fmt(v):
    if v is None:
        return "-"
    if isinstance(v, str):
        return v
    if isinstance(v, float) and not v.is_integer():
        return f"{v:.2f}"
    return str(int(v))


def arguments():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("-p", "--port")
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("run")
    r.add_argument("-o", "--out", required=True, help="NAME.json (NAME.log beside it)")
    r.add_argument("--label", default="")
    r.add_argument("--stt", type=int, default=3, help="uploads per clip length (default 3)")
    r.add_argument("--stt-secs", default="5,30", help="clip lengths, seconds (default 5,30)")
    r.add_argument("--gap", type=int, default=3, help="seconds between uploads (default 3)")
    r.add_argument("--stt-db", type=int, default=0, help="the canned clip this many dB louder (default 0; 28 and up "
                   "engage the level stage's limiter)")
    r.add_argument("--settle", type=float, default=30, help="seconds at Ready before measuring (default 30)")
    r.add_argument("--no-stt", action="store_true")
    r.add_argument("--no-frames", action="store_true")
    r.add_argument("--vocakey-server", action="store_true", help="bench even if the board's endpoint is the VocaKey "
                   "server (vocakey.dev, the firmware's default): refused otherwise")
    s = sub.add_parser("shots")
    s.add_argument("-o", "--out", required=True, help="a directory")
    s.add_argument("--label", default="")
    s.add_argument("--no-reset", action="store_true", help="use the running boot (it must be at Ready)")
    c = sub.add_parser("compare")
    c.add_argument("specs", nargs="+", help="FILE.json, DIR, or NAME=FILE[,FILE|DIR|GLOB...]")
    cs = sub.add_parser("compare-shots")
    cs.add_argument("a")
    cs.add_argument("b")
    li = sub.add_parser("listen")
    li.add_argument("-o", "--out", required=True, help="NAME.log")
    li.add_argument("--secs", type=float, default=0, help="stop after this long (default: at Ctrl-C)")
    ty = sub.add_parser("typing")
    ty.add_argument("logs", nargs="+")
    return ap.parse_args()


def main():
    sys.stdout.reconfigure(line_buffering=True)  # progress shows as it happens, piped or not
    a = arguments()
    try:
        {"run": cmd_run, "shots": cmd_shots, "compare": cmd_compare, "compare-shots": cmd_compare_shots,
         "listen": cmd_listen, "typing": cmd_typing}[a.cmd](a)
    except Refused as e:
        sys.exit(f"refused: {e}")


if __name__ == "__main__":
    main()
