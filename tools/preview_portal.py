#!/usr/bin/env python3
"""Serve the device's settings page on a computer, so it can be reviewed and
tested without flashing a board.

The page is main/settings_page.html, built from frontend/ (`bun run build`
there; not in git), which the firmware embeds as it is and sends after the line that says
its mode (PAGE_TOP_* in main/provisioning.c). This sends them the same way,
and answers the page's requests from a mock device. Both of the device's modes
run at once:

    python3 tools/preview_portal.py               # hotspot :4174, home network :4175
    python3 tools/preview_portal.py --delay 600   # slow answers, to see the waits
    python3 tools/preview_portal.py --pin 123456  # a known PIN, for scripted tests

  http://127.0.0.1:4174  the setup hotspot: no PIN, a mock /scan that includes
                         the kind of SSIDs a hostile neighbour would broadcast.
                         Starts as a fresh device; a save there is remembered.
  http://127.0.0.1:4175  the home network: the PIN step first, then the
                         settings of an already set-up device. The PIN is
                         printed at start; five wrong ones lock the page, as on
                         the device.

The mock answers as provisioning.c does: the same status codes, the same JSON,
the same refusal texts (the PIN's read from the C file, post_save's copied into
save() below: change both together), the same field limits (read from
config_store.h) and the same "leave it blank to keep" rules. What it does not
do is the captive-portal redirect, the radio, or anything after a save. What
the device's own screen would do is a request away (GET or POST works, so a
browser tab can do it):

  /__device/wifi     open the device's Wi-Fi screen: shows the PIN (drawing
                     one if there is none) and lifts a lock
  /__device/new-pin  the screen's "New PIN" button (?pin=NNNNNN picks it)
  /__device/bt-paired  a computer pairs and connects, if pairing is open
  /__device/bt-away    the paired computer goes out of range
  /__reset           both mock devices back to how they started

Bluetooth: the hotspot's device starts with nothing paired ("Ready to pair"),
the home network's with a computer connected. /bt answers as post_bt() does.

The settings file: /config and /unlock carry the device's name and the
preferences set on it (the hotspot's device has the defaults, the home
network's its own), which an export writes into the file. A save from an
imported file brings those preferences back as five more fields; the device
applies them once it is quiet, the mock at once.

Checking a change by hand, on the home-network page: a wrong PIN says how
many tries are left; the fifth locks it, and the right PIN is then refused too
until /__device/wifi; a remembered PIN goes straight in; /__device/new-pin and
then Save goes back to the PIN step with the form kept.
"""
import argparse
import json
import random
import re
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import unquote_to_bytes

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "main" / "provisioning.c"
PAGE = ROOT / "main" / "settings_page.html"
KEYMAP = ROOT / "components" / "core"
CAPS = ROOT / "main" / "config_store.h"
PHRASES_H = ROOT / "components" / "core" / "include" / "core" / "phrases.h"

# What the device would send after json_escape(). The first two are the reason
# the page must use textContent and never innerHTML.
MOCK_SCAN = [
    {"s": '<img src=x onerror="window.__xss=1">', "p": 1},
    {"s": 'quote"net\\path', "p": 0},
    {"s": "Café ☕", "p": 1},
    {"s": "HomeWiFi-5G", "p": 1},
    {"s": "openguest", "p": 0},
]

FRESH = {"ssid": "", "pass": "", "key": "", "url": "", "model": "", "lang": "",
         "layout": "", "sendkey": 0, "orient": 0, "insecure": 0, "unasked": 0, "saver": 0, "phrases": []}
SET_UP = {"ssid": "HomeWiFi-5G", "pass": "correct horse", "key": "sk-mock-0000",
          "url": "https://api.openai.com/v1/audio/transcriptions",
          "model": "gpt-transcribe", "lang": "", "layout": "se-mac",
          "sendkey": 1, "orient": 4, "insecure": 0, "unasked": 0, "saver": 0,
          "phrases": ["On my way!", 'Quote " and back\\slash', "Sounds good, thanks!"]}
# The preferences set on the device itself (ui_prefs_t), but for the Bluetooth switch, which is the mock's bt_on: the
# defaults (UI_PREFS_DEFAULT_*), which an erase puts back, and the set-up device's.
FRESH_PREFS = {"bright": 6, "aon": 1, "dim": 30, "beep": 65}
SET_UP_PREFS = {"bright": 4, "aon": 0, "dim": 60, "beep": 40}
# Each device's name (core/devname.h: its hotspot's and its Bluetooth keyboard's, made from its MAC address).
DEVICE_ID = {"ap": "VocaKey-1A2B", "lan": "VocaKey-3C4D"}
# What a save may carry of them, and the most each may be (post_save; form_get_uint in core/formdec.c).
PREFS_MAX = {"bright": 8, "aon": 1, "dim": 300, "beep": 100, "ble": 1}


# ---------------------------------------------------------------- the C file

def decode_c_escapes(s: str) -> bytes:
    out, i = bytearray(), 0
    simple = {"n": 10, "t": 9, "r": 13, '"': 34, "\\": 92, "'": 39, "0": 0, "?": 63}
    while i < len(s):
        c = s[i]
        if c != "\\":
            out += c.encode()
            i += 1
            continue
        nxt = s[i + 1]
        if nxt == "x":
            # The file closes the literal after an escape followed by a hex
            # digit, so every \x here has exactly two.
            out.append(int(s[i + 2:i + 4], 16))
            i += 4
        elif nxt in simple:
            out.append(simple[nxt])
            i += 2
        else:
            out += c.encode()
            i += 1
    return bytes(out)


def extract(name: str) -> str:
    """The value of `static const char name[] = "..." "...";`, comments and all."""
    src = SRC.read_text()
    tok = r'(?:\s|/\*.*?\*/|"(?:[^"\\\n]|\\.)*")'
    m = re.search(rf"static const char {name}\[\]\s*=({tok}+);", src, re.S)
    if not m:
        sys.exit(f"could not find {name} in {SRC}")
    parts = [t.group(1) for t in re.finditer(r'/\*.*?\*/|"((?:[^"\\\n]|\\.)*)"', m.group(1), re.S)
             if t.group(1) is not None]
    return b"".join(decode_c_escapes(p) for p in parts).decode("utf-8")


def uncommented(path: Path) -> str:
    """C source without its comments, so a #define or a table entry inside one is not read as real. String and
    character literals are stepped over whole: the default endpoint holds a "//"."""
    return re.sub(r"(\"(?:[^\"\\\n]|\\.)*\"|'(?:[^'\\\n]|\\.)*')|/\*.*?\*/|//[^\n]*",
                  lambda m: m[1] or "", path.read_text(), flags=re.S)


def define(path: Path, name: str) -> int:
    m = re.search(rf"^[ \t]*#define\s+{name}\s+(\d+)", uncommented(path), re.M)
    if not m:
        sys.exit(f"could not find {name} in {path}")
    return int(m.group(1))


PHRASES_MAX = define(PHRASES_H, "PHRASES_MAX")
PHRASES_BYTES_MAX = define(PHRASES_H, "PHRASES_BYTES_MAX")
# post_save's buffer: the settings, then each phrase's "&phN=" and their space as %XX, twice over (provisioning.c).
MAX_BODY = define(SRC, "MAX_BODY_SETTINGS") + PHRASES_MAX * 6 + 3 * 2 * PHRASES_BYTES_MAX
PIN_MAX_FAILS = define(SRC, "PIN_MAX_FAILS")
# Each field's buffer in app_config_t, terminator included, as form_get sees it.
FIELD_CAP = {"ssid": define(CAPS, "CONFIG_SSID_CAP"), "pass": define(CAPS, "CONFIG_PASS_CAP"),
             "key": define(CAPS, "CONFIG_API_KEY_CAP"), "url": define(CAPS, "CONFIG_STT_URL_CAP"),
             "model": define(CAPS, "CONFIG_STT_MODEL_CAP"),
             "lang": define(CAPS, "CONFIG_STT_LANGUAGE_CAP"),
             "layout": define(CAPS, "CONFIG_KBD_LAYOUT_CAP"), "clearkey": 8, "clearpass": 8, "insecure": 8, "unasked": 8,
             "saver": 8, "sendkey": 8, "orient": 8, "pin": 8, **{k: 8 for k in PREFS_MAX},
             **{f"ph{i}": PHRASES_BYTES_MAX + 1 for i in range(PHRASES_MAX)}}


NO_PAGE = (f"{PAGE.relative_to(ROOT)} is missing: build it with `bun run build` in frontend/ "
           "(it is not in git; tools/idf.sh builds it before the firmware)")


def page(mode: str) -> bytes:
    """send_form(): the mode line, then the page as the firmware embeds it. Read on every request, so a
    `bun run build` shows at the next reload."""
    body = PAGE.read_bytes() if PAGE.exists() else f"<p>{NO_PAGE}</p>".encode()
    return extract("PAGE_TOP_LAN" if mode == "lan" else "PAGE_TOP_AP").encode() + body


def result(name: str) -> bytes:
    return (extract("PAGE_MSG_TOP") + extract(name)).encode()


def layouts() -> set:
    """keymap_by_name(): the names of the layouts in keymap_layouts[] (components/core/keymap.c)."""
    names = {}
    for f in KEYMAP.glob("keymap_*.c"):
        m = re.search(r'keymap_layout_t\s+(keymap_\w+)\s*=\s*\{[^}]*?\.name\s*=\s*"([^"]+)"', f.read_text())
        if m:
            names[m[1]] = m[2]
    table = re.search(r"keymap_layouts\[\]\s*=\s*\{([^}]*)\}", uncommented(KEYMAP / "keymap.c"))[1]
    return {names[sym] for sym in re.findall(r"&(keymap_\w+)", table)}


# ---------------------------------------------------------------- the device

def form_get(body: bytes, name: str):
    """core/formdec.c: the first whole-key match, '+' and %XX decoded. Returns
    the value, None when absent, or False when malformed or too long."""
    for pair in body.split(b"&"):
        k, eq, v = pair.partition(b"=")
        if eq and k == name.encode():
            if re.search(rb"%(?![0-9A-Fa-f]{2})", v):
                return False
            raw = unquote_to_bytes(v.replace(b"+", b" "))
            if b"\x00" in raw or len(raw) + 1 > FIELD_CAP.get(name, 8):  # core/formdec.c refuses a NUL
                return False
            return raw.decode("latin-1")
    return None


def tidy(raw: str) -> str:
    """textnorm_clean() on a phrase: whitespace runs one space, the ends trimmed, C0 controls and
    broken UTF-8 gone. form_get() hands the bytes over as latin-1."""
    text = raw.encode("latin-1").decode("utf-8", "ignore")
    text = "".join(c for c in text if ord(c) >= 0x20 or c in "\r\n\t")
    return re.sub(r"[ \r\n\t\u00a0]+", " ", text).strip(" ")


def printable(s: str) -> bool:
    return all(0x21 <= ord(c) <= 0x7E for c in s)


def form_uint(raw, top: int):
    """form_get_uint(): None when absent, False when not at most five digits up to `top`, else the number."""
    if raw is None or raw is False:
        return raw
    if not re.fullmatch(r"[0-9]{1,5}", raw) or int(raw) > top:
        return False
    return int(raw)


def old_unasked(d, sent):
    """post_save(): "unasked" absent keeps what is stored (the page sends it only when changed there)."""
    return d.cfg.get("unasked", 0) if sent is None else int(sent == "1")


def new_pin() -> str:
    return "".join(random.choice("0123456789") for _ in range(6))


FIXED_PIN = ""  # --pin: the PIN at start and after /__reset


class Device:
    def __init__(self, mode: str):
        self.mode = mode
        self.lock = threading.Lock()
        self.reset()

    def reset(self):
        self.cfg = dict(SET_UP if self.mode == "lan" else FRESH)
        self.prefs = dict(SET_UP_PREFS if self.mode == "lan" else FRESH_PREFS)
        self.pin = FIXED_PIN or new_pin()
        self.fails, self.locked = 0, False
        # ble_kbd.c in three facts: the switch, a computer is paired, it is connected; and
        # whether the pairing window is open (always, while nothing is paired).
        self.bt_on, self.bt_bonded, self.bt_linked = True, self.mode == "lan", self.mode == "lan"
        self.bt_window = False

    def erase(self):
        """post_erase(): config_erase() takes the settings and the preferences (the defaults come back, Bluetooth on),
        ble_kbd_forget_all() every pairing."""
        self.cfg = dict(FRESH)
        self.prefs = dict(FRESH_PREFS)
        self.bt_on = True
        self.bt_bonded = self.bt_linked = self.bt_window = False

    def bt(self, on=None) -> dict:
        """bt_json(): st is ble_kbd_status(), name the device's (net_device_name(): made up here)."""
        pairable = not self.bt_bonded or self.bt_window
        st = 0 if not self.bt_on else 2 if self.bt_linked else 1 if pairable else 0
        return {"on": int(self.bt_on if on is None else on), "bonded": int(self.bt_bonded), "st": st,
                "name": DEVICE_ID[self.mode]}

    def bt_do(self, what: str):
        """post_bt(): the answer, or None for an unknown `do`."""
        if what in ("on", "off"):
            self.bt_on = what == "on"
            self.bt_linked = self.bt_on and self.bt_bonded  # the paired computer reconnects
            self.bt_window = False
        elif what == "pair":
            self.bt_window = self.bt_window or self.bt_on
        elif what == "forget":
            self.bt_bonded = self.bt_linked = self.bt_window = False
        elif what != "status":
            return None
        return self.bt()

    def config_json(self) -> bytes:
        c = self.cfg
        return json.dumps({"id": DEVICE_ID[self.mode], "fw": "preview", "ssid": c["ssid"], "url": c["url"],
                           "model": c["model"],
                           "lang": c["lang"], "layout": c["layout"], "sendkey": c["sendkey"],
                           "orient": c["orient"], "insecure": c["insecure"], "unasked": c["unasked"],
                           "saver": c["saver"],
                           "has_pass": int(bool(c["pass"])),
                           "has_key": int(bool(c["key"])), "key": c["key"], "pass": c["pass"],
                           "lan": int(self.mode == "lan"),
                           "phrases": c["phrases"], "prefs": dict(self.prefs, ble=int(self.bt_on)), "bt": self.bt()},
                          separators=(",", ":")).encode()

    def try_pin(self, given) -> tuple:
        """pin_try(): ("ok"|"wrong"|"locked", tries left)."""
        if self.locked:
            return "locked", 0
        if self.pin and given == self.pin:
            return "ok", 0
        self.fails += 1
        self.locked = self.fails >= PIN_MAX_FAILS
        return ("locked", 0) if self.locked else ("wrong", PIN_MAX_FAILS - self.fails)


DEVICES = {}


def say(msg: str) -> None:
    print(time.strftime("%H:%M:%S"), msg, flush=True)


class Handler(BaseHTTPRequestHandler):
    dev: Device = None
    delay = 0.0

    def _send(self, status: int, body: bytes, ctype: str) -> None:
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def html(self, body: bytes, status: int = 200) -> None:
        self._send(status, body, "text/html; charset=utf-8")

    def text(self, status: int, msg: str) -> None:
        # httpd_resp_send_err(): the message alone, labelled text/html.
        self._send(status, msg.encode(), "text/html")

    def json(self, status: int, body: bytes) -> None:
        self._send(status, body, "application/json")

    def body(self, cap: int):
        """read_body(): None for an empty body or one of `cap` bytes or more."""
        n = int(self.headers.get("Content-Length") or 0)
        data = self.rfile.read(n) if n else b""
        return data if 0 < n < cap else None

    def device_hook(self) -> bool:
        if not self.path.startswith("/__"):
            return False
        d = self.dev
        if self.path.startswith("/__reset"):
            for dev in DEVICES.values():
                with dev.lock:
                    dev.reset()
            msg = "both mock devices reset; LAN PIN " + DEVICES["lan"].pin
        elif self.path.startswith("/__device/wifi"):
            with d.lock:  # provisioning_pin()
                d.pin = d.pin or new_pin()
                d.fails, d.locked = 0, False
            msg = f"Wi-Fi screen opened: PIN {d.pin}, lock lifted"
        elif self.path.startswith("/__device/new-pin"):
            chosen = re.search(r"[?&]pin=(\d{6})\b", self.path)
            with d.lock:  # provisioning_new_pin()
                d.pin = chosen.group(1) if chosen else new_pin()
                d.fails, d.locked = 0, False
            msg = f"New PIN: {d.pin}"
        elif self.path.startswith("/__device/bt-paired"):
            with d.lock:
                if d.bt_on and not d.bt_linked and (not d.bt_bonded or d.bt_window):
                    d.bt_bonded = d.bt_linked = True
                    d.bt_window = False
                msg = f"Bluetooth: {d.bt()}"
        elif self.path.startswith("/__device/bt-away"):
            with d.lock:
                d.bt_linked = False
                msg = f"Bluetooth: {d.bt()}"
        else:
            self.text(404, "no such hook")
            return True
        say(f"[{d.mode}] {msg}")
        self._send(200, (msg + "\n").encode(), "text/plain; charset=utf-8")
        return True

    def do_GET(self):
        if self.device_hook():
            return
        d = self.dev
        if self.path.startswith("/scan"):
            time.sleep(self.delay)
            self.json(200, json.dumps(MOCK_SCAN if d.mode == "ap" else []).encode())
        elif self.path.startswith("/config"):
            time.sleep(self.delay)
            if d.mode == "lan":
                self.json(403, b'{"error":"pin","lan":1}')
            else:
                self.json(200, d.config_json())
        else:
            self.html(page(d.mode))

    def do_POST(self):
        if self.device_hook():
            return
        time.sleep(self.delay)
        d = self.dev
        path = self.path.split("?")[0]
        if path not in ("/unlock", "/save", "/erase", "/bt"):
            self.text(405, "Specified method is invalid for this resource")
            return
        # /save reads into MAX_BODY; /unlock, /erase and /bt into 64 bytes.
        data = self.body(MAX_BODY if path == "/save" else 64)
        with d.lock:
            if path == "/unlock":
                return self.unlock(d, data)
            if path == "/bt":
                return self.bluetooth(d, data)
            if d.mode == "ap" and path == "/erase":
                d.erase()
                say("[ap] erased")
                return self.html(result("PAGE_ERASED"))
            if data is None:
                return self.text(400, "The form arrived empty or too large.")
            if d.mode == "lan":
                verdict, _ = d.try_pin(form_get(data, "pin") or "")
                if verdict != "ok":
                    say(f"[lan] {path} refused: {verdict} PIN ({d.fails} wrong so far)")
                    return self.text(403, extract("MSG_PIN_LOCKED" if verdict == "locked" else "MSG_PIN_WRONG"))
            if path == "/erase":
                d.erase()
                d.pin = ""
                say("[lan] erased; the device would now open its setup hotspot")
                return self.html(result("PAGE_ERASED_LAN"))
            return self.save(d, data)

    def bluetooth(self, d: Device, data):
        """post_bt(): the PIN first on the home network, then `do`, then the state."""
        if data is None:
            return self.text(400, "The form arrived empty or too large.")
        if d.mode == "lan":
            verdict, _ = d.try_pin(form_get(data, "pin") or "")
            if verdict != "ok":
                say(f"[lan] /bt refused: {verdict} PIN ({d.fails} wrong so far)")
                return self.text(403, extract("MSG_PIN_LOCKED" if verdict == "locked" else "MSG_PIN_WRONG"))
        what = form_get(data, "do") or ""
        answer = d.bt_do(what)
        if answer is None:
            return self.text(400, "The form arrived malformed.")
        if what in ("on", "off"):
            answer["on"] = int(what == "on")
        if what != "status":
            say(f"[{d.mode}] /bt {what}: {answer}")
        return self.json(200, json.dumps(answer, separators=(",", ":")).encode())

    def unlock(self, d: Device, data):
        if d.mode == "ap":
            return self.json(200, d.config_json())
        if data is None:
            return self.text(400, "The form arrived empty or too large.")
        verdict, left = d.try_pin(form_get(data, "pin") or "")
        say(f"[lan] /unlock: {verdict}" + (f", {left} left" if verdict == "wrong" else ""))
        if verdict == "ok":
            return self.json(200, d.config_json())
        if verdict == "locked":
            return self.json(403, b'{"error":"locked"}')
        return self.json(403, b'{"error":"pin","left":%d}' % left)

    def save(self, d: Device, data: bytes):
        """post_save(): the same checks, in the same order, with the same words."""
        f = {k: form_get(data, k) for k in FIELD_CAP}
        too_long = [("ssid", "The network name is too long."),
                    ("pass", "The Wi-Fi password is too long."),
                    ("key", "The API key is too long."), ("url", "The endpoint is too long."),
                    ("model", "The model name is too long."),
                    ("lang", "The language code is too long."),
                    ("layout", "The form arrived malformed."), ("clearkey", "The form arrived malformed."),
                    ("clearpass", "The form arrived malformed."),
                    ("insecure", "The form arrived malformed."), ("unasked", "The form arrived malformed.")]
        for k, msg in too_long:
            if f[k] is False:
                return self.text(400, msg)
        # "Battery saver": "1" or "0", sent only when it was changed on the page; absent keeps what is stored.
        saver = form_uint(f["saver"], 1)
        if saver is False:
            return self.text(400, "The form arrived malformed.")
        # The device's own preferences: only from an imported settings file, and then all five.
        prefs = {k: form_uint(f[k], top) for k, top in PREFS_MAX.items()}
        sent = [v for v in prefs.values() if v is not None]
        if (any(v is False for v in sent) or len(sent) not in (0, len(PREFS_MAX))
                or (sent and prefs["dim"] not in (0, 15, 30, 60, 300))):  # ui_prefs_dim_offered()
            return self.text(400, "The form arrived malformed.")
        phrases = [f[f"ph{i}"] for i in range(PHRASES_MAX)]  # core/phrases.c: phrases_from_form()
        tidied = [t for t in (tidy(v) for v in phrases if v) if t]
        need = sum(len(t.encode()) for t in tidied) + max(0, len(tidied) - 1)
        if any(v is False for v in phrases):
            return self.text(400, "The phrases are too long together. Shorten them to save.")
        if need > PHRASES_BYTES_MAX:
            pct = (need * 100 + PHRASES_BYTES_MAX - 1) // PHRASES_BYTES_MAX
            return self.text(400, f"The phrases take {pct}% of their space. Shorten them to save.")
        url, model, lang = f["url"] or "", f["model"] or "", f["lang"] or ""
        if not f["ssid"]:
            return self.text(400, "Enter the name of the Wi-Fi network.")
        if not url or not printable(url) or "@" in url or not url.startswith(("https://", "http://")):
            return self.text(400, "The endpoint must be an http:// or https:// address, with no spaces or @.")
        if f["key"] and not printable(f["key"]):
            return self.text(400, "The API key must have no spaces.")
        if not model or not printable(model):
            return self.text(400, "Enter a model name, with no spaces.")
        if not printable(lang):
            return self.text(400, "The language code must have no spaces, as in en or pt.")
        if f["layout"] and f["layout"] not in layouts():
            return self.text(400, "This firmware does not have that keyboard layout.")
        new = dict(FRESH, ssid=f["ssid"], url=url, model=model, lang=lang, layout=f["layout"] or "",
                   insecure=int(f["insecure"] == "1" and url.startswith("https://")),
                   unasked=old_unasked(d, f["unasked"]),
                   saver=d.cfg.get("saver", 0) if saver is None else saver)
        try:
            sk = int(f["sendkey"] or 0)
            new["sendkey"] = sk if 0 <= sk < 4 else 0
        except ValueError:
            pass
        try:
            o = int(f["orient"] or 0)
            new["orient"] = {2: 0, 3: 1}.get(o, o if o in (0, 1, 4) else 0)
        except ValueError:
            pass
        old = d.cfg
        new["pass"] = f["pass"] or (old["pass"] if new["ssid"] == old["ssid"] and not f["clearpass"] else "")
        new["key"] = f["key"] or ("" if f["clearkey"] else old["key"])
        # None of the fields: a page without phrases, and the stored ones stay.
        if all(v is None for v in phrases):
            new["phrases"] = old["phrases"]
        else:
            new["phrases"] = tidied
        changed = new["ssid"] != old["ssid"] or new["pass"] != old["pass"]
        d.cfg = new
        if sent:
            # The device holds them until it is quiet, then the screens take them as if set there (and store them):
            # here, at once.
            d.prefs = {k: prefs[k] for k in FRESH_PREFS}
            if bool(prefs["ble"]) != d.bt_on:
                d.bt_do("on" if prefs["ble"] else "off")
            say(f"[{d.mode}] preferences from a settings file: {prefs}")
        shown = {k: ("•" * len(v) if k in ("pass", "key") and v else v) for k, v in new.items()}
        say(f"[{d.mode}] saved {shown}")
        if d.mode == "ap":
            return self.html(result("PAGE_SAVED"))
        return self.html(result("PAGE_SAVED_LAN_NET" if changed else "PAGE_SAVED_LAN"))

    def log_message(self, *a):
        pass


def serve(mode: str, port: int, delay: float) -> ThreadingHTTPServer:
    # Threaded, unlike the device: a browser's idle preconnected socket would
    # otherwise hold a single-threaded server. Each device's state has a lock.
    DEVICES[mode] = Device(mode)
    handler = type(f"Handler_{mode}", (Handler,), {"dev": DEVICES[mode], "delay": delay})
    srv = ThreadingHTTPServer(("127.0.0.1", port), handler)
    srv.daemon_threads = True
    return srv


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--port", type=int, default=4174, help="the hotspot's port; the LAN page is on the next one")
    ap.add_argument("--delay", type=int, default=0, help="milliseconds before each answer")
    ap.add_argument("--pin", default="", help="use this PIN instead of a random one (for scripted tests)")
    a = ap.parse_args()
    FIXED_PIN = a.pin
    hot = serve("ap", a.port, a.delay / 1000)
    lan = serve("lan", a.port + 1, a.delay / 1000)
    if not PAGE.exists():
        print(f"warning: {NO_PAGE}", file=sys.stderr)
    sizes = ", ".join([f"settings_page.html {PAGE.stat().st_size if PAGE.exists() else 'missing'}"] + [f"{n} {len(extract(n).encode())}" for n in
                      ("PAGE_MSG_TOP", "PAGE_SAVED", "PAGE_SAVED_LAN",
                       "PAGE_SAVED_LAN_NET", "PAGE_ERASED", "PAGE_ERASED_LAN")])
    print(f"bytes: {sizes}")
    print(f"setup hotspot  http://127.0.0.1:{a.port}    (mock scan, {len(MOCK_SCAN)} networks; fresh device)")
    print(f"home network   http://127.0.0.1:{a.port + 1}    PIN {DEVICES['lan'].pin}  "
          f"(/__device/wifi, /__device/new-pin, /__reset)", flush=True)
    threading.Thread(target=hot.serve_forever, daemon=True).start()
    lan.serve_forever()
