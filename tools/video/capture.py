#!/usr/bin/env python3
"""Record the device's real UI frame by frame: a scene script in, one lossless PNG per 1/60 s of UI time out.

  capture.py SCENE -o DIR            run the scene on the device, write DIR/frame_00000.png … and DIR/take.json
  capture.py SCENE --dry-run         compile the scene and print what would be sent, frame by frame (no device)
  capture.py status                  what the device's `ui` command reports (demo mode, grabbing, overrides)
  capture.py release                 end it all: overrides off, demo mode off, the clock running (do this last)

Options for a take:
  -p PORT          the serial port (default: the first /dev/cu.usbmodem*)
  --settle S       seconds the UI settles in the world before frame 0 (default 2)
  --range A:B      only frames A..B-1 (the frames before are computed, not sent: a partial re-take)
  --every N        every Nth frame only (a quick preview; not a video)
  --check-shot K   every Kth frame, also take Halo's own `shot` and require it to be pixel-identical
  --method shot    every frame by Halo's `shot` instead of `ui grab` (slow; a cross-check of the fast path)

Needs a bring-up build with demo mode (main/ui/ui_debug.h). README.md here explains the scene format, how the
capture works, and what keeps the owner's computer and settings safe while it runs.
"""
import argparse
import glob
import hashlib
import json
import os
import re
import sys
import time
from concurrent.futures import ThreadPoolExecutor

import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.dirname(HERE))  # tools/: halo.py
import scene as scenelib  # noqa: E402

W, H, FPS = scenelib.W, scenelib.H, scenelib.FPS
FRAME_US = int(1e6 / FPS + 0.5)  # Halo's clock advances by exactly this per step (halo_frame.cpp)
NPX = W * H

# Fields the firmware added later (menu=, closing=, flip=, ...) may sit between home= and frames=
STATUS_RE = re.compile(rb"ui: demo=(\d) want=(\d) grab=(\d) home=(\d)(?: \w+=\S+)* frames=(\d+) clock_us=(\d+)")
GRAB_RE = re.compile(rb"GRAB (\d+) (\d+) (\d+) ([01])((?: \d+)*)\n")  # + render, wait, encode us
SHOT_HEAD = b"SHOT %d %d\n" % (W, H)


class DeviceError(Exception):
    pass


def rgb_lut():
    """RGB565 → RGB888, each channel scaled to the full range."""
    v = np.arange(65536, dtype=np.uint32)
    r, g, b = v >> 11, (v >> 5) & 63, v & 31
    out = np.empty((65536, 3), np.uint8)
    out[:, 0] = (r * 255 + 15) // 31
    out[:, 1] = (g * 255 + 31) // 63
    out[:, 2] = (b * 255 + 15) // 31
    return out


LUT = rgb_lut()


def apply_tokens(frame, data):
    """Apply one `ui grab` packet (main/ui/ui_debug.h) to frame: a flat uint16 array of RGB565 values, changed in
    place. 00 — skip n pixels, 01 — n of the colour that follows, 10 — n pixels that follow; n — the low 14 bits."""
    off, pos, end = 0, 0, len(data)
    while off < end:
        w = data[off] | data[off + 1] << 8
        off += 2
        n, kind = w & 0x3FFF, w >> 14
        if kind == 0:
            pos += n
        elif kind == 1:
            frame[pos:pos + n] = data[off] << 8 | data[off + 1]
            off += 2
            pos += n
        elif kind == 2:
            frame[pos:pos + n] = np.frombuffer(data, ">u2", n, off)
            off += 2 * n
            pos += n
        else:
            raise DeviceError("bad token in a frame")
        if pos > NPX:
            raise DeviceError("a frame's tokens run past the picture")


def adler32(data):
    import zlib
    return zlib.adler32(data) & 0xFFFFFFFF


class Device:
    def __init__(self, port, log_path=None):
        import halo  # tools/halo.py: opens the port without resetting the board

        if port is None:
            ports = sorted(glob.glob("/dev/cu.usbmodem*"))
            if not ports:
                raise DeviceError("no /dev/cu.usbmodem* port: is the board plugged in?")
            port = ports[0]
        self.ser = halo.open_port(port)
        self.ser.timeout = 0.02
        self.buf = bytearray()
        self.log = open(log_path, "a") if log_path else None
        self.bytes_in = 0

    def close(self):
        self.ser.close()
        if self.log:
            self.log.close()

    def note(self, s):
        if self.log:
            self.log.write(s if s.endswith("\n") else s + "\n")

    def send(self, *lines):
        for line in lines:
            if len(line) > scenelib.LINE_MAX or "\n" in line:
                raise DeviceError(f"not a command line: {line!r}")
        self.ser.write(("\n".join(lines) + "\n").encode())
        self.ser.flush()
        self.note("".join(f">> {line}\n" for line in lines))

    def _fill(self, deadline):
        # One byte (waiting up to the port's timeout for it), then whatever else has arrived: read(4096) would wait
        # the whole timeout for a short reply
        data = self.ser.read(1)
        if data and self.ser.in_waiting:
            data += self.ser.read(self.ser.in_waiting)
        if data:
            self.buf += data
            self.bytes_in += len(data)
        elif time.time() > deadline:
            return False
        return True

    def _drop_text(self, upto):
        """Log and drop the device's text before buf[upto]."""
        if upto > 0:
            self.note(self.buf[:upto].decode("utf-8", "replace"))
            del self.buf[:upto]

    def wait_text(self, regex, timeout=3.0):
        """The next log line matching regex (a bytes regex); everything before it is logged and dropped."""
        deadline = time.time() + timeout
        while True:
            m = regex.search(self.buf)
            if m:
                eol = self.buf.find(b"\n", m.end() - 1 if m.group(0).endswith(b"\n") else m.end())
                if eol >= 0:
                    line = bytes(self.buf[m.start():eol + 1])
                    self._drop_text(m.start())
                    del self.buf[:eol + 1 - m.start()]
                    return regex.match(line)
            elif len(self.buf) > 65536:
                self._drop_text(len(self.buf) - 4096)
            if not self._fill(deadline):
                raise DeviceError(f"no reply matching {regex.pattern!r} within {timeout} s")

    def status(self):
        self.send("ui")
        m = self.wait_text(STATUS_RE)
        k = ["demo", "want", "grab", "home", "frames", "clock_us"]
        return dict(zip(k, (int(x) for x in m.groups())))

    def read_grab(self, timeout=10.0):
        """(frame number, clock_us, key, tokens), or None for GRAB NONE; raises on a damaged packet."""
        deadline = time.time() + timeout
        while True:
            i = self.buf.find(b"GRAB ")
            if i >= 0:
                self._drop_text(i)
                if self.buf.startswith(b"GRAB NONE\n"):
                    del self.buf[:10]
                    return None
                eol = self.buf.find(b"\n")
                if eol >= 0:
                    m = GRAB_RE.match(self.buf)
                    if not m:  # some other line that happens to start so
                        self._drop_text(eol + 1)
                        continue
                    no, clock, n, key = (int(x) for x in m.groups()[:4])
                    self.timing = [int(x) for x in m.group(5).split()]
                    start = m.end()
                    while len(self.buf) < start + n + 12:
                        if not self._fill(deadline):
                            raise DeviceError("a frame stopped arriving")
                    tail = self.buf.find(b"\n", start + n + 11)
                    while tail < 0:
                        if not self._fill(deadline):
                            raise DeviceError("a frame's end did not arrive")
                        tail = self.buf.find(b"\n", start + n + 11)
                    data = bytes(self.buf[start:start + n])
                    trailer = bytes(self.buf[start + n:tail + 1])
                    del self.buf[:tail + 1]
                    mt = re.fullmatch(rb"\nGRAB END (\d+)\n", trailer)
                    if not mt or int(mt.group(1)) != adler32(data):
                        raise DeviceError(f"frame {no}: damaged in transfer")
                    return no, clock, key, data
            elif len(self.buf) > 4:
                self._drop_text(len(self.buf) - 4)
            if not self._fill(deadline):
                raise DeviceError("no frame from the device")

    def read_shot(self, timeout=20.0):
        """Halo's `shot`: the frame as RGB565 values (flat uint16)."""
        deadline = time.time() + timeout
        while True:
            i = self.buf.find(SHOT_HEAD)
            if i >= 0:
                self._drop_text(i)
                need = len(SHOT_HEAD) + NPX * 2
                while len(self.buf) < need:
                    if not self._fill(deadline):
                        raise DeviceError("a shot stopped arriving")
                raw = bytes(self.buf[len(SHOT_HEAD):need])
                del self.buf[:need]
                return np.frombuffer(raw, "<u2").copy()
            elif len(self.buf) > len(SHOT_HEAD):
                self._drop_text(len(self.buf) - len(SHOT_HEAD))
            if not self._fill(deadline):
                raise DeviceError("no shot from the device")


def png_writer(path, frame):
    Image.fromarray(LUT[frame].reshape(H, W, 3), "RGB").save(path, compress_level=1)


def demo_on(dev):
    """Demo mode on, confirmed by the firmware, before anything else is sent. Nothing a scene does may reach the
    state machine, the speaker, the worker or the stored settings until the device itself says demo mode is on."""
    try:
        st = dev.status()
    except DeviceError:
        raise DeviceError("the device does not answer `ui`: is this a bring-up build (CONFIG_VOCAKEY_ENABLE_HID=n) "
                          "with demo mode (main/ui/ui_debug.h)?")
    dev.send("ui grab off", "ui demo 1", "resume")
    deadline = time.time() + 5
    while not st["demo"]:
        if time.time() > deadline:
            raise DeviceError("demo mode did not come on: is the screen's frame task running?")
        time.sleep(0.1)
        st = dev.status()
    return st


def preamble(dev, world, settle_frames, say):
    """Demo mode, the default world and the scene's, the main screen, then the UI settled with the clock paused."""
    demo_on(dev)
    say("demo mode on (confirmed by the device)")
    dev.send(*scenelib.DEFAULT_WORLD)
    if world:
        dev.send(*world)
    for _ in range(8):  # back to the main screen, one screen at a time
        time.sleep(0.15)
        if dev.status()["home"]:
            break
        dev.send("back")
        time.sleep(0.6)
    else:
        raise DeviceError("could not get back to the main screen")
    dev.send("pause")
    time.sleep(0.1)
    f0 = dev.status()["frames"]
    dev.send(f"step {settle_frames}")
    deadline = time.time() + settle_frames / 30 + 5
    while dev.status()["frames"] < f0 + settle_frames:
        if time.time() > deadline:
            raise DeviceError("the settle steps did not run")
        time.sleep(0.25)
    say(f"world set, settled for {settle_frames} frames with the clock paused")


def run_take(dev, events, nframes, out_dir, opts, say):
    wanted = list(range(nframes))
    if opts.range:
        a, b = opts.range
        wanted = [f for f in wanted if a <= f < min(b, nframes)]
    if opts.every > 1:
        wanted = wanted[::opts.every]
    if not wanted:
        raise DeviceError("no frames to capture")
    event_frames = sorted(events)
    pool = ThreadPoolExecutor(4)
    pending = []
    frame = np.zeros(NPX, np.uint16)
    cur = -1  # the last frame computed (-1: the settled world)
    last_no = last_clock = None
    stats = {"bytes": 0, "keyframes": 0, "retries": 0, "shot_checks": 0}
    use_shot = opts.method == "shot"

    # The device counts the frames it computes (`ui` frames=). `step K` returns at once and the K frames follow at the
    # panel's pace, so whatever must happen after them waits until the count says they are done
    frames0 = dev.status()["frames"]
    stepped = 0

    def wait_computed(what):
        deadline = time.time() + 5 + stepped / 30
        while dev.status()["frames"] < frames0 + stepped:
            if time.time() > deadline:
                raise DeviceError(f"{what}: the device did not compute its frames")
            time.sleep(0.05)

    def advance(to):
        """Compute the frames after cur up to `to`, each event's commands just before its frame. A stretch where
        nothing happens is one `step K`; one followed by an event is sent and waited for here. Returns the commands
        for the last part, still to be sent."""
        nonlocal cur, stepped
        cmds = []
        while cur < to:
            nxt = next((e for e in event_frames if cur < e <= to), to)
            if nxt - 1 > cur:
                cmds.append(f"step {nxt - 1 - cur}")
                stepped += nxt - 1 - cur
                cur = nxt - 1
            if events.get(nxt) and cmds:
                dev.send(*cmds)
                cmds = []
                wait_computed(f"frame {cur}")
            cmds += events.get(nxt, [])
            cmds.append("step 1")
            stepped += 1
            cur = nxt
        return cmds

    t0 = time.time()
    shown = 0
    armed_at = None  # the frame before the first one rendered (the device numbers frames from 1 after it)
    for idx, f in enumerate(wanted):
        if idx == 0 and not use_shot:
            # Rendering starts with the first frame wanted: the ones before it are only computed (all of them,
            # before grabbing is switched on)
            if f > 0:
                dev.send(*advance(f - 1))
                wait_computed(f"frame {f - 1}")
            dev.send("ui grab on")
            m = dev.wait_text(re.compile(rb"ui grab: (on|no memory)"))
            if m.group(1) != b"on":
                raise DeviceError("ui grab: no memory on the device")
            armed_at = cur
        cmds = advance(f)
        if use_shot:
            dev.send(*cmds)
            wait_computed(f"frame {f}")
            dev.send("shot")
            frame = dev.read_shot()
            stats["bytes"] += NPX * 2
        else:
            dev.send(*cmds, f"ui grab {f - armed_at}")
            pkt = None
            for attempt in range(4):
                try:
                    pkt = dev.read_grab()
                    break
                except DeviceError as e:
                    if attempt == 3 or "damaged" not in str(e):
                        raise
                    say(f"frame {f}: {e}; asking for it again")
                    stats["retries"] += 1
                    dev.send("ui grab again")
            if pkt is None:
                raise DeviceError(f"frame {f}: the device computed no frame (GRAB NONE)")
            no, clock, key, data = pkt
            if no != f - armed_at:
                raise DeviceError(f"frame {f}: the device sent its frame {no}, not {f - armed_at}: not in step")
            if last_no is not None:
                adv = f - prev_f
                if (clock - last_clock) % (1 << 32) != adv * FRAME_US:
                    raise DeviceError(f"frame {f}: the device's clock moved {(clock - last_clock) % (1 << 32)} us, "
                                      f"not {adv * FRAME_US}: not in step")
            elif not key:
                raise DeviceError("the first frame came as changes, not whole")
            if key:
                frame[:] = 0
                stats["keyframes"] += 1
            apply_tokens(frame, data)
            stats["bytes"] += len(data)
            last_no, last_clock = no, clock
            if opts.check_shot and idx % opts.check_shot == 0:
                dev.send("shot")
                shot = dev.read_shot()
                stats["shot_checks"] += 1
                if not np.array_equal(shot, frame):
                    bad = int(np.count_nonzero(shot != frame))
                    raise DeviceError(f"frame {f}: `ui grab` and `shot` differ in {bad} pixels")
        prev_f = f
        name = os.path.join(out_dir, f"frame_{(idx if opts.every > 1 else f):05d}.png")
        pending.append(pool.submit(png_writer, name, frame.copy()))
        now = time.time()
        if now - t0 >= shown + 2 or idx == len(wanted) - 1:
            shown = now - t0
            rate = (idx + 1) / max(now - t0, 1e-6)
            say(f"frame {f} ({idx + 1}/{len(wanted)}), {rate:.1f} frames/s, "
                f"{stats['bytes'] / (idx + 1) / 1024:.1f} KB/frame, ETA {(len(wanted) - idx - 1) / rate:.0f} s")
    for p in pending:
        p.result()
    stats["seconds"] = round(time.time() - t0, 2)
    stats["frames"] = len(wanted)
    stats["first_frame"] = wanted[0]
    stats["last_clock_us"] = last_clock
    return stats


def finish(dev):
    """After a take (or a failed one): no more rendering, the clock running. Demo mode stays on."""
    try:
        dev.send("ui grab off", "resume")
    except Exception:
        pass


def cmd_take(args):
    text = open(args.scene).read()
    try:
        world, events, nframes = scenelib.compile_scene(text)
    except scenelib.SceneError as e:
        sys.exit(f"{args.scene}: {e}")
    if args.dry_run:
        print(f"world: {world}")
        for f in sorted(events):
            print(f"frame {f:5d} ({f / FPS:6.3f} s): {'; '.join(events[f])}")
        print(f"end: {nframes} frames = {nframes / FPS:.3f} s")
        return
    if not args.out:
        sys.exit("-o DIR: where the frames go")
    os.makedirs(args.out, exist_ok=True)
    for old in glob.glob(os.path.join(args.out, "frame_*.png")):
        os.remove(old)

    def say(s):
        print(s, file=sys.stderr, flush=True)

    dev = Device(args.port, os.path.join(args.out, "device.log"))
    t0 = time.time()
    try:
        preamble(dev, world, int(round(args.settle * FPS)), say)
        stats = run_take(dev, events, nframes, args.out, args, say)
    except (DeviceError, KeyboardInterrupt) as e:
        finish(dev)
        dev.close()
        sys.exit(f"take failed: {e}" if isinstance(e, DeviceError) else "interrupted")
    finish(dev)
    dev.close()
    meta = {
        "scene": os.path.abspath(args.scene),
        "scene_sha1": hashlib.sha1(text.encode()).hexdigest(),
        "fps": FPS,
        "size": [W, H],
        "frames_in_take": nframes,
        "frames_written": stats["frames"],
        "complete": stats["frames"] == nframes,
        "method": args.method,
        "settle_s": args.settle,
        "every": args.every,
        "range": args.range,
        "capture_seconds": round(time.time() - t0, 2),
        "stats": stats,
    }
    with open(os.path.join(args.out, "take.json"), "w") as f:
        json.dump(meta, f, indent=2)
    say(f"done: {stats['frames']} frames in {stats['seconds']} s ({stats['frames'] / stats['seconds']:.1f} frames/s), "
        f"{stats['bytes'] / 1e6:.1f} MB; total {meta['capture_seconds']} s -> {args.out}")


def cmd_status(args):
    dev = Device(args.port)
    try:
        dev.send("ui")
        for regex in (STATUS_RE, re.compile(rb"ui: state=[^\n]*")):
            print(dev.wait_text(regex).group(0).decode())
    finally:
        dev.close()


def cmd_release(args):
    dev = Device(args.port)
    try:
        dev.send("ui grab off", "ui off", "ui demo 0", "resume")
        time.sleep(0.3)
        st = dev.status()
        print(f"demo mode {'ON (still!)' if st['demo'] else 'off'}, grab {'on' if st['grab'] else 'off'}, "
              f"overrides off, clock running")
        if st["demo"] or st["want"]:
            sys.exit(1)
    finally:
        dev.close()


def main():
    if len(sys.argv) > 1 and sys.argv[1] in ("status", "release"):
        p = argparse.ArgumentParser(prog="capture.py " + sys.argv[1])
        p.add_argument("-p", "--port")
        args = p.parse_args(sys.argv[2:])
        return (cmd_status if sys.argv[1] == "status" else cmd_release)(args)
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("scene")
    p.add_argument("-o", "--out")
    p.add_argument("-p", "--port")
    p.add_argument("--settle", type=float, default=2.0)
    p.add_argument("--range", type=lambda s: tuple(int(x) for x in s.split(":")))
    p.add_argument("--every", type=int, default=1)
    p.add_argument("--check-shot", type=int, default=0)
    p.add_argument("--method", choices=["grab", "shot"], default="grab")
    p.add_argument("--dry-run", action="store_true")
    cmd_take(p.parse_args())


if __name__ == "__main__":
    main()
