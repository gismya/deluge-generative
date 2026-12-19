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
- **Python 3.10+ with Pillow**: `~/.cache/deluge-workflow-video/venv/bin/python`. If it's missing (macOS's `/usr/bin/python3` is 3.9: use Homebrew's):
  `python3 -m venv ~/.cache/deluge-workflow-video/venv && ~/.cache/deluge-workflow-video/venv/bin/pip install pillow`.
- delugemu itself: the `~/source/delugemu` checkout (pylib, run.sh) and the nightly bundle's QEMU, which `launch()`
  finds (override with `DELUGEMU_DIR` / `DELUGEMU_QEMU_BIN`). `launch()` takes a slot from the host-wide emulator pool
  (`scripts/generative/emu_slots.py`) and may wait for one: other agents' runs share it.

## 2. Write the scenario

A Python script per video, run with the venv's Python. Its shape:

```python
import sys
sys.path.insert(0, "<repo>/.claude/skills/deluge-workflow-video")
from panel_video import PanelVideo, highlighted_row, launch, oled_png

with launch(firmware=FW, card=CARD, work=WORK) as dz:
    vid = PanelVideo(dz, WORK)
    ...  # get to the starting state: inputs through `dz` directly are not recorded
    vid.caption("Convert an audio clip to mono")
    vid.press_until_changed("SELECT_ENC", caption="Press SELECT: open the clip's menu")
    vid.turn_until("SELECT_ENC", 1, lambda: highlighted_row(dz) == 0, caption="Turn SELECT to ACTIONS")
    oled_png(dz.read_oled(), SHOTS + "/actions.png")   # a still of the screen for the PR
    ...
    vid.hold_until_still(quiet=1.5)   # a progress screen: grab until the OLED stops changing
    vid.idle(1.5)                     # end on the result
    vid.render(OUT_MP4)
```

- **One workflow per video**, under about a minute. Set up the starting state through `dz` before the first recorded
  input, so the video starts where the workflow does.
- **Pacing is render()'s job.** It holds the screen each input finds (where a turn stopped, before the press) and each
  screen that appears by itself (a popup) for 2 s, and each caption for its reading time (a caption stays until the
  next one); a turn's frames play in real time. So text can be read even where the run was quick. Don't pad the scenario with `idle()` for
  reading; for a slower video overall, `PanelVideo(dz, WORK, pace=1.5)`.
- **Captions in Deluge terms**: what the user does and why ("Turn SELECT to MIX L+R", "Press BACK: leave the menu"),
  not API calls. The defaults ("Press SELECT", "Turn SELECT +2") fit simple steps.
- **Navigate by what the OLED shows, not by counting.** The emulator loses encoder detents (the first one after a
  menu opens, often) and drops a press that lands while a view zooms. `turn_until(name, step, done)` turns one detent
  at a time until `done()` holds; `press_until_changed(name)` presses again until the OLED changes;
  `highlighted_row(dz)` says which of a menu's three rows is highlighted. Compare `dz.read_oled()` bitmaps you saved
  earlier to recognise a screen. Once a menu's list scrolls, the cursor stays on the middle row, so a row number
  only tells you where you are near the top of a list: past that, compare the highlighted row's pixels with a
  bitmap of the item you want.
- Control names: `geometry.names()` in `~/source/delugemu/pylib/delugemu/geometry.py`. Encoders are turned with
  `turn()` / `turn_until()` (`SELECT_ENC`, `X_ENC`, `Y_ENC`, `TEMPO_ENC`, the gold knobs `MOD_ENCODER_0/1`); a knob
  press is `press()` on the same name. Pads are `pad(x, y)`: x 0..15 the main grid, 16..17 the sidebar; y 0 the
  bottom row.
- For something long-running (a conversion, a save), `hold_until_still(quiet, timeout)` keeps grabbing until the
  OLED has stopped changing; `hold_while(busy, timeout)` takes your own check instead. Both grab only every 0.4 s, and
  allow for the run being slower than without a recorder.
- delugemu can't read the OLED as text: `dz.read_oled()` is a bitmap (`dz.oled_text()` draws it as `#`/`.` art). In
  the script, check what can be checked (the OLED changed after an input, `dz.read_leds()`, the card afterwards); the
  screens themselves you check by looking, in step 3.

## Emulator traps

Each one cost a scenario a run:

- **A screendump stalls the emulator.** That is why `turn()` grabs no frames while a knob turns (the firmware misreads
  the encoder's edges otherwise) and the holds grab every 0.4 s. Everything runs slower while recording: give long
  waits room.
- **A scrolling name never settles.** A view whose OLED scrolls text (a long preset name on the home screen) keeps
  changing, so `hold_until_still()` runs to its timeout there: use `idle()` or `hold_while()`.
- **QMP takes one client at a time.** While a scenario holds the session, nothing else can connect to it.
- **The factory card has no `SONGS` folder.** Create it (with `fat_image.py`) before a scenario saves a song.
- **A song file the firmware can't load freezes it** (an upstream audio clip without `<params>`: E410). Start a
  hand-written song from one the firmware saved.
- **`oled_png()` takes `read_oled()`'s pixel rows.** `deluge_probe.oled_png()` in `scripts/generative/` takes the test
  port's byte layout instead; they don't mix.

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
