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
  /__device/bt-failed  the Bluetooth stack did not start (until switched off)
  /__device/profile?k=N  the Transcription picker: profile N (from 0) in use,
                     if it is set up
  /__reset           both mock devices back to how they started

Transcription profiles: /config and /unlock carry every slot ("profiles") and
the one in use ("prof"); a save takes each profile's fields (url, url1, ...),
keeps a slot whose endpoint the form leaves out, and deletes one whose endpoint
is empty, as save_form() does. The home network's device has one profile.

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

# A transcription profile (stt_profile_t). Profile 0 always exists, its empty endpoint and model the defaults; any
# other exists while it has an endpoint.
NO_PROFILE = {"name": "", "url": "", "model": "", "lang": "", "key": "", "insecure": 0}


def profiles(*first):
    """Every slot: the profiles given, from 0, then empty ones."""
    return [dict(NO_PROFILE, **p) for p in first] + [dict(NO_PROFILE) for _ in range(PROFILES - len(first))]


FRESH = {"ssid": "", "pass": "", "layout": "", "sendkey": 0, "orient": 0, "unasked": 0, "saver": 0, "phrases": [],
         "prof": 0}
SET_UP = {"ssid": "HomeWiFi-5G", "pass": "correct horse", "layout": "se-mac",
          "sendkey": 1, "orient": 4, "unasked": 0, "saver": 0,
          "phrases": ["On my way!", 'Quote " and back\\slash', "Sounds good, thanks!"], "prof": 0}
SET_UP_PROFILE = {"key": "sk-mock-0000", "url": "https://api.openai.com/v1/audio/transcriptions",
                  "model": "gpt-transcribe"}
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


def expression(name: str, depth: int = 0) -> int:
    """A #define of provisioning.c that is arithmetic on other defines (MAX_BODY), worked out: each name in it is a
    define of provisioning.c, config_store.h or phrases.h, itself a number or such an expression."""
    if depth > 8:
        sys.exit(f"{name}: defines nested too deep")
    for path in (SRC, CAPS, PHRASES_H):
        text = re.sub(r"\\\n", " ", uncommented(path))  # a define continued over lines, as one
        m = re.search(rf"^[ \t]*#define\s+{name}\s+(.+?)\s*$", text, re.M)
        if m:
            break
    else:
        sys.exit(f"could not find {name} in {SRC}, {CAPS} or {PHRASES_H}")
    expr = re.sub(r"[A-Za-z_]\w*", lambda n: str(expression(n[0], depth + 1)), m.group(1))
    if not re.fullmatch(r"[\d\s()+*/-]+", expr):
        sys.exit(f"{name}: not arithmetic: {m.group(1)}")
    return int(eval(expr))  # digits, spaces, parentheses and + - * / only, checked above


PHRASES_MAX = define(PHRASES_H, "PHRASES_MAX")
PHRASES_BYTES_MAX = define(PHRASES_H, "PHRASES_BYTES_MAX")
PROFILES = define(CAPS, "CONFIG_PROFILES")
# What each profile's fields are called after: nothing for profile 0 (url, key, ...), its index for the others.
SUFFIX = ["" if k == 0 else str(k) for k in range(PROFILES)]
# post_save's buffer: the settings, the profiles, then the phrases (provisioning.c).
MAX_BODY = expression("MAX_BODY")
PIN_MAX_FAILS = define(SRC, "PIN_MAX_FAILS")
# Each field's buffer in app_config_t, terminator included, as form_get sees it.
PROFILE_CAP = {"pname": define(CAPS, "CONFIG_PROFILE_NAME_CAP"), "key": define(CAPS, "CONFIG_API_KEY_CAP"),
               "url": define(CAPS, "CONFIG_STT_URL_CAP"), "model": define(CAPS, "CONFIG_STT_MODEL_CAP"),
               "lang": define(CAPS, "CONFIG_STT_LANGUAGE_CAP"), "clearkey": 8, "insecure": 8}
FIELD_CAP = {"ssid": define(CAPS, "CONFIG_SSID_CAP"), "pass": define(CAPS, "CONFIG_PASS_CAP"),
             **{f"{k}{s}": cap for s in SUFFIX for k, cap in PROFILE_CAP.items()},
             "layout": define(CAPS, "CONFIG_KBD_LAYOUT_CAP"), "clearpass": 8, "unasked": 8, "saver": 8, "prof": 8,
             "sendkey": 8, "orient": 8, "pin": 8, **{k: 8 for k in PREFS_MAX},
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
        self.cfg = dict(SET_UP if self.mode == "lan" else FRESH,
                        profiles=profiles(SET_UP_PROFILE) if self.mode == "lan" else profiles())
        self.prefs = dict(SET_UP_PREFS if self.mode == "lan" else FRESH_PREFS)
        self.pin = FIXED_PIN or new_pin()
        self.fails, self.locked = 0, False
        # ble_kbd.c in three facts: the switch, a computer is paired, it is connected; and
        # whether the pairing window is open (always, while nothing is paired).
        self.bt_on, self.bt_bonded, self.bt_linked = True, self.mode == "lan", self.mode == "lan"
        self.bt_window = False
        # ...and a fourth: switched on, its stack did not start (BLE_KBD_FAILED). The pairing is still known.
        self.bt_failed = False

    def erase(self):
        """post_erase(): config_erase() takes the settings and the preferences (the defaults come back, Bluetooth on),
        ble_kbd_forget_all() every pairing."""
        self.cfg = dict(FRESH, profiles=profiles())
        self.prefs = dict(FRESH_PREFS)
        self.bt_on = True
        self.bt_bonded = self.bt_linked = self.bt_window = False

    def bt(self, on=None) -> dict:
        """bt_json(): st is ble_kbd_status(), name the device's (net_device_name(): made up here)."""
        pairable = not self.bt_bonded or self.bt_window
        st = 0 if not self.bt_on else 3 if self.bt_failed else 2 if self.bt_linked else 1 if pairable else 0
        return {"on": int(self.bt_on if on is None else on), "bonded": int(self.bt_bonded), "st": st,
                "name": DEVICE_ID[self.mode]}

    def bt_do(self, what: str):
        """post_bt(): the answer, or None for an unknown `do`."""
        if what in ("on", "off"):
            self.bt_on = what == "on"
            if not self.bt_on:
                self.bt_failed = False  # the next start is a new one
            self.bt_linked = self.bt_on and self.bt_bonded and not self.bt_failed  # the paired computer reconnects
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
        return json.dumps({"id": DEVICE_ID[self.mode], "fw": "preview", "ssid": c["ssid"],
                           "layout": c["layout"], "pass": c["pass"], "sendkey": c["sendkey"],
                           "orient": c["orient"], "unasked": c["unasked"], "saver": c["saver"],
                           "has_pass": int(bool(c["pass"])), "lan": int(self.mode == "lan"), "prof": c["prof"],
                           # profile 0 under its names from before profiles, for a page loaded from older
                           # firmware (send_config())
                           **{f: c["profiles"][0][f] for f in ("url", "model", "lang", "key")},
                           "insecure": c["profiles"][0]["insecure"], "has_key": int(bool(c["profiles"][0]["key"])),
                           "profiles": [dict(p, has_key=int(bool(p["key"]))) for p in c["profiles"]],
                           "phrases": c["phrases"], "prefs": dict(self.prefs, ble=int(self.bt_on)), "bt": self.bt()},
                          separators=(",", ":")).encode()

    def use_profile(self, k: int) -> bool:
        """The device's Transcription picker: profile k in use, if it is set up."""
        if not 0 <= k < PROFILES or (k and not self.cfg["profiles"][k]["url"]):
            return False
        self.cfg["prof"] = k
        return True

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
        elif self.path.startswith("/__device/bt-failed"):
            with d.lock:
                d.bt_failed, d.bt_linked = d.bt_on, False
                msg = f"Bluetooth: {d.bt()}"
        elif self.path.startswith("/__device/profile"):
            chosen = re.search(r"[?&]k=(\d)\b", self.path)
            with d.lock:
                if not chosen or not d.use_profile(int(chosen.group(1))):
                    self.text(400, "no such profile")
                    return True
                msg = f"profile {d.cfg['prof'] + 1} in use"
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
        """post_save(): the same checks, in the same order, with the same words (save_refusal() in provisioning.c)."""
        f = {k: form_get(data, k) for k in FIELD_CAP}
        old = d.cfg
        # Each profile: named by its endpoint field (absent: a page from before profiles, and it stays as stored),
        # deleted by an empty one (not profile 0, which always exists); only a kept one's other fields are read
        named = [f[f"url{s}"] is not None for s in SUFFIX]
        kept = [named[k] and not (k and f[f"url{s}"] == "") for k, s in enumerate(SUFFIX)]

        def too_long(k):  # prof_too_long()
            s, say_k = SUFFIX[k], f"Profile {k + 1}: " if k else ""
            for field, msg in ((f"key{s}", "The API key is too long."), (f"url{s}", "The endpoint is too long."),
                               (f"model{s}", "The model name is too long."),
                               (f"lang{s}", "The language code is too long.")):
                if f[field] is False:
                    return say_k + msg
            return f"Profile {k + 1}: The name is too long." if f[f"pname{s}"] is False else None

        def invalid(k):  # prof_invalid()
            s, say_k = SUFFIX[k], f"Profile {k + 1}: " if k else ""
            url, model, lang, key = f[f"url{s}"] or "", f[f"model{s}"] or "", f[f"lang{s}"] or "", f[f"key{s}"]
            if not url or not printable(url) or "@" in url or not url.startswith(("https://", "http://")):
                return say_k + "The endpoint must be an http:// or https:// address, with no spaces or @."
            if key and not printable(key):
                return say_k + "The API key must have no spaces."
            if not model or not printable(model):
                return say_k + "Enter a model name, with no spaces."
            if not printable(lang):
                return say_k + "The language code must have no spaces, as in en or pt."
            if any(b < 0x20 or b == 0x7F for b in (f[f"pname{s}"] or "").encode("latin-1")):
                return f"Profile {k + 1}: The name must be on one line."
            return None

        if f["ssid"] is False:
            return self.text(400, "The network name is too long.")
        if f["pass"] is False:
            return self.text(400, "The Wi-Fi password is too long.")
        if too_long(0):
            return self.text(400, too_long(0))
        # The device's own preferences: only from an imported settings file, and then all five.
        prefs = {k: form_uint(f[k], top) for k, top in PREFS_MAX.items()}
        sent = [v for v in prefs.values() if v is not None]
        prof = form_uint(f["prof"], PROFILES - 1)
        # "Battery saver": "1" or "0", sent only when it was changed on the page; absent keeps what is stored.
        saver = form_uint(f["saver"], 1)
        if (f["layout"] is False or f["clearpass"] is False or f["unasked"] is False or saver is False or prof is False
                or any(kept[k] and (f[f"clearkey{s}"] is False or f[f"insecure{s}"] is False)
                       for k, s in enumerate(SUFFIX))
                or any(v is False for v in sent) or len(sent) not in (0, len(PREFS_MAX))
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
        if not f["ssid"]:
            return self.text(400, "Enter the name of the Wi-Fi network.")
        if invalid(0):
            return self.text(400, invalid(0))
        if f["layout"] and f["layout"] not in layouts():
            return self.text(400, "This firmware does not have that keyboard layout.")
        for k in range(1, PROFILES):
            if kept[k] and (too_long(k) or invalid(k)):
                return self.text(400, too_long(k) or invalid(k))
        new_profiles = []
        for k, s in enumerate(SUFFIX):
            if not named[k]:
                new_profiles.append(dict(old["profiles"][k]))
                continue
            if not kept[k]:
                new_profiles.append(dict(NO_PROFILE))
                continue
            url, key, name = f[f"url{s}"], f[f"key{s}"], f[f"pname{s}"]
            new_profiles.append({
                # A page from before profiles has no name field: the stored name stays
                "name": old["profiles"][k]["name"] if name is None else name.encode("latin-1").decode("utf-8", "replace"),
                "url": url, "model": f[f"model{s}"], "lang": f[f"lang{s}"] or "",
                # Empty keeps the slot's stored key, unless the page asked for it to go
                "key": key or ("" if f[f"clearkey{s}"] else old["profiles"][k]["key"]),
                "insecure": int(f[f"insecure{s}"] == "1" and url.startswith("https://"))})
        prof = old["prof"] if prof is None else prof
        new = dict(FRESH, ssid=f["ssid"], layout=f["layout"] or "", unasked=old_unasked(d, f["unasked"]),
                   saver=d.cfg.get("saver", 0) if saver is None else saver,
                   profiles=new_profiles, prof=prof if new_profiles[prof]["url"] else 0)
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
        new["pass"] = f["pass"] or (old["pass"] if new["ssid"] == old["ssid"] and not f["clearpass"] else "")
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
        hide = lambda v: "•" * len(v) if v else v
        shown = dict(new, **{"pass": hide(new["pass"])},
                     profiles=[dict(p, key=hide(p["key"])) for p in new["profiles"] if p["url"]])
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
