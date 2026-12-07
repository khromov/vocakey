#!/usr/bin/env python3
"""The website's device screens: scenes cut from captures of the real firmware, packed for web/src/lib/screen/player.ts.

  build/assets-venv/bin/python tools/site_screens.py [--takes build/video/takes-site] [--out web/src/lib/screen/frames]
                                                    [--media web/static/media]

The input is eight takes captured with tools/video/capture.py from the scenes in tools/video/scenes/ (a bring-up build on
the board, everything in demo mode; read "Safety first" in tools/video/README.md before touching the board):

  PY=build/assets-venv/bin/python
  for s in site-boot dictation undo site-usb site-pair site-phrases site-setup site-smooth; do
      $PY tools/video/capture.py tools/video/scenes/$s.scene -o build/video/takes-site/$s
  done
  $PY tools/video/capture.py release

A take is one lossless 368x448 PNG per 1/60 s. SCENES below says which frames of which take make each of the site's
screen scenes (story.ts, ScreenScene). The edits are frame numbers in the takes, which are deterministic: the same scene
gives the same pixels on every capture, so they stay valid when a take is captured again from an unchanged scene.

What it writes into --out (replacing its earlier output there):

  manifest.json        what the player reads; its shape is the Manifest type in web/src/lib/screen/frames.ts
  atlas-NN.webp        the pixels, as patches packed side by side
  still-SCENE.webp     each scene's resting picture (368x448), for places that show the screen in 2D
  still-setup@2x.webp  the setup screen at 736x896, for the install section

and into --media: smooth.mp4 and smooth-poster.jpg, the 60 fps callout's loop (site-smooth.scene, rendered whole by
tools/video/render.py; see smooth_video()).

Frames are stored as changes, the way the firmware's own grab sends them: a scene's first frame is the cells (16x16 px)
that are not black, every later frame the cells that differ from the frame before it, merged into rectangles. The
player paints them, in order, onto a 368x448 canvas. A frame the same as the one before costs nothing, and a patch
that recurs anywhere (the same pixels, any position) is stored once. Whole-frame tiles would decode to ~0.66 MB of
bitmap per distinct frame, ~400 MB for these scenes at 60 fps; the patch atlases decode to ~80 MB and download as ~1.5.
Each scene's new patches go into atlases of their own, in chapter order, so the page can load the boot scene first
and the others lazily.

All scenes are 60 fps: the listening wave and the arcs are the moving parts, and they step visibly at 30.
"""
import argparse
import hashlib
import io
import json
import sys
from dataclasses import dataclass, field
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools/video"))
from scene import FPS, H, W, compile_scene  # noqa: E402

CELL = 16  # the patch grid; 368 x 448 is 23 x 28 cells. Every position and size in the manifest is in cells
RECT_FILL = 0.6  # rects(): the least share of changed cells in a patch
ATLAS_W = 2048  # atlas width; each atlas grows to at most ATLAS_MAX_H
ATLAS_MAX_H = 2048
LOSSY_QUALITY = 88
# An atlas is stored lossy only when that is at most this fraction of its lossless size. The UI is flat colour and
# text, which lossless WebP keeps exact and usually smaller; lossy pays off only for busy pictures (cross-fades).
LOSSY_IF_BELOW = 0.6
# The page loads the manifest and the first scene before its screen can wake up, and everything else lazily
BUDGET_FIRST = 300_000
BUDGET_TOTAL = 3_500_000


@dataclass
class Scene:
    """One of the site's screen scenes, cut from a take.

    segments: (start, stop[, step]) frame ranges of the take, as Python ranges, played one after another (a step of
    -1 plays frames backwards). A jump between two segments must be invisible (the frame that would have come
    before the jump target is the same picture as the last one played), unless `fades` asks for a cross-fade.
    fades: {index of the segment after the jump: frames}: the last frame before the jump is held and cross-faded
    into the next segment as it plays.
    marks: {name: take frame} moments for the page (screen/types.ts), mapped to seconds from the scene's start.
    """
    name: str
    take: str
    segments: list
    fades: dict = field(default_factory=dict)
    marks: dict = field(default_factory=dict)


# In chapter order (story.ts), which is also the order the page loads them in. Frame numbers are 1/60 s in the take.
SCENES = [
    # Starting, Connecting, Ready. The take settles on "Not ready / Wi-Fi not connected" (no Wi-Fi yet) and
    # cross-fades out of it until frame 23: the scene starts on the first whole "Starting" frame.
    Scene("boot", "site-boot", [(24, 204)], marks={"ready": 126}),
    # Ready, the big button pressed at frame 36 (held), Listening with the wave. The take's first 36 frames are one
    # picture, the same as boot's resting one: start 0.4 s before the press. Rests on the last listening frame.
    Scene("talk", "dictation", [(12, 223)], marks={"press": 36, "release": 223}),
    # Transcribing (the arc), Typing from frame 294, Ready "Send or undo" from 366 (settled at 389).
    Scene("type", "dictation", [(223, 420)], marks={"typing": 294, "typed": 366}),
    # "Send or undo", Send tapped at 492, Sending from 498 (Enter is struck), Ready. Starts on the picture type rests on.
    Scene("send", "dictation", [(456, 636)], marks={"send": 498}),
    # "Send or undo", Undo tapped at 264, its button swells (265-269). The firmware then shows "Sending" while it
    # deletes (Undo uses the same state as Send), from 270 until that title has faded out at 316. Cut: the swell
    # plays back as the release (269 to 264, the layout 316 has; the button really does spring back as it dims),
    # then cross-fades into 316. Fading from the swollen button would show the big button twice, side by side.
    Scene("undo", "undo", [(228, 270), (268, 263, -1), (316, 396)], fades={2: 8}, marks={"undo": 270}),
    # "Not ready / No computer connected", then the cable: "Ready / USB keyboard" from frame 60.
    Scene("usb", "site-usb", [(0, 156)], marks={"plugged": 60}),
    # Ready (USB keyboard), the gear tapped at 30, Settings, the Bluetooth card tapped at 84, "Ready to pair",
    # "Connected" at 180. Two holds are shortened, each cut inside a run of identical frames: Settings (64-83) and
    # "Ready to pair" (118-179).
    Scene("pair", "site-pair", [(12, 82), (84, 160), (180, 276)], marks={"connected": 180}),
    # Ready, the Phrases pill tapped at frame 30 and its list opening, the first phrase tapped at 120, "Sending" from
    # 126 (typed, then Send), Ready again from 180: `sent` is that moment, when the computer card sends the phrase.
    Scene("phrases", "site-phrases", [(12, 312)], marks={"open": 30, "tap": 120, "sent": 180}),
    # The setup screen with its QR code: a still.
    Scene("setup", "site-setup", [(95, 96)]),
]


class Takes:
    def __init__(self, root: Path):
        self.root = root
        self.cache = {}

    def frame(self, take: str, i: int) -> np.ndarray:
        key = (take, i)
        if key not in self.cache:
            p = self.root / take / f"frame_{i:05d}.png"
            if not p.exists():
                sys.exit(f"missing {p}: capture the take first (see the docstring)")
            a = np.asarray(Image.open(p).convert("RGB"))
            if a.shape != (H, W, 3):
                sys.exit(f"{p}: {a.shape[1]}x{a.shape[0]}, expected {W}x{H}")
            self.cache[key] = a
        return self.cache[key]

    def taps(self, take: str):
        """The touches in the take's scene script: (frame, x, y, frames held). `tap` is a short touch (0 held)."""
        _world, events, _end = compile_scene((ROOT / f"tools/video/scenes/{take}.scene").read_text())
        out = []
        for frame in sorted(events):
            for cmd in events[frame]:
                w = cmd.split()
                if w[0] == "tap":
                    out.append((frame, float(w[1]), float(w[2]), 0))
                elif w[0] == "press":  # press X Y MS: the finger is down while its time <= MS (scene.press_ms)
                    out.append((frame, float(w[1]), float(w[2]), round(float(w[3]) * FPS / 1000 + 0.5)))
        return out


def cut(takes: Takes, s: Scene):
    """The scene's frames: [(picture, take frame it shows)], the take frame of a cross-fade being the incoming one."""
    out = []
    for k, seg in enumerate(s.segments):
        frames = range(*seg)
        if not frames or frames.start < 0 or frames.step not in (1, -1):
            sys.exit(f"{s.name}: bad segment {seg}")
        a, step = frames.start, frames.step
        n_fade = s.fades.get(k, 0)
        if k and not n_fade and not np.array_equal(takes.frame(s.take, a - step), out[-1][0]):
            sys.exit(f"{s.name}: the jump to frame {a} is not seamless (frame {a - step} differs from the one played "
                     f"before the jump); move it into a run of identical frames or give it a cross-fade")
        held = out[-1][0].astype(np.float32) if n_fade else None
        for j, i in enumerate(frames):
            pic = takes.frame(s.take, i)
            if j < n_fade:  # the outgoing frame held, the incoming one playing under it
                t = (j + 1) / (n_fade + 1)
                pic = np.rint(held * (1 - t) + pic.astype(np.float32) * t).astype(np.uint8)
            out.append((pic, i))
    return out


def to_index(frames, take_frame: int) -> int:
    """The first output frame showing this take frame or a later one."""
    for k, (_pic, src) in enumerate(frames):
        if src >= take_frame:
            return k
    return len(frames)


def rects(mask: np.ndarray):
    """Cover the True cells of a cell mask with rectangles. Returns [(x, y, w, h)] in cells.

    Runs along each row (bridging one-cell gaps) grow the rectangle above them that they overlap, as long as it stays
    at least RECT_FILL changed cells. Exact row runs would make ~12 patches of each listening-wave frame (a ring with
    a still middle), one box per region would add the middle: this keeps both the count and the area down."""
    done, active = [], []  # [x0, x1, y0, y1, changed cells]
    for y in range(mask.shape[0]):
        row, runs, x = mask[y], [], 0
        while x < len(row):
            if not row[x]:
                x += 1
                continue
            x0 = x
            while x < len(row) and (row[x] or (x + 1 < len(row) and row[x + 1])):
                x += 1
            runs.append((x0, x))
        grown = []
        for x0, x1 in runs:
            n = int(row[x0:x1].sum())
            for r in active + grown:
                if x0 <= r[1] and x1 >= r[0]:
                    nx0, nx1 = min(r[0], x0), max(r[1], x1)
                    if (r[4] + n) / ((nx1 - nx0) * (y + 1 - r[2])) >= RECT_FILL:
                        r[0], r[1], r[3], r[4] = nx0, nx1, y + 1, r[4] + n
                        if r in active:
                            active.remove(r)
                            grown.append(r)
                        break
            else:
                grown.append([x0, x1, y, y + 1, n])
        done += active
        active = grown
    done += active
    return sorted(((r[0], r[2], r[1] - r[0], r[3] - r[2]) for r in done), key=lambda r: (r[1], r[0]))


class Patches:
    """Distinct patches, each stored once, grouped by the scene that first needs them."""

    def __init__(self):
        self.by_hash = {}
        self.items = []  # [{pixels, group}]

    def add(self, pixels: np.ndarray, group: int) -> int:
        key = hashlib.sha1(pixels.tobytes() + bytes(str(pixels.shape), "ascii")).digest()
        if key not in self.by_hash:
            self.by_hash[key] = len(self.items)
            self.items.append({"pixels": pixels, "group": group})
        return self.by_hash[key]


def encode_scene(frames, patches: Patches, group: int):
    """Per frame, the patches to paint over the frame before it (the first frame over black): [id, x, y, ...], the
    position in cells."""
    gh, gw = H // CELL, W // CELL
    prev = np.zeros((H, W, 3), np.uint8)
    out = []
    for pic, _src in frames:
        diff = (pic != prev).any(axis=2)
        mask = diff.reshape(gh, CELL, gw, CELL).any(axis=(1, 3))
        ops = []
        for cx, cy, cw, ch in rects(mask):
            x, y, w, h = cx * CELL, cy * CELL, cw * CELL, ch * CELL
            ops += [patches.add(np.ascontiguousarray(pic[y:y + h, x:x + w]), group), cx, cy]
        out.append(ops)
        prev = pic
    return out


def pack(patches: Patches, groups: int):
    """Shelf-pack each group's patches into atlases of ATLAS_W x <= ATLAS_MAX_H. Returns the atlases as
    (group, Image) and each patch's (atlas, x, y)."""
    where = [None] * len(patches.items)
    atlases = []
    for g in range(groups):
        ids = [i for i, p in enumerate(patches.items) if p["group"] == g]
        # tallest first, then widest; ties by id keep it deterministic
        ids.sort(key=lambda i: (-patches.items[i]["pixels"].shape[0], -patches.items[i]["pixels"].shape[1], i))
        placed = []  # (id, x, y) in the current atlas
        shelf_y = shelf_h = x = 0

        def close():
            if not placed:
                return
            height = max(y + patches.items[i]["pixels"].shape[0] for i, _x, y in placed)
            img = np.zeros((height, ATLAS_W, 3), np.uint8)
            for i, px, py in placed:
                p = patches.items[i]["pixels"]
                img[py:py + p.shape[0], px:px + p.shape[1]] = p
                where[i] = (len(atlases), px, py)
            atlases.append((g, Image.fromarray(img)))
            placed.clear()

        for i in ids:
            h, w = patches.items[i]["pixels"].shape[:2]
            if x + w > ATLAS_W:
                shelf_y, shelf_h, x = shelf_y + shelf_h, 0, 0
            if shelf_y + h > ATLAS_MAX_H:
                close()
                shelf_y, shelf_h, x = 0, 0, 0
            placed.append((i, x, shelf_y))
            x += w
            shelf_h = max(shelf_h, h)
        close()
    return atlases, where


def webp(img: Image.Image, lossless: bool) -> bytes:
    buf = io.BytesIO()
    if lossless:
        img.save(buf, "WEBP", lossless=True, quality=100, method=6, exact=True)
    else:
        img.save(buf, "WEBP", quality=LOSSY_QUALITY, method=6)
    return buf.getvalue()


def best_webp(img: Image.Image):
    """(bytes, 'lossless' | 'lossy', size of the other one), by the LOSSY_IF_BELOW rule."""
    a, b = webp(img, True), webp(img, False)
    return (b, "lossy", len(a)) if len(b) <= LOSSY_IF_BELOW * len(a) else (a, "lossless", len(b))


def short_hash(pic: np.ndarray) -> str:
    return hashlib.sha1(pic.tobytes()).hexdigest()[:12]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--takes", type=Path, default=ROOT / "build/video/takes-site")
    ap.add_argument("--out", type=Path, default=ROOT / "web/src/lib/screen/frames")
    ap.add_argument("--media", type=Path, default=ROOT / "web/static/media", help="where the 60 fps loop goes")
    args = ap.parse_args()

    takes = Takes(args.takes)
    patches = Patches()
    scenes = {}
    cuts = {}
    for g, s in enumerate(SCENES):
        frames = cut(takes, s)
        cuts[s.name] = frames
        n = len(frames)
        taps = []
        for f, x, y, held in takes.taps(s.take):
            k = to_index(frames, f)
            if k >= n or frames[k][1] != f:  # not in the cut (or cut away)
                continue
            tap = {"t": round(k / FPS, 4), "x": x, "y": y, "hold": round(held / FPS, 4)}
            if held and k + held >= n - 1:
                # still down when the scene comes to rest on what the press shows (talk rests on Listening)
                tap["held"] = True
            taps.append(tap)
        scenes[s.name] = {
            "fps": FPS,
            "duration": round(n / FPS, 4),
            "frames": encode_scene(frames, patches, g),
            "head": short_hash(frames[0][0]),
            "tail": short_hash(frames[-1][0]),
            "marks": {k: round(to_index(frames, f) / FPS, 4) for k, f in s.marks.items()},
            "taps": taps,
        }

    atlases, where = pack(patches, len(SCENES))

    args.out.mkdir(parents=True, exist_ok=True)
    for old in [*args.out.glob("atlas-*.webp"), *args.out.glob("still-*.webp"), *args.out.glob("manifest.json")]:
        old.unlink()

    names, kinds, sizes = [], [], []
    for k, (g, img) in enumerate(atlases):
        data, kind, other = best_webp(img)
        name = f"atlas-{k:02d}.webp"
        (args.out / name).write_bytes(data)
        names.append(name)
        kinds.append(f"{kind} (other {other / 1000:.1f} kB)")
        sizes.append(len(data))
    for s in SCENES:
        scenes[s.name]["atlases"] = sorted({where[op][0] for fr in scenes[s.name]["frames"] for op in fr[0::3]})

    # Stills, named by convention (web/src/lib/screen/frames.ts finds them by name)
    stills = {f"still-{s.name}.webp": Image.fromarray(cuts[s.name][-1][0]) for s in SCENES}
    stills["still-setup@2x.webp"] = Image.fromarray(cuts["setup"][-1][0]).resize((W * 2, H * 2), Image.LANCZOS)
    still_bytes = 0
    for name, img in stills.items():
        data = best_webp(img)[0]
        (args.out / name).write_bytes(data)
        still_bytes += len(data)

    manifest = {
        "size": [W, H],
        "cell": CELL,
        "atlases": names,
        # flat, five numbers a patch: atlas, x, y, width, height (cells); shelf packing keeps every patch on the grid
        "patches": [v for (a, x, y), p in zip(where, patches.items)
                    for v in (a, x // CELL, y // CELL, p["pixels"].shape[1] // CELL, p["pixels"].shape[0] // CELL)],
        "scenes": scenes,
    }
    text = json.dumps(manifest, separators=(",", ":"))
    (args.out / "manifest.json").write_text(text + "\n")

    # The report: what each scene adds to the download (atlases are counted with the scene that first needs them)
    print(f"{'scene':7} {'frames':>6} {'s':>5} {'patches':>7} {'atlases':>8} {'kB':>7}")
    for g, s in enumerate(SCENES):
        own = [k for k, (gg, _img) in enumerate(atlases) if gg == g]
        sc = scenes[s.name]
        print(f"{s.name:7} {len(sc['frames']):6d} {sc['duration']:5.2f} "
              f"{sum(1 for p in patches.items if p['group'] == g):7d} "
              f"{','.join(str(k) for k in own):>8} {sum(sizes[k] for k in own) / 1000:7.1f}  marks {sc['marks']}")
    for k, (g, img) in enumerate(atlases):
        print(f"  atlas-{k:02d} {img.width}x{img.height} {sizes[k] / 1000:7.1f} kB {kinds[k]}  ({SCENES[g].name})")
    first = len(text) + sum(sizes[k] for k in scenes[SCENES[0].name]["atlases"])
    total = len(text) + sum(sizes) + still_bytes
    print(f"stills {still_bytes / 1000:.1f} kB, manifest {len(text) / 1000:.1f} kB; first scene with the manifest "
          f"{first / 1000:.1f} kB, everything {total / 1000:.1f} kB; atlases decoded "
          f"{sum(img.width * img.height * 4 for _g, img in atlases) / 1e6:.1f} MB")
    if first > BUDGET_FIRST or total > BUDGET_TOTAL:
        sys.exit(f"over budget: first scene {first} B (at most {BUDGET_FIRST}), all {total} B (at most {BUDGET_TOTAL})")

    smooth_video(args.takes / "site-smooth", args.media)


def smooth_video(take: Path, media: Path):
    """The 60 fps callout's loop (web/src/lib/components/Callouts.svelte): site-smooth.scene as an ordinary H.264 video,
    since it plays in a flat drawing of the device rather than on the 3D one. The screen alone at 2x, its corners cut on
    black, at 60 fps; the take starts and ends on the same frame, so it loops without a seam. Without the take the
    committed video stays as it is."""
    if not (take / "take.json").exists():
        print(f"no take at {take}: {media / 'smooth.mp4'} left as it is")
        return
    import subprocess
    import tempfile

    media.mkdir(parents=True, exist_ok=True)
    render = [sys.executable, str(ROOT / "tools/video/render.py"), str(take),
              "--scale", "2", "--body", "none", "--bg", "#000000", "--no-shadow", "--pad", "0"]
    # CRF 22: clean even mid-fling, ~1.2 MB for the 9 s loop
    subprocess.run([*render, "--crf", "22", "-o", str(media / "smooth.mp4")], check=True)
    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run([*render, "--still", "0", "-o", f"{tmp}/poster.png"], check=True)
        Image.open(f"{tmp}/poster.png").convert("RGB").save(media / "smooth-poster.jpg", quality=86, optimize=True,
                                                             progressive=True)


if __name__ == "__main__":
    main()
