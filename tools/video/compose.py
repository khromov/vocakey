#!/usr/bin/env python3
"""Edit captured takes into the finished videos: the website's header loop and the 16:9 showcase.

  compose.py hero        web/media/hero.mp4, hero.webm, hero-poster.jpg — the screen alone, a seamless loop
  compose.py showcase    web/media/vocakey-showcase.mp4 and vocakey-showcase.jpg (its poster, for README.md)
  compose.py all         both

Options:
  --takes DIR   where the takes are, one directory per scene, named as the scene (default build/video/takes)
  --capture     first capture the takes that are missing or whose scene has changed since (tools/video/capture.py;
                the board must be plugged in). Without it, a missing or stale take is an error
  --out DIR     where the videos go (default web/media)
  --jobs N      frames composed in parallel (default: the CPU count, up to 8)
  --still T     only one frame of the showcase at T seconds, to OUT/showcase-T.png (to check a look quickly)

Takes used: scenes/dictation.scene (the hero, and the showcase's dictation) and scenes/settings-tour.scene (the rest
of the showcase). Everything is composed from the takes' lossless PNGs, so each video is encoded once. What is drawn
here — the background, the device body (render.py's), the touch marks, the captions, the computer beside the device —
is drawn from shapes and the UI's own typeface (Google Sans Flex, from the HaloWatch submodule); no outside artwork.

The touch marks follow Halo's synthetic finger exactly as the scene drives it (third_party/HaloWatch/.../halo_ui.cpp:
where it lands, how it moves, when it lifts), and the words typed on the drawn computer follow the scene's states: they
start with `state typing`, at the pace a Bluetooth keyboard types, and leave with Send.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace

import numpy as np
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
import render as renderlib  # noqa: E402  the device body and the screen's corner mask
import scene as scenelib  # noqa: E402

FPS = 60
W, H = scenelib.W, scenelib.H
FFMPEG = os.environ.get("FFMPEG") or shutil.which("ffmpeg") or "/opt/homebrew/bin/ffmpeg"
FONT = os.path.join(ROOT, "third_party/HaloWatch/tools/fonts/GoogleSansFlex.ttf")
SCENES = os.path.join(HERE, "scenes")

# What the dictation says (its voice, seed 148 in dictation.scene, has the same rhythm), typed on the drawn computer
SENTENCE = "Running ten minutes late, probably twenty."
TYPE_CPS = 40  # a Bluetooth keyboard: two reports a key, 12 ms apart (main/hid_kbd.c)

# Colours: the UI's own (main/ui/ui.cpp) and the installer page's (web/index.html)
BG = (0.031, 0.039, 0.047)          # #080a0c
GLOW = np.array([52, 211, 153]) / 255  # C_PRIMARY, the emerald
TEXT = (236, 253, 245)              # C_ON_SURFACE
DIM = (154, 167, 180)               # the page's --fg-dim
FAINT = (110, 122, 134)
ACCENT = (52, 211, 153)             # C_ACCENT
CARET = (52, 211, 153)


def ease(u):  # ease-in-out (cubic)
    u = min(max(u, 0.0), 1.0)
    return 4 * u * u * u if u < 0.5 else 1 - (-2 * u + 2) ** 3 / 2


def ease_out(u):
    u = min(max(u, 0.0), 1.0)
    return 1 - (1 - u) ** 3


# ---------------------------------------------------------------------------------------------------- takes
class Take:
    """A capture of one scene: its frames, its compiled events, and where the finger was."""

    def __init__(self, takes_dir, name):
        self.name = name
        self.dir = os.path.join(takes_dir, name)
        self.scene_path = os.path.join(SCENES, name + ".scene")
        text = open(self.scene_path).read()
        self.sha1 = hashlib.sha1(text.encode()).hexdigest()
        _, self.events, self.n = scenelib.compile_scene(text)
        self.touches = [track(g) for g in gestures(self.events)]

    def problem(self):
        """Why this take cannot be used (None: it can)."""
        meta = os.path.join(self.dir, "take.json")
        if not os.path.exists(meta):
            return "not captured"
        info = json.load(open(meta))
        if info.get("scene_sha1") != self.sha1:
            return "captured from an older version of the scene"
        if not info.get("complete") or info.get("every", 1) != 1:
            return "a partial or preview take"
        if not os.path.exists(self.path(self.n - 1)):
            return "frames missing"
        return None

    def path(self, i):
        return os.path.join(self.dir, f"frame_{min(max(i, 0), self.n - 1):05d}.png")

    def frame(self, i):
        return Image.open(self.path(i)).convert("RGB")

    def find(self, cmd, after=0):
        """The first frame (at or after `after`) whose commands include cmd."""
        for f in sorted(self.events):
            if f >= after and cmd in self.events[f]:
                return f
        raise SystemExit(f"{self.name}.scene: no `{cmd}` (compose.py relies on it)")


def gestures(events):
    """Every synthetic touch in the scene as (frame, x0, y0, x1, y1, seconds, linear) — Halo's syn_start arguments."""
    out = []
    cx, cy = W / 2, H / 2
    for f in sorted(events):
        for c in events[f]:
            w = c.split()
            if w[0] == "tap":
                x, y = float(w[1]), float(w[2])
                out.append((f, x, y, x, y, 0.08, False))
            elif w[0] == "press":
                x, y, ms = (float(v) for v in w[1:4])
                out.append((f, x, y, x, y, ms / 1000, False))
            elif w[0] == "drag":
                x0, y0, x1, y1, ms = (float(v) for v in w[1:6])
                out.append((f, x0, y0, x1, y1, ms / 1000, False))
            elif w[0] == "fling":
                x, y, v, n = (float(v) for v in w[1:5])
                d = w[5]
                dx = -n if d == "left" else n if d == "right" else 0
                dy = -n if d == "up" else n if d == "down" else 0
                out.append((f, x, y, x + dx, y + dy, n / max(v, 1), True))
            elif w[0] == "swipe":
                edge = "edge" in w
                x0 = x1 = cx
                y0 = y1 = cy
                if "up" in w:
                    y0 = H - 10 if edge else H - 100
                    y1 = y0 - 250
                elif "down" in w:
                    y0 = 10 if edge else 100
                    y1 = y0 + 250
                elif "left" in w:
                    x0 = W - 10 if edge else W - 70
                    x1 = x0 - 230
                else:
                    x0 = 10 if edge else 70
                    x1 = x0 + 230
                out.append((f, x0, y0, x1, y1, 0.28, False))
    return out


def track(g):
    """Where the finger is in each frame it is down: Halo's clock gives it t = k × 16,667 µs in the k-th frame after it
    lands, and it is down while t <= the duration; it moves evenly (a fling) or speeding up and slowing down."""
    f0, x0, y0, x1, y1, dur, lin = g
    pts = []
    k = 0
    while k * 16667 <= dur * 1e6 + 1e-6:
        u = k * 16667e-6 / dur if dur > 0 else 1
        e = u if lin else u * u * (3 - 2 * u)
        pts.append((f0 + k, x0 + (x1 - x0) * e, y0 + (y1 - y0) * e))
        k += 1
    return pts


TOUCH_IN, TOUCH_OUT = 3, 14  # frames: the mark appears, and fades after the finger lifts


def touch_marks(take, i):
    """The touch marks to draw in frame i of a take: [(x, y, alpha, scale)] in screen pixels."""
    out = []
    for pts in take.touches:
        first, last = pts[0][0], pts[-1][0]
        if first <= i <= last:
            _, x, y = pts[i - first]
            k = i - first
            out.append((x, y, ease_out((k + 1) / TOUCH_IN), 0.85 + 0.15 * ease_out((k + 1) / TOUCH_IN)))
        elif last < i <= last + TOUCH_OUT:
            _, x, y = pts[-1]
            u = (i - last) / TOUCH_OUT
            out.append((x, y, 1 - ease_out(u), 1 + 0.3 * ease_out(u)))
    return out


def draw_touch(rgb, ox, oy, scale, marks):
    """Paint the marks (a soft white disc with a ring: a fingertip on the glass) into rgb (float, H×W×3, 0..1);
    (ox, oy) is where the screen's top left is in rgb, scale its magnification."""
    for x, y, a, s in marks:
        cx, cy = ox + x * scale, oy + y * scale
        r = 21 * scale * s
        ring = 1.6 * scale
        x0, x1 = int(max(cx - r - 3, 0)), int(min(cx + r + 4, rgb.shape[1]))
        y0, y1 = int(max(cy - r - 3, 0)), int(min(cy + r + 4, rgb.shape[0]))
        if x1 <= x0 or y1 <= y0:
            continue
        yy, xx = np.mgrid[y0:y1, x0:x1].astype(np.float32)
        d = np.hypot(xx + 0.5 - cx, yy + 0.5 - cy)
        fill = np.clip(r - d + 0.5, 0, 1) * 0.26
        edge = np.clip(ring / 2 - np.abs(d - (r - ring / 2)) + 0.5, 0, 1) * 0.55
        cov = (np.maximum(fill, edge) * a)[..., None]
        reg = rgb[y0:y1, x0:x1]
        reg[:] = reg * (1 - cov) + cov


# ---------------------------------------------------------------------------------------------------- type
_fonts = {}


def font(size, weight=620, width=104):
    """Google Sans Flex as the UI sets it (main/ui/assets/halo.conf: wght 620, wdth 104, ROND 100), optical size =
    the pixel size."""
    key = (size, weight, width)
    if key not in _fonts:
        f = ImageFont.truetype(FONT, size)
        f.set_variation_by_axes([min(max(size, 6), 144), width, weight, 100, 0])
        _fonts[key] = f
    return _fonts[key]


def wrap(text, f, width, tracking=0):
    """Lines of at most width px; a '\\n' in the text is a line break of its own (to keep a word from standing
    alone on a line)."""
    lines = []
    for para in text.split("\n"):
        cur = ""
        for word in para.split(" "):
            t = word if not cur else cur + " " + word
            if text_width(t, f, tracking) <= width or not cur:
                cur = t
            else:
                lines.append(cur)
                cur = word
        lines.append(cur)
    return lines


def text_width(s, f, tracking=0):
    return f.getlength(s) + tracking * max(len(s) - 1, 0)


def draw_text(d, x, y, s, f, fill, tracking=0):
    """Text with its baseline at y (tracking: extra px between letters)."""
    if not tracking:
        d.text((x, y), s, font=f, fill=fill, anchor="ls")
        return
    for ch in s:
        d.text((x, y), ch, font=f, fill=fill, anchor="ls")
        x += f.getlength(ch) + tracking


class Layer:
    """A pre-drawn RGBA picture (premultiplied, float) placed at x, y."""

    def __init__(self, img, x, y):
        a = np.asarray(img, np.float32) / 255
        self.rgb = a[..., :3] * a[..., 3:]
        self.a = a[..., 3:]
        self.x, self.y = int(round(x)), int(round(y))
        self.h, self.w = self.a.shape[:2]

    def over(self, out, alpha=1.0, dx=0, dy=0):
        if alpha <= 0.002:
            return
        x, y = self.x + int(round(dx)), self.y + int(round(dy))
        ox0, oy0 = max(x, 0), max(y, 0)
        ox1, oy1 = min(x + self.w, out.shape[1]), min(y + self.h, out.shape[0])
        if ox1 <= ox0 or oy1 <= oy0:
            return
        sl = (slice(oy0 - y, oy1 - y), slice(ox0 - x, ox1 - x))
        reg = out[oy0:oy1, ox0:ox1]
        reg[:] = reg * (1 - self.a[sl] * alpha) + self.rgb[sl] * alpha


def text_block(parts, width, x, y_top):
    """A block of text lines, left aligned at x from y_top: parts = [(text, size, weight, colour, tracking, gap)],
    gap — the space above that part. Returns a Layer."""
    lines = []
    y = 0
    for text, size, weight, color, tracking, gap in parts:
        f = font(size, weight, 104 if weight >= 600 else 100)
        y += gap
        for ln in wrap(text, f, width, tracking):
            y += round(size * 1.0)
            lines.append((ln, f, color, tracking, y))
            y += round(size * 0.24)
    hgt = y + 20
    img = Image.new("RGBA", (int(width) + 20, int(hgt)), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    for ln, f, color, tracking, base in lines:
        draw_text(d, 0, base, ln, f, color + (255,), tracking)
    return Layer(img, x, y_top)


# ---------------------------------------------------------------------------------------------------- encode
def encoder(path, size, kind, crf, audio=False, zones=None, keys=()):
    """An ffmpeg process that takes raw RGB frames on stdin and encodes them once: H.264 High (.mp4, faststart) or
    VP9 (.webm), yuv420p, BT.709, 60 fps. audio: a silent AAC track (some platforms are happier with one).
    zones: x264's, e.g. "0,2,q=6" (frames 0..2 at a fixed, finer quantizer); keys: frames to make key frames."""
    w, h = size
    cmd = [FFMPEG, "-hide_banner", "-loglevel", "error", "-y",
           "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", f"{w}x{h}", "-framerate", str(FPS), "-i", "-"]
    if audio:
        cmd += ["-f", "lavfi", "-i", "anullsrc=channel_layout=stereo:sample_rate=48000"]
    # BT.709 for the conversion and in the tags (ffmpeg takes the tags from the filtered frames: setparams)
    cmd += ["-vf", "scale=out_color_matrix=bt709:out_range=tv:flags=accurate_rnd+full_chroma_int,format=yuv420p,"
                   "setparams=color_primaries=bt709:color_trc=bt709:colorspace=bt709:range=tv",
            "-color_primaries", "bt709", "-color_trc", "bt709", "-colorspace", "bt709", "-color_range", "tv",
            "-r", str(FPS)]
    if kind == "mp4":
        # Level 4.2 (x264 then keeps its reference frames within what 1080p60 hardware decoders take)
        cmd += ["-c:v", "libx264", "-preset", "veryslow", "-crf", str(crf), "-profile:v", "high", "-level:v", "4.2",
                "-pix_fmt", "yuv420p",
                "-x264-params", "aq-mode=3" + (f":zones={zones}" if zones else ""), "-movflags", "+faststart"]
    elif kind == "webm":
        cmd += ["-c:v", "libvpx-vp9", "-pix_fmt", "yuv420p", "-b:v", "0", "-crf", str(crf), "-row-mt", "1",
                "-deadline", "good", "-cpu-used", "1"]
    else:
        raise ValueError(kind)
    if keys:
        cmd += ["-force_key_frames", "expr:" + "+".join(f"eq(n,{k})" for k in keys)]
    if audio:
        cmd += ["-map", "0:v", "-map", "1:a", "-c:a", "aac", "-b:a", "48k", "-shortest"]
    else:
        cmd += ["-an"]
    return subprocess.Popen(cmd + [path], stdin=subprocess.PIPE)


def run_frames(fn, n, jobs, sinks, label):
    """Compose frames 0..n-1 with fn(i) -> uint8 H×W×3 (in parallel) and write each, in order, to every sink."""
    t0 = time.time()
    shown = 0

    def feed(i, fr):
        nonlocal shown
        b = fr.tobytes()
        for s in sinks:
            s.stdin.write(b)
        if time.time() - t0 > shown + 3 or i == n - 1:
            shown = time.time() - t0
            print(f"  {label}: frame {i + 1}/{n}, {(i + 1) / shown:.1f} frames/s", file=sys.stderr, flush=True)

    if jobs > 1:
        import multiprocessing as mp
        global _job_fn
        _job_fn = fn
        with mp.get_context("fork").Pool(jobs) as pool:
            for i, fr in enumerate(pool.imap(_job, range(n), chunksize=4)):
                feed(i, fr)
    else:
        for i in range(n):
            feed(i, fn(i))
    for s in sinks:
        s.stdin.close()
    for s in sinks:
        if s.wait():
            raise SystemExit("ffmpeg failed")


_job_fn = None


def _job(i):
    return _job_fn(i)


def to_u8(rgb):
    return (np.clip(rgb, 0, 1) * 255 + 0.5).astype(np.uint8)


def screen_scaled(take, i, size, cache={}):
    """Frame i of a take scaled to size (Lanczos), as float RGB; consecutive identical frames are scaled once."""
    p = take.path(i)
    key = (p, size)
    if cache.get("key") != key:
        raw = open(p, "rb").read()
        h = hashlib.md5(raw).hexdigest()
        if cache.get("hash") != (h, size):
            img = Image.open(p).convert("RGB").resize(size, Image.LANCZOS)
            cache["img"] = np.asarray(img, np.float32) / 255
            cache["hash"] = (h, size)
        cache["key"] = key
    return cache["img"]


# ---------------------------------------------------------------------------------------------------- the hero
HERO_SCALE = 2        # 736×896: sharp on a 2× screen at the size the page shows it
HERO_START = 7.35     # the loop starts (and its poster is) in the "Send or undo" pause, s into dictation.scene
HERO_END_IDLE = 0.85  # s of the settled Ready screen kept at the end of the take (with the 0.6 s before the press)


def settled_frame(take):
    """The first frame after Send from which the dictation take shows its frame 0 again, pixel for pixel: every
    animation has run out on the same settled Ready screen it started on."""
    i = take.find("ui state ready", after=take.find("ui state sending"))
    ref = np.asarray(take.frame(0))
    while i < take.n - 1 and not np.array_equal(np.asarray(take.frame(i)), ref):
        i += 1
    if i >= take.n - 1:
        raise SystemExit(f"{take.name}: the take never returns to its first frame (the loop and the cut would jump)")
    return i


def hero_plan(take):
    """The loop: frames [start, end) of the take, then [0, start). It is seamless because the take starts and ends
    on the same settled Ready screen (frames identical); the frame after `end - 1` would be frame 0's twin."""
    end = min(take.n, settled_frame(take) + int(round(HERO_END_IDLE * FPS)))
    start = int(round(HERO_START * FPS))
    order = list(range(start, end)) + list(range(0, start))
    t_type = take.find("ui state typing")
    t_sent = take.find("ui state sending") + 2  # the Enter keystroke leaves at once
    loop = len(order) / FPS
    rel = lambda f: ((f - start) % len(order)) / FPS  # noqa: E731
    timing = {"loop": round(loop, 3), "sent": round(rel(t_sent), 3), "type": round(rel(t_type), 3), "cps": TYPE_CPS}
    return order, start, timing


def hero(takes, out_dir, jobs):
    take = takes["dictation"]
    order, start, timing = hero_plan(take)
    size = (W * HERO_SCALE, H * HERO_SCALE)

    def compose(k):
        i = order[k]
        rgb = screen_scaled(take, i, size).copy()
        draw_touch(rgb, 0, 0, HERO_SCALE, touch_marks(take, i))
        return to_u8(rgb)

    mp4, webm = os.path.join(out_dir, "hero.mp4"), os.path.join(out_dir, "hero.webm")
    # The seam. The last frame and the first are the same picture, but an encoder makes the first a key frame and the
    # last the end of a run of predicted ones, and the two come out a little different: a flicker where it wraps
    # (measured: up to 27 levels on 22,000 pixels' edges). x264: both ends coded at a fine fixed quantizer, so both
    # come out as the picture itself. VP9: a key frame where the still run that ends the loop begins, so it ends on
    # a key frame's copy of the same picture as it starts with (left: up to 6–8 levels, on a few dozen pixels)
    n = len(order)
    first = np.asarray(take.frame(order[0]))
    run = n  # where the still run that ends the loop (frames identical to its first) begins
    while run > 1 and np.array_equal(np.asarray(take.frame(order[run - 1])), first):
        run -= 1
    sinks = [encoder(mp4, size, "mp4", crf=18, zones=f"0,1,q=2/{n - 6},{n - 1},q=2"),
             encoder(webm, size, "webm", crf=30, keys=(0, run) if run < n else (0,))]
    run_frames(compose, len(order), jobs, sinks, "hero")
    Image.fromarray(compose(0)).save(os.path.join(out_dir, "hero-poster.jpg"), quality=88, optimize=True,
                                     progressive=True)
    print(f"hero: {len(order)} frames ({len(order) / FPS:.2f} s), loop from {start / FPS:.2f} s of the take; "
          f"page timing {json.dumps(timing)}")
    check_page(timing)
    return timing


def check_page(timing):
    """web/index.html types the dictation into its own text field in step with the video: its data-* attributes
    must say what this loop does."""
    page = os.path.join(ROOT, "web/index.html")
    if not os.path.exists(page):
        return
    html = open(page).read()
    m = re.search(r'<[^>]*class="[^"]*\btyped-out\b[^"]*"[^>]*>', html)
    if not m:
        print("note: web/index.html has no .typed-out element to check", file=sys.stderr)
        return
    tag = m.group(0)
    bad = []
    for k, v in timing.items():
        mm = re.search(rf'data-{k}="([^"]*)"', tag)
        if not mm or abs(float(mm.group(1)) - v) > 0.0015:
            bad.append(f'data-{k}="{v}"')
    if bad:
        print("WARNING: web/index.html's .typed-out is out of step with the video; set " + " ".join(bad),
              file=sys.stderr)
    if f'<span class="typed">{SENTENCE}</span>' not in html:
        print(f"WARNING: web/index.html's .typed should say {SENTENCE!r}", file=sys.stderr)


# ---------------------------------------------------------------------------------------------------- showcase
SW, SH = 1920, 1080
DEV_SCALE = 2.0
DEV_CX, DEV_CY = 560, 540
COL_X, COL_W = 1060, 740  # the column right of the device: captions, the computer, the end card


class Showcase:
    """The 16:9 video: an opening line, the dictation with a drawn computer beside the device, the settings tour,
    and the name. Times are seconds of the video; the device's screen is a sequence of take segments."""

    OPEN = 2.0  # the opening: the first frame of the dictation, held

    def __init__(self, takes):
        self.dict = d = takes["dictation"]
        self.tour = t = takes["settings-tour"]
        # The dictation, until it is back on the settled Ready screen — the tour starts on the same picture
        self.d_end = settled_frame(d)
        t_end = t.n
        self.HOLD_END = 2.0  # the tour's last frame (Ready again), held under the end card
        self.segs = [  # (video start, take, first frame, frames, hold)
            (0.0, d, 0, int(self.OPEN * FPS), True),
        ]
        v = self.OPEN
        self.t_dict = v
        self.segs.append((v, d, 0, self.d_end, False))
        v += self.d_end / FPS
        self.t_tour = v
        self.segs.append((v, t, 0, t_end, False))
        v += t_end / FPS
        self.segs.append((v, t, t_end - 1, int(self.HOLD_END * FPS), True))
        v += self.HOLD_END
        self.duration = v
        self.n = int(round(v * FPS))
        self.build()

    # --- the static picture: background, glow, device body
    def build(self):
        tmp = tempfile.mkdtemp(prefix="compose-")
        try:
            L = renderlib.layout(SimpleNamespace(scale=DEV_SCALE, body="simple", pad=None, canvas=None))
            renderlib.make_static(L, None, True, tmp)
            body = Image.open(os.path.join(tmp, "body.png")).convert("RGBA")
            mask = np.asarray(Image.open(os.path.join(tmp, "mask.png")), np.float32)[..., None] / 255
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
        yy, xx = np.mgrid[0:SH, 0:SW].astype(np.float32)
        bg = np.empty((SH, SW, 3), np.float32)
        bg[:] = BG
        # A soft emerald light behind the device, and a fainter one high on the right, as on the installer page
        g1 = np.exp(-(((xx - DEV_CX) / 620) ** 2 + ((yy - DEV_CY) / 560) ** 2) * 1.6)
        g2 = np.exp(-(((xx - 1420) / 900) ** 2 + ((yy + 200) / 520) ** 2) * 1.4)
        bg += GLOW[None, None, :] * (0.075 * g1 + 0.035 * g2)[..., None]
        bx, by = DEV_CX - L["cw"] / 2, DEV_CY - L["ch"] / 2
        Layer(body, bx, by).over(bg)
        # Dither to 8 bits once (static noise): no bands in the glow
        rng = np.random.default_rng(7)
        noise = (rng.random((SH, SW, 1), np.float32) + rng.random((SH, SW, 1), np.float32) - 1) / 255
        self.plate = np.clip(bg + noise, 0, 1)
        self.plate = (np.floor(self.plate * 255 + 0.5) / 255).astype(np.float32)
        self.sx, self.sy = int(round(bx + L["sx"])), int(round(by + L["sy"]))
        self.ssize = (L["sw"], L["sh"])
        self.mask = mask
        self.layers()

    # --- captions and the end card
    def layers(self):
        x = COL_X
        cap = lambda head, sub: text_block(  # noqa: E731  above the computer
            [(head, 60, 620, TEXT, 0, 0), (sub, 33, 450, DIM, 0, 12)], COL_W, x, 112)
        self.opening = text_block([
            ("VOCAKEY", 26, 650, ACCENT, 4, 0),
            ("A keyboard you talk to", 84, 620, TEXT, 0, 22),
            ("Hold the button and speak. It types the words into your computer.", 38, 450, DIM, 0, 22),
        ], COL_W, x, 0)
        self.opening.y = int(SH / 2 - self.opening.h / 2)
        self.c_dict = [  # (from, to) in seconds of the dictation take
            (0.35, 3.85, cap("Hold the button\nand speak", "It turns into a wave that follows your voice")),
            (3.75, 6.15, cap("Let go: it transcribes,\nthen types", "As keystrokes, over USB or Bluetooth")),
            (6.05, None, cap("Send presses Enter", "Undo deletes what it just typed")),
        ]
        # Seconds of the settings tour; each kicker stays while its captions change under it
        kickers = [(-0.05, 13.25, "SETTINGS, ON THE DEVICE"), (13.15, None, "FIRST SETUP")]
        tour = [
            (0.0, 3.95, "USB or Bluetooth", "One switch decides where the typing goes"),
            (3.85, 7.95, "Match your computer's\nkeyboard layout", "14 layouts, so accented letters come out right"),
            (7.85, 13.25, "Brightness and\nAlways On", "Left alone, the screen dims instead of going dark"),
            (13.15, None, "Set up from your phone", "Scan the code, then enter your Wi-Fi\nand transcription service"),
        ]
        top = int(SH / 2 - 70)
        self.c_tour = []
        for a, b, head, sub in tour:
            blk = text_block([(head, 60, 620, TEXT, 0, 0), (sub, 33, 450, DIM, 0, 12)], COL_W, x, top)
            self.c_tour.append((a, b, blk))
        self.kick = [(a, b, text_block([(k, 26, 650, ACCENT, 4, 0)], COL_W, x, top - 62)) for a, b, k in kickers]
        self.end = text_block([
            ("VocaKey", 80, 620, TEXT, 0, 0),
            ("Hold to talk. It types what you said,\nover USB or Bluetooth. No driver, no app.", 38, 450, DIM, 0, 24),
            ("Open-source firmware for the Waveshare\nESP32-S3-Touch-AMOLED-1.8", 28, 500, FAINT, 0, 40),
        ], COL_W, x, 0)
        self.end.y = int(SH / 2 - self.end.h / 2)
        self.t_end_card = self.t_tour + self.tour.find("tap 62 44") / FPS  # the setup screen's Back
        # The computer: what is typed and when (frames of the dictation take)
        self.f_type = self.dict.find("ui state typing")
        self.f_sent = self.dict.find("ui state sending") + 2
        self.computer = Computer(COL_X, 468, COL_W, 432)

    def screen(self, t):
        """(take, frame) on the device at video time t."""
        seg = self.segs[0]
        for s in self.segs:
            if t + 1e-9 >= s[0]:
                seg = s
        v0, take, f0, n, hold = seg
        k = int(round((t - v0) * FPS))
        return take, (f0 if hold else min(f0 + k, f0 + n - 1))

    def frame(self, i):
        t = i / FPS
        out = self.plate.copy()
        take, f = self.screen(t)
        scr = screen_scaled(take, f, self.ssize).copy()
        draw_touch(scr, 0, 0, DEV_SCALE, touch_marks(take, f) if not self.is_hold(t) else [])
        sw, sh = self.ssize
        reg = out[self.sy:self.sy + sh, self.sx:self.sx + sw]
        reg[:] = scr * self.mask + reg * (1 - self.mask)

        def fade(a, b, t, tin=0.45, tout=0.3):
            """alpha and y offset of a caption shown from a to b (b None: to the end of its part)."""
            if t < a or (b is not None and t > b):
                return 0, 0
            u = ease_out((t - a) / tin)
            al, dy = u, 18 * (1 - u)
            if b is not None and t > b - tout:
                w = ease((t - (b - tout)) / tout)
                al, dy = al * (1 - w), dy - 10 * w
            return al, dy

        # The opening line
        al, dy = fade(0.25, self.OPEN + 0.25, t, tout=0.35)
        self.opening.over(out, al, 0, dy)
        # The dictation: captions and the computer
        td = t - self.t_dict
        end_d = self.d_end / FPS
        for a, b, blk in self.c_dict:
            al, dy = fade(a, b if b is not None else end_d + 0.1, td)
            blk.over(out, al, 0, dy)
        al, dy = fade(0.2, end_d + 0.2, td, tin=0.5, tout=0.4)
        if al > 0:
            fd = int(round(td * FPS))
            self.computer.draw(out, al, dy, self.typed(fd), self.sent(fd), td)
        # The tour
        tt = t - self.t_tour
        until = self.t_end_card - self.t_tour  # a caption with no end: until the end card
        for a, b, blk in self.kick:
            al, dy = fade(a, until if b is None else b, tt, tin=0.5)
            blk.over(out, al, 0, dy)
        for a, b, blk in self.c_tour:
            al, dy = fade(a, until if b is None else b, tt)
            blk.over(out, al, 0, dy)
        # The end card
        al, dy = fade(self.t_end_card + 0.25, None, t, tin=0.6)
        self.end.over(out, al, 0, dy)
        # In from black, out to black
        g = ease(t / 0.5) * (1 - ease((t - (self.duration - 0.45)) / 0.45))
        if g < 1:
            out *= g
        return to_u8(out)

    def is_hold(self, t):
        return t < self.OPEN

    def typed(self, f):
        """How many characters are on the computer in frame f of the dictation."""
        if f < self.f_type:
            return 0
        return min(len(SENTENCE), int((f - self.f_type + 1) * TYPE_CPS / FPS))

    def sent(self, f):
        """0 before the Enter, then 0..1 as the message goes up."""
        return -1 if f < self.f_sent else ease_out((f - self.f_sent) / 22)


class Computer:
    """A plain drawing of 'your computer': a window with a conversation and a text field, in the page's colours.
    Not any real app: a rounded panel, two bubbles and a field with a caret."""

    def __init__(self, x, y, w, h):
        self.x, self.y, self.w, self.h = x, y, w, h
        self.f = font(34, 470, 100)
        self.f_label = font(22, 650, 104)
        self.pad = 28
        self.field_h = 128
        # Wrapped as a person would set it: "Running ten minutes late," / "probably twenty."
        self.lines = wrap(SENTENCE, self.f, 470)
        self.bub_lines = self.lines
        # The still parts, drawn once
        img = Image.new("RGBA", (w, h + 60), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        draw_text(d, 4, 30, "ON YOUR COMPUTER", self.f_label, FAINT + (255,), 3)
        oy = 52
        d.rounded_rectangle((0, oy, w - 1, oy + h - 1), 30, fill=(15, 20, 24, 255), outline=(32, 42, 50, 255), width=2)
        # Their message
        q = "Are you on your way?"
        qw = self.f.getlength(q)
        d.rounded_rectangle((self.pad, oy + self.pad, self.pad + qw + 48, oy + self.pad + 72), 28,
                            fill=(30, 37, 44, 255))
        draw_text(d, self.pad + 24, oy + self.pad + 48, q, self.f, (220, 228, 234, 255))
        self.still = Layer(img, x, y - 52)
        self.oy = y

    def draw(self, out, alpha, dy, n, sent, t):
        w, h, pad = self.w, self.h, self.pad
        img = Image.new("RGBA", (w, h), (0, 0, 0, 0))
        d = ImageDraw.Draw(img)
        fy0 = h - pad - self.field_h
        d.rounded_rectangle((pad, fy0, w - pad, h - pad), 24, fill=(22, 29, 35, 255), outline=(40, 52, 62, 255),
                            width=2)
        lh = 46
        tx, ty = pad + 26, fy0 + 26 + 34
        if sent < 0:
            # The field: what has been typed so far (wrapped as the whole sentence will be, so no word jumps lines)
            left, cx, cy = n, tx, ty
            for i, ln in enumerate(self.lines):
                s = ln[:max(left, 0)]
                if s or i == 0:
                    draw_text(d, tx, ty + i * lh, s, self.f, TEXT + (255,))
                    cx, cy = tx + self.f.getlength(s), ty + i * lh
                left -= len(ln) + 1
                if left < 0:
                    break
            if n == 0:
                draw_text(d, tx, ty, "Message", self.f, (90, 102, 112, 255))
                cx = tx
            typing = 0 < n < len(SENTENCE)
            if typing or (t % 1.0) < 0.55:
                d.rectangle((cx + 3, cy - 32, cx + 6, cy + 8), fill=CARET + (255,))
        else:
            # Sent: the field is empty again and the message rises into the conversation as a bubble
            draw_text(d, tx, ty, "Message", self.f, (90, 102, 112, 255))
            if (t % 1.0) < 0.55:
                d.rectangle((tx + 3, ty - 32, tx + 6, ty + 8), fill=CARET + (255,))
            bw = max(self.f.getlength(s) for s in self.bub_lines) + 48
            bh = len(self.bub_lines) * lh + 30
            bx1 = w - pad
            by_final = pad + 72 + 18
            by = fy0 + (by_final - fy0) * sent
            a = int(255 * min(1, sent * 2.5))
            d.rounded_rectangle((bx1 - bw, by, bx1, by + bh), 28, fill=(16, 78, 58, a))
            for i, s in enumerate(self.bub_lines):
                draw_text(d, bx1 - bw + 24, by + 15 + 34 + i * lh, s, self.f, TEXT + (a,))
        self.still.over(out, alpha, 0, dy)
        Layer(img, self.x, self.oy).over(out, alpha, 0, dy)


def showcase(takes, out_dir, jobs, still=None):
    s = Showcase(takes)
    if still is not None:
        p = os.path.join(out_dir, f"showcase-{still:g}.png")
        Image.fromarray(s.frame(int(round(still * FPS)))).save(p)
        print(p)
        return
    path = os.path.join(out_dir, "vocakey-showcase.mp4")
    run_frames(s.frame, s.n, jobs, [encoder(path, (SW, SH), "mp4", crf=20, audio=True)], "showcase")
    # The poster for README.md: the moment the dictation has been typed, with a play button on it
    t = s.t_dict + (s.dict.find("ui pending 1") + 72) / FPS  # (the caret is lit then)
    poster = Image.fromarray(s.frame(int(round(t * FPS)))).convert("RGBA")
    poster.alpha_composite(play_button(poster.size))
    poster.convert("RGB").save(os.path.join(out_dir, "vocakey-showcase.jpg"), quality=88, optimize=True,
                               progressive=True)
    print(f"showcase: {s.n} frames ({s.n / FPS:.2f} s)")


def play_button(size, r=56):
    """A round play button in the lower right corner of the poster, clear of the drawing (so it reads as a video)."""
    w, h = size
    ss = 4  # drawn 4× and scaled down: smooth edges
    big = Image.new("RGBA", (2 * r * ss, 2 * r * ss), (0, 0, 0, 0))
    d = ImageDraw.Draw(big)
    d.ellipse((0, 0, 2 * r * ss - 1, 2 * r * ss - 1), fill=(236, 253, 245, 235))
    c = r * ss
    tri = [(c - 0.32 * r * ss, c - 0.45 * r * ss), (c - 0.32 * r * ss, c + 0.45 * r * ss), (c + 0.5 * r * ss, c)]
    d.polygon(tri, fill=(8, 10, 12, 255))
    btn = big.resize((2 * r, 2 * r), Image.LANCZOS)
    img = Image.new("RGBA", size, (0, 0, 0, 0))
    img.alpha_composite(btn, (w - 2 * r - 34, h - 2 * r - 34))
    return img


# ---------------------------------------------------------------------------------------------------- main
NEEDS = {"hero": ["dictation"], "showcase": ["dictation", "settings-tour"]}


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("what", choices=["hero", "showcase", "all"])
    p.add_argument("--takes", default=os.path.join(ROOT, "build/video/takes"))
    p.add_argument("--out", default=os.path.join(ROOT, "web/media"))
    p.add_argument("--capture", action="store_true")
    p.add_argument("--jobs", type=int, default=min(os.cpu_count() or 1, 8))
    p.add_argument("--still", type=float)
    a = p.parse_args()
    what = ["hero", "showcase"] if a.what == "all" else [a.what]
    names = sorted({n for w in what for n in NEEDS[w]})
    takes = {}
    for n in names:
        tk = Take(a.takes, n)
        why = tk.problem()
        if why and a.capture:
            print(f"{n}: {why}; capturing it", file=sys.stderr)
            subprocess.run([sys.executable, os.path.join(HERE, "capture.py"), tk.scene_path, "-o", tk.dir],
                           check=True)
            why = tk.problem()
        if why:
            raise SystemExit(f"{n}: {why} — capture it first:\n  {sys.executable} {os.path.join(HERE, 'capture.py')} "
                             f"{tk.scene_path} -o {tk.dir}\n(or run compose.py with --capture)")
        takes[n] = tk
    os.makedirs(a.out, exist_ok=True)
    t0 = time.time()
    if a.still is not None:
        return showcase(takes, a.out, a.jobs, still=a.still)
    if "hero" in what:
        hero(takes, a.out, a.jobs)
    if "showcase" in what:
        showcase(takes, a.out, a.jobs)
    print(f"done in {time.time() - t0:.0f} s -> {a.out}")


if __name__ == "__main__":
    main()
