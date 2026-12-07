#!/usr/bin/env python3
"""Receive the audio tap's clips and serve a page for listening to them.

The tap build (scripts/audio-tap/build.sh) POSTs every dictation here: the
WAV exactly as it went to the transcription service, plus what came back.
This keeps each one as a .wav and a .json in scripts/audio-tap/clips/
(gitignored), measures it, and serves index.html to listen, look and rate.

    python3 scripts/audio-tap/server.py               # port 8765, what build.sh assumes
    python3 scripts/audio-tap/server.py --port 9000   # then build with --port 9000 too
    python3 scripts/audio-tap/server.py --dir ~/takes # keep the clips somewhere else

  http://127.0.0.1:8765/   the listening page. It answers only this computer:
                           the clips are someone's voice.
  POST /api/clip           the device's uploads, accepted from the LAN.

Each upload is: header X-Tap-Meta-Length: n, then n bytes of JSON, then the
WAV. If the JSON has "raw_bytes", that many bytes at the end are a second WAV:
the same clip before the device levelled it, kept as <id>.raw.wav and offered
on the page next to the first. Nothing here but the standard library.
"""
import argparse
import io
import json
import math
import re
import shutil
import subprocess
import sys
import threading
import time
import wave
from array import array
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import parse_qs, urlsplit

HERE = Path(__file__).resolve().parent
PAGE = HERE / "index.html"

MAX_BODY = 16 * 1024 * 1024  # the device's cap is 120 s at 32 KB/s, ~3.8 MB
MAX_META = 256 * 1024
ID_RE = re.compile(r"^[0-9]{8}-[0-9]{6}-[0-9]{3}(-[0-9]+)?$")

# What the device sends, and the type each must have. Anything else is dropped.
DEVICE_FIELDS = {
    "variant": str, "fw": str, "model": str, "language": str, "status": str, "error": str,
    "transcript": str, "stt_ms": (int, float), "gain_db": (int, float),
    "gain_firmware_db": (int, float), "beep_trimmed": bool, "uptime_s": (int, float),
    "internal_free": (int, float), "raw_bytes": int, "level_ms": (int, float),
    "level_gain_db": (int, float), "level_speech_dbfs": (int, float),
    "level_noise_dbfs": (int, float), "level_limited": (int, float),
}


def strict_json(text):
    """json.loads without NaN and Infinity, which Python accepts and a browser's
    JSON.parse does not: one such number from the network, saved, broke the page
    for every later visit."""
    def refuse(name):
        raise ValueError(f"{name} is not JSON")
    return json.loads(text, parse_constant=refuse)


def dbfs(x):
    return round(20 * math.log10(x / 32768), 1) if x > 0 else -120.0


def percentile(sorted_vals, p):
    if not sorted_vals:
        return 0.0
    k = (len(sorted_vals) - 1) * p
    lo = math.floor(k)
    hi = min(lo + 1, len(sorted_vals) - 1)
    return sorted_vals[lo] + (sorted_vals[hi] - sorted_vals[lo]) * (k - lo)


def analyze(frames, rate):
    """Levels of a mono 16-bit clip. The 20 ms frame levels give a noise floor
    (the quietest 10%) and a speech level (the loudest 5%); their difference is
    a rough signal-to-noise ratio that needs no silence marked by hand."""
    a = array("h")
    a.frombytes(frames[: len(frames) // 2 * 2])
    if sys.byteorder == "big":
        a.byteswap()
    n = len(a)
    if n == 0:
        return {"duration_s": 0.0}
    mean = sum(a) / n
    frame = max(1, rate // 50)
    levels = []
    total = 0.0
    for i in range(0, n - frame + 1, frame):
        seg = a[i : i + frame]
        s1 = sum(seg)
        s2 = sum(v * v for v in seg)
        total += s2
        energy = max(0.0, s2 / frame - 2 * mean * s1 / frame + mean * mean)
        levels.append(dbfs(math.sqrt(energy)))
    levels.sort()
    whole = n // frame * frame
    rms = math.sqrt(max(0.0, total / whole - mean * mean)) if whole else 0.0
    if not levels:  # shorter than one 20 ms frame: one level for all of it
        levels = [dbfs(math.sqrt(max(0.0, sum(v * v for v in a) / n - mean * mean)))]
    noise = percentile(levels, 0.10)
    speech = percentile(levels, 0.95)
    return {
        "duration_s": round(n / rate, 2),
        "peak_dbfs": dbfs(max(max(a), -min(a))),
        "rms_dbfs": dbfs(rms),
        "speech_dbfs": round(speech, 1),
        "noise_dbfs": round(noise, 1),
        "snr_db": round(speech - noise, 1),
        "dc_pct": round(100 * mean / 32768, 2),
        "clipped": a.count(32767) + a.count(-32768),
    }


def lan_address():
    """The address the board should post to: the one on the default route,
    unless that is a VPN tunnel, then the first Ethernet or Wi-Fi with one.
    The same guess as build.sh."""
    def addr(iface):
        try:
            ip = subprocess.run(["ipconfig", "getifaddr", iface], capture_output=True, text=True, timeout=2)
            return ip.stdout.strip() or None
        except Exception:
            return None
    try:
        route = subprocess.run(["route", "-n", "get", "default"], capture_output=True, text=True, timeout=2)
        iface = re.search(r"interface:\s*(\S+)", route.stdout).group(1)
        if not iface.startswith(("utun", "ipsec", "ppp")) and addr(iface):
            return addr(iface)
    except Exception:
        pass
    for i in range(10):
        if addr(f"en{i}"):
            return addr(f"en{i}")
    return None


class Store:
    def __init__(self, root):
        self.root = root
        self.root.mkdir(parents=True, exist_ok=True)
        self.lock = threading.Lock()
        self.clips = {}
        self.rev = 0
        for meta in sorted(root.glob("*.json")):
            try:
                rec = strict_json(meta.read_text())
                if ID_RE.match(rec.get("id", "")) and (root / f"{rec['id']}.wav").exists():
                    self.clips[rec["id"]] = rec
            except (OSError, ValueError):
                print(f"skipping unreadable {meta.name}", file=sys.stderr)

    def _save(self, rec):
        tmp = self.root / f".{rec['id']}.json.tmp"
        tmp.write_text(json.dumps(rec, indent=1, ensure_ascii=False))
        tmp.replace(self.root / f"{rec['id']}.json")

    def add(self, device, wav_bytes, wav_info, stats, raw=None):
        with self.lock:
            now = time.time()
            base = time.strftime("%Y%m%d-%H%M%S", time.localtime(now)) + f"-{int(now * 1000) % 1000:03d}"
            cid, k = base, 2
            while cid in self.clips:
                cid, k = f"{base}-{k}", k + 1
            rec = {
                "id": cid,
                "received": time.strftime("%Y-%m-%dT%H:%M:%S", time.localtime(now)),
                "variant": device.get("variant") or "unlabelled",
                "device": device,
                "wav": wav_info,
                "stats": stats,
                "rating": None,
                "notes": "",
            }
            if raw is not None:
                raw_bytes, raw_info, raw_stats = raw
                rec["raw"] = {"wav": raw_info, "stats": raw_stats}
                (self.root / f"{cid}.raw.wav").write_bytes(raw_bytes)
            (self.root / f"{cid}.wav").write_bytes(wav_bytes)
            self._save(rec)
            self.clips[cid] = rec
            self.rev += 1
            return rec

    def update(self, cid, patch):
        with self.lock:
            rec = self.clips.get(cid)
            if rec is None:
                return None
            if "rating" in patch:
                r = patch["rating"]
                if r is not None and not (isinstance(r, int) and not isinstance(r, bool) and 1 <= r <= 5):
                    raise ValueError("rating is 1-5 or null")
                rec["rating"] = r
            if "notes" in patch:
                if not isinstance(patch["notes"], str) or len(patch["notes"]) > 4000:
                    raise ValueError("notes is a string of at most 4000 characters")
                rec["notes"] = patch["notes"]
            if "variant" in patch:
                v = patch["variant"]
                if not isinstance(v, str) or not 0 < len(v.strip()) <= 40:
                    raise ValueError("variant is 1-40 characters")
                rec["variant"] = v.strip()
            self._save(rec)
            self.rev += 1
            return rec

    def delete(self, cid):
        """Into clips/.trash rather than gone, in case the click was a slip."""
        with self.lock:
            if self.clips.pop(cid, None) is None:
                return False
            trash = self.root / ".trash"
            trash.mkdir(exist_ok=True)
            for ext in (".wav", ".raw.wav", ".json"):
                src = self.root / f"{cid}{ext}"
                if src.exists():
                    shutil.move(str(src), str(trash / src.name))
            self.rev += 1
            return True

    def listing(self):
        with self.lock:
            return self.rev, sorted(self.clips.values(), key=lambda r: r["id"], reverse=True)


def parse_wav(data):
    with wave.open(io.BytesIO(data)) as w:
        if w.getnchannels() != 1 or w.getsampwidth() != 2:
            raise ValueError(f"expected mono 16-bit, got {w.getnchannels()} ch, {8 * w.getsampwidth()}-bit")
        rate = w.getframerate()
        if not 8000 <= rate <= 48000:
            raise ValueError(f"sample rate {rate} Hz")
        frames = w.readframes(w.getnframes())
    return frames, {"rate": rate, "channels": 1, "bits": 16, "bytes": len(data)}


def clean_device_meta(raw):
    if not isinstance(raw, dict):
        raise ValueError("metadata is not a JSON object")
    out = {}
    for key, kind in DEVICE_FIELDS.items():
        val = raw.get(key)
        if isinstance(val, kind) and not (kind is not bool and isinstance(val, bool)):
            if isinstance(val, float) and not math.isfinite(val):
                continue
            out[key] = val[:8000] if isinstance(val, str) else val
    return out


class Handler(BaseHTTPRequestHandler):
    server_version = "audio-tap"
    store = None  # set in main()

    def log_message(self, fmt, *args):
        pass  # one line per clip is printed instead; request noise is not

    def _local(self):
        """The page and its API answer only this machine, and only under its
        own name, so a web page cannot reach them by rebinding a DNS name."""
        if self.client_address[0] not in ("127.0.0.1", "::1", "::ffff:127.0.0.1"):
            return False
        host = (self.headers.get("Host") or "").strip()
        if host.startswith("["):  # [::1] or [::1]:8765
            host = host[: host.find("]") + 1]
        else:
            host = host.rsplit(":", 1)[0]
        return host in ("127.0.0.1", "localhost", "[::1]")

    def _send(self, code, body, ctype="application/json", extra=None):
        if isinstance(body, (dict, list)):
            body = json.dumps(body, ensure_ascii=False).encode()
        elif isinstance(body, str):
            body = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def _read_body(self, limit):
        length = int(self.headers.get("Content-Length") or -1)
        if length < 0 or length > limit:
            raise ValueError(f"body must be 0-{limit} bytes with a Content-Length")
        chunks, got = [], 0
        while got < length:
            chunk = self.rfile.read(min(65536, length - got))
            if not chunk:
                raise ValueError("body ended early")
            chunks.append(chunk)
            got += len(chunk)
        return b"".join(chunks)

    def _json_body(self):
        if not (self.headers.get("Content-Type") or "").startswith("application/json"):
            raise ValueError("send application/json")
        body = strict_json(self._read_body(64 * 1024))
        if not isinstance(body, dict):
            raise ValueError("send a JSON object")
        return body

    # -- routes --

    def do_GET(self):
        if not self._local():
            return self._send(403, {"error": "the listening page answers only 127.0.0.1"})
        url = urlsplit(self.path)
        if url.path in ("/", "/index.html"):
            return self._send(200, PAGE.read_bytes(), "text/html; charset=utf-8")
        if url.path == "/api/clips":
            rev, clips = self.store.listing()
            since = parse_qs(url.query).get("rev", [""])[0]
            port = self.server.server_address[1]
            if since == str(rev):
                return self._send(200, {"rev": rev, "port": port})
            return self._send(200, {"rev": rev, "port": port, "clips": clips})
        m = re.match(r"^/clips/([0-9-]+)((?:\.raw)?)\.wav$", url.path)
        if m and ID_RE.match(m.group(1)):
            path = self.store.root / f"{m.group(1)}{m.group(2)}.wav"
            if path.exists():
                return self._send(200, path.read_bytes(), "audio/wav")
        return self._send(404, {"error": "not found"})

    do_HEAD = do_GET

    def do_POST(self):
        if self.path == "/api/clip":
            return self._receive_clip()
        m = re.match(r"^/api/clips/([0-9-]+)$", self.path)
        if not (m and ID_RE.match(m.group(1))):
            return self._send(404, {"error": "not found"})
        if not self._local():
            return self._send(403, {"error": "local only"})
        try:
            rec = self.store.update(m.group(1), self._json_body())
        except ValueError as e:
            return self._send(400, {"error": str(e)})
        return self._send(200, rec) if rec else self._send(404, {"error": "no such clip"})

    def do_DELETE(self):
        m = re.match(r"^/api/clips/([0-9-]+)$", self.path)
        if not (m and ID_RE.match(m.group(1))):
            return self._send(404, {"error": "not found"})
        if not self._local():
            return self._send(403, {"error": "local only"})
        return self._send(200 if self.store.delete(m.group(1)) else 404, {})

    def _receive_clip(self):
        try:
            body = self._read_body(MAX_BODY)
            meta_len = int(self.headers.get("X-Tap-Meta-Length") or -1)
            if not 0 <= meta_len <= min(MAX_META, len(body)):
                raise ValueError("bad X-Tap-Meta-Length")
            device = clean_device_meta(strict_json(body[:meta_len].decode("utf-8")))
            raw_len = device.get("raw_bytes", 0)
            if not 0 <= raw_len <= len(body) - meta_len:
                raise ValueError("bad raw_bytes")
            wav_bytes = body[meta_len:len(body) - raw_len]
            frames, wav_info = parse_wav(wav_bytes)
            raw = None
            if raw_len:
                raw_bytes = body[len(body) - raw_len:]
                raw_frames, raw_info = parse_wav(raw_bytes)
                raw = (raw_bytes, raw_info, analyze(raw_frames, raw_info["rate"]))
        except (ValueError, wave.Error, EOFError, UnicodeDecodeError) as e:
            why = str(e) or f"not a WAV ({type(e).__name__})"
            print(f"rejected an upload from {self.client_address[0]}: {why}", file=sys.stderr)
            return self._send(400, {"error": why})
        stats = analyze(frames, wav_info["rate"])
        rec = self.store.add(device, wav_bytes, wav_info, stats, raw)
        said = device.get("transcript") or device.get("error") or ""
        print(
            f"{rec['received'][11:]}  {stats['duration_s']:5.1f} s  peak {stats.get('peak_dbfs', 0):6.1f}"
            f"  speech {stats.get('speech_dbfs', 0):6.1f}  noise {stats.get('noise_dbfs', 0):6.1f} dBFS"
            f"  {device.get('status', '?'):<5}  {rec['variant']}  {said[:60]!r}",
            flush=True,
        )
        return self._send(200, {"id": rec["id"]})


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=8765)
    ap.add_argument("--dir", type=Path, default=HERE / "clips", help="where clips are kept (default: %(default)s)")
    args = ap.parse_args()

    Handler.store = Store(args.dir.expanduser().resolve())
    server = ThreadingHTTPServer(("0.0.0.0", args.port), Handler)
    server.daemon_threads = True
    lan = lan_address()
    print(f"listening page   http://127.0.0.1:{args.port}/")
    print(f"device posts to  http://{lan or '<this computer>'}:{args.port}/api/clip"
          f"  (what scripts/audio-tap/build.sh compiles in)")
    print(f"clips kept in    {Handler.store.root}  ({len(Handler.store.clips)} so far)")
    print("macOS may ask whether Python may accept incoming connections: allow it, or the board cannot reach this.")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
