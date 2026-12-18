---
name: deluge-workflow-video
description: Record a video of a Deluge UI workflow in delugemu - the whole front panel as an MP4, each button, knob and pad ringed as it's used, a caption per step and an enlarged OLED. Use when a PR or ticket asks for workflow videos, or to show how a flow looks and is played on the device.
---

# Workflow videos in delugemu

`panel_video.py` (in this folder) drives a delugemu session and records it: QMP screendumps of the composited front
panel, timed so the video plays in real time. The emulator's skin never shows a press, so the recorder rings the
control each input touches and captions the step; under the panel it shows the OLED enlarged, since the real one is
unreadable at video size. Its docstring has the API.

## 1. Set up

- **Firmware**: any build delugemu boots (`build/Release/deluge.bin` after `./dbt build release`; in a worktree,
  `DBT_NO_SYNC=1 ./dbt ...`). Pass it as an absolute path.
- **Card**: your own copy of the factory image, cloned so it stays sparse:
  `cp -c ~/source/delugemu-sd/deluge_sd.img <work>/card.img`. The firmware writes to it; the original stays untouched.
  Put fixtures on it (samples, songs) with `scripts/generative/fat_image.py`, and read results back the same way.
- **Python with Pillow**: `~/.cache/deluge-workflow-video/venv/bin/python`. If it's missing:
  `python3 -m venv ~/.cache/deluge-workflow-video/venv && ~/.cache/deluge-workflow-video/venv/bin/pip install pillow`.
- delugemu itself: the `~/source/delugemu` checkout (pylib, run.sh) and the nightly bundle's QEMU, which `launch()`
  finds (override with `DELUGEMU_DIR` / `DELUGEMU_QEMU_BIN`). `launch()` takes a slot from the host-wide emulator pool
  (`scripts/generative/emu_slots.py`) and may wait for one: other agents' runs share it.

## 2. Write the scenario

A Python script per video, run with the venv's Python. Its shape:

```python
import sys
sys.path.insert(0, "<repo>/.claude/skills/deluge-workflow-video")
from panel_video import PanelVideo, launch

with launch(firmware=FW, card=CARD, work=WORK) as dz:
    vid = PanelVideo(dz, WORK)
    ...  # get to the starting state: inputs through `dz` directly are not recorded
    vid.caption("Convert an audio clip to mono")
    vid.press("SELECT_ENC", caption="Press SELECT: open the clip's menu")
    vid.turn("SELECT_ENC", 1, caption="Turn SELECT to ACTIONS")
    ...
    vid.hold_until_still(quiet=1.5)   # a progress screen: grab until the OLED stops changing
    vid.idle(1.5)                     # end on the result
    vid.render(OUT_MP4)
```

- **One workflow per video**, under about 40 s. Set up the starting state through `dz` before the first recorded
  input, so the video starts where the workflow does.
- **Captions in Deluge terms**: what the user does and why ("Turn SELECT to MIX L+R", "Press BACK: leave the menu"),
  not API calls. The defaults ("Press SELECT", "Turn SELECT +2") fit simple steps.
- Control names: `geometry.names()` in `~/source/delugemu/pylib/delugemu/geometry.py`. Encoders are turned with
  `turn()` (`SELECT_ENC`, the gold knobs, ...); a knob press is `press()` on the same name. Pads are `pad(x, y)`:
  x 0..15 the main grid, 16..17 the sidebar; y 0 the bottom row.
- For something long-running (a conversion, a save), `hold_until_still(quiet, timeout)` keeps grabbing until the
  OLED has stopped changing; `hold_while(busy, timeout)` takes your own check instead.
- delugemu can't read the OLED as text: `dz.read_oled()` is a bitmap (`dz.oled_text()` draws it as `#`/`.` art). In
  the script, check what can be checked (the OLED changed after an input, `dz.read_leds()`, the card afterwards); the
  screens themselves you check by looking, in step 3.

## 3. Check the video

The video is done when each step's screen is visible in it and is the screen the step should reach, and it ends on
the result. Check by looking: pull a frame per step and Read it. A wrong screen means the scenario drifted (an input
landed in the wrong menu): fix the scenario and record again.

```
ffmpeg -loglevel error -y -ss <seconds> -i OUT.mp4 -frames:v 1 frame.png
```

A blank panel means the firmware hadn't booted (raise `boot_wait`); a missing ring means an input happened outside the
recorder.

## 4. Publish

Attach each MP4 to the PR under a **Workflow videos** section, each after a line saying what it shows:
`gh pr edit <n> --body-file BODY --attach NAME.mp4` (a `![](NAME.mp4)` in BODY becomes the uploaded video player). A
video takes no alt text: `NAME.mp4#...` fails with "cannot set alt text on video". Keep the scenario scripts beside the other test material for the change, so a reviewer can rerun them.

## When the panel changes

`OLED_BOX` is the OLED's place on delugemu's skin, in skin pixels. If a new delugemu skin moves it, the enlarged OLED
shows the wrong area: find the window in a fresh `dz.screenshot()` and update the constant.
