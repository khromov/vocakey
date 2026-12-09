"""Scene scripts: a take of the device's UI, written as a timeline, compiled into device commands per frame.

A scene is plain text (README.md in this directory has the whole vocabulary and an example):

    # comment
    battery 76                  # lines without a time, before the first timed one: the world before the take
    0      state ready          # TIME ACTION [ARGS] [; ACTION [ARGS]]...
    0.5    talk 2.4             # press and hold the talk button for 2.4 s (listening, a voice, then transcribing)
    +2.6   state typing         # +S: S seconds after the previous timed line
    f240   state ready; pending on
    6.0    end                  # the take is over: frames 0 .. round(6.0 * 60) - 1

Time is UI time. Frame i is the picture at i / 60 s; an action at time T is applied before frame round(T * 60) is
computed, so it is visible in that frame (a gesture's finger lands in it). compile_scene() turns the script into
{frame: [device command, ...]}; nothing here talks to the device.
"""
import re

FPS = 60
W, H = 368, 448
LINE_MAX = 63  # the device reads command lines of at most 63 characters

# Where things are on the main screen (main/ui/ui_record.h)
TARGETS = {
    "talk": (184, 224),      # the big button
    "undo": (56, 224),
    "send": (312, 224),
    "settings": (104, 362),  # the gear, under the big button at the left
    "phrases": (264, 362),   # the speech bubble, beside it
    "center": (184, 224),
}

STATES = {"real", "starting", "setup", "connecting", "ready", "listening", "transcribing", "typing", "sending",
          "notready", "error"}
SETTINGS = {"layout", "sendkey", "rotation", "bright", "alwayson", "dim", "volume", "bluetooth"}

# What the take starts from, before the scene's own world lines: a deterministic, believable device. Every value the
# screen shows that would otherwise come from the real board (and could differ between runs or leak the owner's
# network, PIN or settings) is set here
DEFAULT_WORLD = [
    "ui off",
    "ui state ready", "ui setup 0", "ui pending 0", "ui wifi 1", "ui ble 2", "ui bonded 1", "ui host 2",
    "ui usb 1", "ui level off", "ui voice off", "ui clip auto", "ui error", "ui status", "ui batt 82",
    "ui ssid Home", "ui ip 192.168.1.42", "ui pin 482913",
    "ui set layout 0", "ui set sendkey 0", "ui set rotation 0", "ui set bright 6", "ui set alwayson 1",
    "ui set dim 30", "ui set volume 65", "ui set bluetooth 1", "ui set saver 0",
]

# `ui` subcommands a scene may use directly (never demo, off, grab, dim)
UI_ALLOWED = {"state", "setup", "pending", "wifi", "ble", "bonded", "host", "usb", "level", "voice", "clip", "batt",
              "error", "status", "ssid", "ip", "pin", "set", "hotspot", "phrases"}


class SceneError(Exception):
    pass


def frames_for(seconds):
    """A duration as a whole number of frames (at least one)."""
    return max(1, int(round(float(seconds) * FPS)))


def press_ms(frames):
    """The `press` duration that keeps the finger down for exactly this many frames.

    Halo's synthetic finger is down while its time t (0 in the frame it lands, +1/60 each frame) is <= the duration,
    so the duration sits half a frame past the last frame it should cover."""
    return round((frames - 0.5) * 1000 / FPS, 3)


def _num(s, what):
    try:
        return float(s)
    except ValueError:
        raise SceneError(f"{what}: not a number: {s!r}")


def _onoff(s, what):
    s = s.lower()
    if s in ("on", "1", "yes", "true"):
        return 1
    if s in ("off", "0", "no", "false"):
        return 0
    raise SceneError(f"{what}: on or off, not {s!r}")


def _point(args, what):
    """A target name or X Y; returns ((x, y), the rest of args)."""
    if not args:
        raise SceneError(f"{what}: where? (X Y, or one of {', '.join(TARGETS)})")
    if args[0] in TARGETS:
        return TARGETS[args[0]], args[1:]
    if len(args) < 2:
        raise SceneError(f"{what}: X Y")
    x, y = _num(args[0], what), _num(args[1], what)
    if not (0 <= x < W and 0 <= y < H):
        raise SceneError(f"{what}: {x:g} {y:g} is off the {W}x{H} screen")
    return (x, y), args[2:]


def _fmt(v):
    return f"{v:g}"


class Compiler:
    def __init__(self):
        self.world = []      # device commands before the take
        self.events = {}     # frame -> [device commands]
        self.end = None      # frames in the take
        self.talks = 0

    def at(self, frame, cmd):
        if len(cmd) > LINE_MAX:
            raise SceneError(f"command too long for the device ({len(cmd)} > {LINE_MAX} characters): {cmd}")
        self.events.setdefault(frame, []).append(cmd)

    def action(self, frame, words, raw):
        """One action at a frame (None: the world before the take)."""
        name, args = words[0].lower(), words[1:]
        text = raw.split(None, 1)[1].strip() if len(words) > 1 else ""
        out = []  # (frame offset, command)

        def ui(s):
            out.append((0, "ui " + s))

        if name in ("wait", "#"):
            pass
        elif name == "end":
            if frame is None:
                raise SceneError("end needs a time")
            self.end = frame
        elif name == "state":
            if len(args) != 1 or (args[0] not in STATES and not re.fullmatch(r"-?\d+", args[0])):
                raise SceneError(f"state: one of {', '.join(sorted(STATES))}")
            ui("state " + args[0])
        elif name in ("pending", "wifi", "bonded", "usb"):
            ui(f"{name} {_onoff(args[0] if args else '', name)}")
        elif name == "bluetooth":
            m = {"connected": 2, "pairing": 1, "off": 0}
            if not args or args[0] not in m:
                raise SceneError("bluetooth connected|pairing|off")
            ui(f"ble {m[args[0]]}")
        elif name == "host":
            m = {"none": 0, "usb": 1, "bluetooth": 2}
            if not args or args[0] not in m:
                raise SceneError("host usb|bluetooth|none")
            ui(f"host {m[args[0]]}")
        elif name == "level":
            ui("level " + ("off" if args and args[0] == "off" else str(int(_num(args[0] if args else "", name)))))
        elif name == "voice":
            if not args or args[0] in ("on", "off"):
                ui("voice " + (args[0] if args else "on"))
            else:
                ui(f"voice {int(_num(args[0], name))}")
        elif name == "clip":
            if args and args[0] == "from":  # counts like auto, starting at that many ms
                if len(args) != 2:
                    raise SceneError("clip auto | MS | from MS")
                ui(f"clip from {int(_num(args[1], name))}")
            else:
                ui("clip " + ("auto" if not args or args[0] == "auto" else str(int(_num(args[0], name)))))
        elif name in ("error", "status"):
            ui(name if text in ("", "off") else f"{name} {text}")
        elif name in ("ssid", "ip", "pin"):
            if not text:
                raise SceneError(f"{name} TEXT")
            ui(f"{name} {text}")
        elif name == "battery":
            if not args:
                raise SceneError("battery N [charging] | off")
            ui("batt " + " ".join(args))
        elif name == "setup":
            m = {"on": 1, "off": 0, "back": 3}
            if not args or args[0] not in m:
                raise SceneError("setup on|off|back (back: with the Back button)")
            ui(f"setup {m[args[0]]}")
        elif name == "hotspot":
            if len(args) != 2:
                raise SceneError("hotspot SSID PASSWORD")
            ui(f"hotspot {args[0]} {args[1]}")
        elif name == "set":
            if len(args) != 2 or args[0] not in SETTINGS:
                raise SceneError(f"set KEY N, KEY one of {', '.join(sorted(SETTINGS))}")
            ui(f"set {args[0]} {int(_num(args[1], 'set'))}")
        elif name == "ui":
            if not args or args[0] not in UI_ALLOWED:
                raise SceneError(f"ui: only {', '.join(sorted(UI_ALLOWED))} in a scene")
            ui(text)
        else:
            if frame is None:
                raise SceneError(f"{name}: a gesture needs a time")
            out = self.gesture(name, args)
        for off, cmd in out:
            if frame is None:
                self.world.append(cmd)
            else:
                self.at(frame + off, cmd)

    def gesture(self, name, args):
        if name == "tap":
            (x, y), rest = _point(args, name)
            self._no_more(rest, name)
            return [(0, f"tap {_fmt(x)} {_fmt(y)}")]
        if name == "press":
            (x, y), rest = _point(args, name)
            if len(rest) != 1:
                raise SceneError("press X Y SECONDS | press TARGET SECONDS")
            return [(0, f"press {_fmt(x)} {_fmt(y)} {_fmt(press_ms(frames_for(rest[0])))}")]
        if name == "talk":
            # The talk button held for S seconds, as a dictation goes for real: the state machine answers the press
            # with "listening" a frame later (the voice comes with it) and the release with "transcribing"
            if not args:
                raise SceneError("talk SECONDS [voice SEED|quiet]")
            n = frames_for(args[0])
            self.talks += 1
            voice = f"voice {self.talks}"
            if len(args) >= 2 and args[1] == "quiet":
                voice = None
            elif len(args) >= 3 and args[1] == "voice":
                voice = f"voice {int(_num(args[2], 'talk'))}"
            x, y = TARGETS["talk"]
            out = [(0, f"press {_fmt(x)} {_fmt(y)} {_fmt(press_ms(n))}"), (1, "ui state listening")]
            if voice:
                out += [(1, "ui " + voice), (n + 1, "ui voice off")]
            out.append((n + 1, "ui state transcribing"))
            return out
        if name == "drag":
            if len(args) != 5:
                raise SceneError("drag X0 Y0 X1 Y1 SECONDS")
            v = [_num(a, name) for a in args]
            return [(0, f"drag {_fmt(v[0])} {_fmt(v[1])} {_fmt(v[2])} {_fmt(v[3])} {_fmt(v[4] * 1000)}")]
        if name == "fling":
            # fling up|down|left|right [SPEED px/s] [DISTANCE px] [from X Y]: the finger moves at a steady speed and
            # lifts while still moving, as a real flick does. up — the finger goes up (a list scrolls to its end)
            if not args or args[0] not in ("up", "down", "left", "right"):
                raise SceneError("fling up|down|left|right [SPEED] [DISTANCE] [from X Y]")
            d, rest = args[0], args[1:]
            nums = []
            while rest and rest[0] != "from":
                nums.append(_num(rest.pop(0), name))
            speed = nums[0] if nums else 1500
            dist = nums[1] if len(nums) > 1 else 160
            x, y = (184, 300) if d == "up" else (184, 150) if d == "down" else (184, 224)
            if rest:
                (x, y), rest = _point(rest[1:], name)
                self._no_more(rest, name)
            return [(0, f"fling {_fmt(x)} {_fmt(y)} {_fmt(speed)} {_fmt(dist)} {d}")]
        if name == "swipe":
            if args[:1] == ["back"]:
                return [(0, "swipe right edge")]  # the back gesture: from the left edge
            if not args or args[0] not in ("up", "down", "left", "right"):
                raise SceneError("swipe up|down|left|right [edge] | swipe back")
            return [(0, "swipe " + " ".join(args))]
        if name == "back":
            return [(0, "back")]
        raise SceneError(f"unknown action: {name}")

    @staticmethod
    def _no_more(rest, name):
        if rest:
            raise SceneError(f"{name}: unexpected {' '.join(rest)!r}")


TIME_RE = re.compile(r"^(\+?)(\d+(?:\.\d*)?|\.\d+)s?$|^f(\d+)$")


def compile_scene(text):
    """Returns (world commands, {frame: [commands]}, frames in the take)."""
    c = Compiler()
    last_t = None  # frames
    for lineno, line in enumerate(text.splitlines(), 1):
        line = line.split("#", 1)[0].strip()  # a comment (so no '#' in a text)
        if not line:
            continue
        try:
            first, _, rest = line.partition(" ")
            m = TIME_RE.match(first)
            if m:
                if m.group(3) is not None:
                    frame = int(m.group(3))
                else:
                    t = round(float(m.group(2)) * FPS)
                    frame = (last_t or 0) + t if m.group(1) else t
                last_t = frame
                body = rest.strip()
                if not body:
                    continue
            else:
                if last_t is not None:
                    raise SceneError("an action without a time after the take has started")
                frame, body = None, line
            for part in body.split(";"):
                part = part.strip()
                if part:
                    c.action(frame, part.split(), part)
        except SceneError as e:
            raise SceneError(f"line {lineno}: {e}") from None
    if c.end is None:
        raise SceneError("no `TIME end`: how long is the take?")
    late = [f for f in c.events if f >= c.end]
    if late:
        raise SceneError(f"actions at frame {min(late)} or later, after the end (frame {c.end})")
    return c.world, c.events, c.end
