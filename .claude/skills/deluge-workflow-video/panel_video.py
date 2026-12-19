"""Records a delugemu run as an MP4 of the whole front panel, with each input marked.

    import sys; sys.path.insert(0, "<repo>/.claude/skills/deluge-workflow-video")
    from panel_video import PanelVideo, highlighted_row, launch, oled_png

    with launch(firmware="/abs/build/Release/deluge.bin", card="/abs/work/card.img", work="/abs/work") as dz:
        vid = PanelVideo(dz, "/abs/work")           # frames go to work/frames
        vid.caption("Open the clip's sound menu")   # a caption with no control (shown until the next one)
        vid.press("SELECT_ENC")                     # press: ring + caption "Press SELECT"
        vid.turn("SELECT_ENC", 2)                   # turn a knob: "Turn SELECT +2" (detents may be lost)
        vid.turn_until("SELECT_ENC", 1, lambda: highlighted_row(dz) == 2)   # turn until the OLED shows it
        vid.press_until_changed("SELECT_ENC")       # press until the OLED changes (a press mid-zoom is dropped)
        vid.pad(3, 4)                               # a main pad (x 0..15, sidebar 16..17; y 0 is the bottom row)
        vid.hold_until_still(quiet=1.5)             # keep grabbing until the OLED settles (a progress screen)
        vid.hold_while(lambda: busy(dz), 30.0)      # or while your own check says something still runs
        vid.idle(1.0)                               # let a result show
        vid.render("/abs/out/convert-audio-clip.mp4")

Frames are QMP screendumps of the composited panel (2256 x 1584), grabbed in the caller's thread between inputs (the
QMP socket is not shared across threads). Each frame keeps its wall-clock time, so the video plays in real time
whatever the grab rate (7 to 12 fps), except where it holds a frame so it can be read: render() keeps the screen each
input finds (where a turn stopped, before the press) and each screen that appears by itself (a popup) up for at least
SCREEN_SECONDS, each caption for its reading time (READ_BASE + READ_PER_CHAR a character, at least READ_MIN), and the
last frame for END_SECONDS; a turn's frames play in real time. `PanelVideo(..., pace=1.5)` scales those holds.
render() draws a yellow ring on the control for RING_SECONDS after each input, puts the caption (it stays until the
next one) and an enlarged copy of the OLED in a bar under the panel, scales to WIDTH and encodes H.264.

Needs Pillow (the Homebrew ffmpeg has no drawtext filter, so the overlay is drawn in Python) and ffmpeg on PATH.
"""

import contextlib
import os
import shutil
import struct
import subprocess
import sys
import time
import zlib

from PIL import Image, ImageDraw, ImageFont

REPO = os.path.abspath(
    os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..")
)
DELUGEMU = os.environ.get("DELUGEMU_DIR", os.path.expanduser("~/source/delugemu"))
QEMU = os.environ.get(
    "DELUGEMU_QEMU_BIN",
    os.path.expanduser(
        "~/source/delugemu-nightly/DelugEmu-macos-arm64/DelugEmu.app/Contents/MacOS/qemu-system-arm"
    ),
)
sys.path.insert(0, os.path.join(DELUGEMU, "pylib"))
sys.path.insert(0, os.path.join(REPO, "scripts", "generative"))
from delugemu import DelugeSession, geometry

RING_SECONDS = 0.8
CAPTION_SECONDS = (
    1.6  # recorded time caption() waits; on screen a caption stays until the next one
)
# Holds that make a step readable, in video seconds (scaled by PanelVideo's pace)
SCREEN_SECONDS = 2.0  # each new screen on the OLED stays up at least this long
READ_BASE, READ_PER_CHAR, READ_MIN = 1.0, 0.06, 2.2  # a caption's reading time
END_SECONDS = 3.0  # the last frame
SCREEN_CHANGE = (
    0.02  # share of the OLED's pixels a screen that appears by itself (a popup) changes
)
SCREEN_STILL = 0.002  # any smaller change is the same screen
WIDTH = 1280
OLED_BOX = (1146, 266, 1452, 366)  # the OLED window on the skin (x0, y0, x1, y1)
OLED_ZOOM = 2.6
BAR = (
    int((OLED_BOX[3] - OLED_BOX[1]) * OLED_ZOOM) + 40
)  # under the panel: caption left, enlarged OLED right
FONT = "/System/Library/Fonts/Helvetica.ttc"
YELLOW = (255, 210, 0)
SETTLE = 0.5  # seconds of frames after each input, so its effect shows
TURN_SETTLE = (
    0.4  # seconds after a detent before the next grab (no grabs while a knob turns)
)
GRAB_INTERVAL = 0.4  # seconds between grabs while something long runs: each screendump stalls the emulator

# Firmware encoder order, for DelugeSession.encoder(): a direct event, which the firmware reads far more reliably than
# the mouse-wheel path DelugeSession.turn() takes.
ENCODERS = {
    "Y_ENC": 0,
    "X_ENC": 1,
    "TEMPO_ENC": 2,
    "SELECT_ENC": 3,
    "MOD_ENCODER_0": 4,
    "MOD_ENCODER_1": 5,
}

NICE = {"SELECT_ENC": "SELECT"}


def _nice(name):
    name = geometry.canonical(name)
    return NICE.get(name, name.replace("_ENC", " knob").replace("_", " "))


@contextlib.contextmanager
def launch(firmware, card, work, boot_wait=8.0):
    """A real-time delugemu session on `firmware` (absolute path) and `card` (a copy you own: the firmware writes to
    it). Holds a slot from the host-wide emulator pool (scripts/generative/emu_slots.py) for the whole run."""
    import emu_slots

    os.makedirs(work, exist_ok=True)
    with (
        emu_slots.take(),
        DelugeSession.launch(
            firmware=os.path.abspath(firmware),
            sd=os.path.abspath(card),
            boot_wait=boot_wait,
            env={"DELUGEMU_QEMU_BIN": QEMU},
            run_log=os.path.join(work, "delugemu.log"),
        ) as dz,
    ):
        yield dz


def highlighted_row(dz):
    """Which of a menu's three rows is highlighted (0 the top one), or None, read from the OLED bitmap: rows start at
    pixel row 19, 9 apart, and the highlighted one is mostly lit. delugemu can't read the OLED as text."""
    rows = dz.read_oled()
    lit = [
        y for y, r in enumerate(rows) if y > 18 and sum(1 for p in r if p) > len(r) // 2
    ]
    return None if not lit else (min(lit) - 19) // 9


def oled_png(rows, path, scale=4):
    """Writes OLED pixel rows (DelugeSession.read_oled()) as a PNG, each pixel scale x scale, white on black: a still
    of the screen alone, for a PR's screenshots."""
    height, width = len(rows), len(rows[0])
    lines = []
    for r in rows:
        line = bytes(0xFF if p else 0x00 for p in r for _ in range(scale))
        lines += [b"\x00" + line] * scale

    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))

    with open(path, "wb") as fh:
        fh.write(b"\x89PNG\r\n\x1a\n")
        fh.write(
            chunk(
                b"IHDR",
                struct.pack(">IIBBBBB", width * scale, height * scale, 8, 0, 0, 0, 0),
            )
        )
        fh.write(chunk(b"IDAT", zlib.compress(b"".join(lines), 9)))
        fh.write(chunk(b"IEND", b""))


class PanelVideo:
    def __init__(self, session, work_dir, pace=1.0):
        self.dz = session
        self.pace = pace
        self.dir = os.path.join(work_dir, "frames")
        shutil.rmtree(self.dir, ignore_errors=True)
        os.makedirs(self.dir)
        self.frames = []  # (path, t, oled): oled is the OLED's pixels as an int, one bit each
        self.events = []  # (t, cx, cy, r, caption); cx None = caption only
        self.turns = []  # (start, end) of each knob turn: its frames play in real time

    # -- capture ---------------------------------------------------------
    def grab(self):
        path = os.path.join(self.dir, f"f{len(self.frames):05d}.png")
        self.dz.screenshot(path)
        t = time.monotonic()
        bits = "".join("1" if px else "0" for row in self.dz.read_oled() for px in row)
        self.frames.append((path, t, int(bits, 2)))

    def idle(self, seconds):
        end = time.monotonic() + seconds
        self.grab()
        while time.monotonic() < end:
            self.grab()

    def hold_while(self, busy, timeout, interval=GRAB_INTERVAL):
        """Grabs a frame every `interval` s while busy(). Spaced grabs let the firmware run at nearly its own speed."""
        end = time.monotonic() + timeout
        self.grab()
        while busy() and time.monotonic() < end:
            time.sleep(interval)
            self.grab()

    def hold_until_still(self, quiet=1.5, timeout=60.0, interval=GRAB_INTERVAL):
        """Grabs every `interval` s until the OLED hasn't changed for `quiet` seconds (a progress screen has
        finished), or `timeout`. Returns True if it settled."""
        start = time.monotonic()
        last, changed = None, start
        while time.monotonic() - start < timeout:
            time.sleep(interval)
            self.grab()
            oled = self.dz.read_oled()
            if oled != last:
                last, changed = oled, time.monotonic()
            elif time.monotonic() - changed >= quiet:
                return True
        return False

    def _mark(self, name, caption):
        c = geometry.control(name)
        self.events.append((time.monotonic(), c["cx"], c["cy"], c["radius"], caption))

    # -- inputs ----------------------------------------------------------
    def press(self, name, caption=None, hold_ms=120):
        self._mark(name, caption or "Press " + _nice(name))
        self.dz.press(name, hold_ms)
        self.idle(SETTLE)

    def turn(self, name, delta, caption=None):
        """Turns a knob by `delta` detents, one at a time. No frames are grabbed while it turns: screendumps stall the
        emulator enough that the firmware misreads the encoder's edges, both ways. Detents still get lost (the first
        one after a menu opens, often): when the position matters, use turn_until()."""
        self._mark(name, caption or f"Turn {_nice(name)} {delta:+d}")
        step = 1 if delta > 0 else -1
        start = time.monotonic()
        for _ in range(abs(delta)):
            self._detent(name, step)
        self.grab()
        self.turns.append((start, time.monotonic()))

    def turn_until(self, name, step, done, caption=None, max_detents=20):
        """Turns one detent (`step`, +1 or -1) at a time until done() holds, e.g. until the OLED shows the menu item you
        want. Returns done(). The way to reach a menu position reliably."""
        self._mark(name, caption or f"Turn {_nice(name)}")
        start = time.monotonic()
        while not done() and max_detents:
            self._detent(name, step)
            self.grab()
            max_detents -= 1
        self.turns.append((start, time.monotonic()))
        return done()

    def _detent(self, name, step):
        index = ENCODERS.get(geometry.canonical(name))
        if index is None:
            self.dz.turn(name, step)
        else:
            self.dz.encoder(index, step)
        time.sleep(TURN_SETTLE)

    def press_until_changed(self, name, caption=None, tries=3, wait=2.5):
        """Presses, and presses again if the OLED hasn't changed within `wait` s (a press while a view zooms does
        nothing). Returns True once it changed."""
        for _ in range(tries):
            before = self.dz.read_oled()
            self.press(name, caption)
            end = time.monotonic() + wait
            while time.monotonic() < end:
                if self.dz.read_oled() != before:
                    return True
                time.sleep(0.2)
                self.grab()
        return False

    def pad(self, x, y, caption=None, hold_ms=120):
        px, py = geometry.pad_point(x, y)
        self.events.append((time.monotonic(), px, py, 40, caption or f"Pad {x},{y}"))
        self.dz.pad(x, y, hold_ms)
        self.idle(SETTLE)

    def caption(self, text, seconds=CAPTION_SECONDS):
        self.events.append((time.monotonic(), None, None, None, text))
        self.idle(seconds)

    # -- output ----------------------------------------------------------
    def _paced_durations(self):
        """Each frame's time in the video: its wall-clock time, plus holds so every screen and caption can be read.

        The OLED's frames fall into runs: a run ends where the OLED changes (more than SCREEN_STILL of its pixels) or
        an input happens. A run is held (its last frame lengthened) to SCREEN_SECONDS when it's the screen an input
        found (the last run before each input: where a turn stopped, before the press), or when it appeared by itself
        (a change of more than SCREEN_CHANGE, outside a turn) and stayed for two grabs or more (a popup). Frames during
        a turn, scrolling text and progress bars play in real time. Then each caption gets its reading time, from its
        input to the next, added to the last frame before the next input: a frame that shows the input's result."""
        n = len(self.frames)
        times = [t for _, t, _ in self.frames]
        durs = [max(times[i + 1] - times[i], 0.01) for i in range(n - 1)] + [
            END_SECONDS * self.pace
        ]
        oled = [o for _, _, o in self.frames]
        area = 128 * 48

        def changed(a, b):  # share of the OLED's pixels that differ
            return (oled[a] ^ oled[b]).bit_count() / area

        def in_turn(t):
            return any(start <= t <= end for start, end in self.turns)

        # The first frame of each input's span: inputs before the first frame, or with no frame of their own, merge
        events = sorted((te, cap) for te, _, _, _, cap in self.events)
        spans = []  # (first frame, caption): the latest caption reaching that frame
        e = 0
        for i, t in enumerate(times):
            cap = None
            while e < len(events) and events[e][0] <= t:
                cap = events[e][1]
                e += 1
            if cap is not None:
                spans.append((i, cap))
        span_starts = {i for i, _ in spans}

        # Runs of a still screen
        runs = []  # [first, last]
        for i in range(n):
            if i == 0 or i in span_starts or changed(i - 1, i) > SCREEN_STILL:
                runs.append([i, i])
            else:
                runs[-1][1] = i
        for k, (first, last) in enumerate(runs):
            ends_span = last + 1 == n or (last + 1) in span_starts
            appeared = (
                first > 0
                and first not in span_starts
                and changed(first - 1, first) > SCREEN_CHANGE
                and not in_turn(times[first])
                and last > first
            )
            if first == 0 or ends_span or appeared:
                have = sum(durs[first : last + 1])
                want = SCREEN_SECONDS * self.pace
                if have < want:
                    durs[last] += want - have

        # Captions: from the input to the next input
        for k, (first, cap) in enumerate(spans):
            last = spans[k + 1][0] - 1 if k + 1 < len(spans) else n - 1
            want = max(READ_BASE + READ_PER_CHAR * len(cap or ""), READ_MIN) * self.pace
            have = sum(durs[first : last + 1])
            if have < want:
                durs[last] += want - have
        return durs

    def render(self, out_path, width=WIDTH):
        if not self.frames:
            raise ValueError("no frames grabbed")
        font = ImageFont.truetype(FONT, 64)
        tmp = self.dir + "-out"
        shutil.rmtree(tmp, ignore_errors=True)
        os.makedirs(tmp)
        durations = self._paced_durations()
        concat = []
        for i, (path, t, _) in enumerate(self.frames):
            panel = Image.open(path).convert("RGB")
            im = Image.new("RGB", (panel.width, panel.height + BAR), (0, 0, 0))
            im.paste(panel, (0, 0))
            d = ImageDraw.Draw(im)
            text = None
            for te, cx, cy, r, cap in self.events:
                if te <= t <= te + RING_SECONDS and cx is not None:
                    R = r + 22
                    d.ellipse(
                        [cx - R, cy - R, cx + R, cy + R], outline=YELLOW, width=10
                    )
                if te <= t:
                    text = cap  # the latest caption: it stays until the next
            zoom = panel.crop(OLED_BOX)
            zoom = zoom.resize(
                (int(zoom.width * OLED_ZOOM), int(zoom.height * OLED_ZOOM)),
                Image.NEAREST,
            )
            zx = panel.width - zoom.width - 40
            im.paste(zoom, (zx, panel.height + 20))
            d.rectangle(
                [
                    zx - 4,
                    panel.height + 16,
                    zx + zoom.width + 4,
                    panel.height + 24 + zoom.height,
                ],
                outline=(90, 90, 90),
                width=3,
            )
            if text:
                d.text((40, panel.height + BAR // 2 - 36), text, font=font, fill=YELLOW)
            out = os.path.join(tmp, f"f{i:05d}.png")
            im.save(out)
            concat.append(f"file '{out}'\nduration {durations[i]:.3f}\n")
        concat.append(
            f"file '{os.path.join(tmp, f'f{len(self.frames) - 1:05d}.png')}'\n"
        )
        listfile = os.path.join(tmp, "list.txt")
        with open(listfile, "w") as fh:
            fh.write("".join(concat))
        os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
        subprocess.run(
            [
                "ffmpeg",
                "-loglevel",
                "error",
                "-y",
                "-f",
                "concat",
                "-safe",
                "0",
                "-i",
                listfile,
            ]
            + [
                "-vf",
                f"scale={width}:-2",
                "-r",
                "30",
                "-pix_fmt",
                "yuv420p",
                "-c:v",
                "libx264",
            ]
            + ["-movflags", "+faststart", out_path],
            check=True,
        )
        return out_path
