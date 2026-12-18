"""Records a delugemu run as an MP4 of the whole front panel, with each input marked.

    import sys; sys.path.insert(0, "<repo>/.claude/skills/deluge-workflow-video")
    from panel_video import PanelVideo, launch

    with launch(firmware="/abs/build/Release/deluge.bin", card="/abs/work/card.img", work="/abs/work") as dz:
        vid = PanelVideo(dz, "/abs/work")           # frames go to work/frames
        vid.caption("Open the clip's sound menu")   # a caption with no control, held for CAPTION_SECONDS
        vid.press("SELECT_ENC")                     # press: ring + caption "Press SELECT"
        vid.turn("SELECT_ENC", 2)                   # turn a knob: "Turn SELECT +2"
        vid.pad(3, 4)                               # a main pad (x 0..15, sidebar 16..17; y 0 is the bottom row)
        vid.hold_until_still(quiet=1.5)             # keep grabbing until the OLED settles (a progress screen)
        vid.hold_while(lambda: busy(dz), 30.0)      # or while your own check says something still runs
        vid.idle(1.0)                               # let a result show
        vid.render("/abs/out/convert-audio-clip.mp4")

Frames are QMP screendumps of the composited panel (2256 x 1584), grabbed in the caller's thread between inputs (the
QMP socket is not shared across threads). Each frame keeps its wall-clock time, so the video plays in real time
whatever the grab rate (7 to 12 fps). render() draws a yellow ring on the control for RING_SECONDS after each input,
puts the caption and an enlarged copy of the OLED in a bar under the panel, scales to WIDTH and encodes H.264.

Needs Pillow (the Homebrew ffmpeg has no drawtext filter, so the overlay is drawn in Python) and ffmpeg on PATH.
"""

import contextlib
import os
import shutil
import subprocess
import sys
import time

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
CAPTION_SECONDS = 1.6
WIDTH = 1280
OLED_BOX = (1146, 266, 1452, 366)  # the OLED window on the skin (x0, y0, x1, y1)
OLED_ZOOM = 2.6
BAR = (
    int((OLED_BOX[3] - OLED_BOX[1]) * OLED_ZOOM) + 40
)  # under the panel: caption left, enlarged OLED right
FONT = "/System/Library/Fonts/Helvetica.ttc"
YELLOW = (255, 210, 0)
SETTLE = 0.5  # seconds of frames after each input, so its effect shows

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


class PanelVideo:
    def __init__(self, session, work_dir):
        self.dz = session
        self.dir = os.path.join(work_dir, "frames")
        shutil.rmtree(self.dir, ignore_errors=True)
        os.makedirs(self.dir)
        self.frames = []  # (path, t)
        self.events = []  # (t, cx, cy, r, caption); cx None = caption only

    # -- capture ---------------------------------------------------------
    def grab(self):
        path = os.path.join(self.dir, f"f{len(self.frames):05d}.png")
        self.dz.screenshot(path)
        self.frames.append((path, time.monotonic()))

    def idle(self, seconds):
        end = time.monotonic() + seconds
        self.grab()
        while time.monotonic() < end:
            self.grab()

    def hold_while(self, busy, timeout):
        end = time.monotonic() + timeout
        self.grab()
        while busy() and time.monotonic() < end:
            self.grab()

    def hold_until_still(self, quiet=1.5, timeout=60.0):
        """Grabs until the OLED hasn't changed for `quiet` seconds (a progress screen has finished), or `timeout`.
        Returns True if it settled."""
        start = time.monotonic()
        last, changed = None, start
        while time.monotonic() - start < timeout:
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
        self._mark(name, caption or f"Turn {_nice(name)} {delta:+d}")
        self.dz.turn(name, delta)
        self.idle(SETTLE)

    def pad(self, x, y, caption=None, hold_ms=120):
        px, py = geometry.pad_point(x, y)
        self.events.append((time.monotonic(), px, py, 40, caption or f"Pad {x},{y}"))
        self.dz.pad(x, y, hold_ms)
        self.idle(SETTLE)

    def caption(self, text, seconds=CAPTION_SECONDS):
        self.events.append((time.monotonic(), None, None, None, text))
        self.idle(seconds)

    # -- output ----------------------------------------------------------
    def render(self, out_path, width=WIDTH):
        if not self.frames:
            raise ValueError("no frames grabbed")
        font = ImageFont.truetype(FONT, 64)
        tmp = self.dir + "-out"
        shutil.rmtree(tmp, ignore_errors=True)
        os.makedirs(tmp)
        concat = []
        for i, (path, t) in enumerate(self.frames):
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
                if te <= t <= te + CAPTION_SECONDS:
                    text = cap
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
            dur = (self.frames[i + 1][1] - t) if i + 1 < len(self.frames) else 1.0
            concat.append(f"file '{out}'\nduration {max(dur, 0.01):.3f}\n")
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
