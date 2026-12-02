"""Seams S6 and S8 in delugemu (spec §21.3, gismya/deluge-engine#5 and #79): a preset loaded and played over the test
port, and notes on the audio sample clock.

    python3 scripts/generative/preset_emu.py [--elf ELF] [--out DIR] [--kit PATH [--drum NOTE]]

Boots the test-port build (build-testport/, built first unless --elf) under icount, as gen_emu.py capture does, on a
clone of the factory card with two pack/ synths (PRESETS) put on it, and sends seam S6's lines: "hold midi_setup", then
"load synth PATH", then one note as timed "midi" lines on MIDI follow's channel A (channel 16: hold midi_setup).
It checks:
  - the lines the test port must refuse are refused (a parse error, nothing queued): bad "midi" bytes, a "load" with
    no path;
  - the load sends preset_loaded, and a kit that isn't on the card preset_load_failed why=missing;
  - the audio: silent in the second before the note, sounding while it is held;
  - seam S8: "report sample" sends sample_timer, with and without "hold sample_clock". Under the hold, CLOCK_PRESET's
    two notes and their waits (clock_lines()) stamp exactly the samples their waits add up to (stamp_gaps()), no line
    is late, the notes' onsets in the audio are their stamps apart (within ONSET_SLACK), and a line that comes in after
    its wait has ended sends sample_late.
--kit PATH also loads that kit, a file on the card (a factory kit: it is never committed), and checks one of its
drums (--drum, a MIDI note, default 36) sounds. Prints a PASS or FAIL line per check, then "N checks, M failed", and
exits 1 on a failure. Under icount the waits are the firmware's own virtual time, so the run repeats exactly; one
boot takes about a minute of wall time.

The Engine's Parity driver (deluge-engine E5) sends the same lines to the same build: load_and_play() is its
Reference step.
"""

# covers: src/deluge/io/midi/test_port.cpp src/deluge/io/midi/test_port.h src/deluge/processing/engines/audio_engine.cpp

import argparse
import itertools
import math
import os
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import deluge_probe
import fat_image
import gen_emu
import test_port_emu

REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
PRESET = "SYNTHS/GENERATIVE/GEN Sine Sub.XML"  # a pack/ synth, no samples: its sound is the oscillator alone
# Seam S8's notes: a pack/ synth that starts at full level on its first sample and dies away within 0.6 s, so each
# note's onset is one frame
CLOCK_PRESET = "SYNTHS/GENERATIVE/GEN Psy Bass.XML"
PRESETS = (PRESET, CLOCK_PRESET)
NOTE = 0x3C  # C3 on the Deluge's display
FOLLOW_ON, FOLLOW_OFF = (
    0x9F,
    0x8F,
)  # MIDI follow's channel A under "hold midi_setup": channel 16
VELOCITY = 100
QUIET_MS = 1000  # before the note: no sound
HELD_MS = 1000
RELEASE_MS = 1500
LOAD_LIMIT_S = (
    30  # virtual seconds a load may take before the check gives up on its event
)
STEP_MS = 20  # virtual time between looks for an event
EDGE_S = 0.2  # left out at each end of a window: the event's step, and the audio's lag behind the virtual clock
LOUD_RMS = 10 * gen_emu.SILENCE_RMS  # a held note this loud at least
LEAD_IN_MS = 200  # under the sample clock: the lines that follow it come in meanwhile, so none is late
CLOCK_HELD_MS = 100
CLOCK_GAP_MS = 1000  # from one note on to the next
CLOCK_ODD_MS = 37  # a wait that isn't a whole number of samples (1631.7): rounded as the firmware rounds it
SAMPLE_LIMIT = 2**32  # AudioEngine::audioSampleTimer wraps
ONSET_LEVEL = 16 * 256  # S32: 16 times the firmware's dither
ONSET_QUIET = 2000  # frames under ONSET_LEVEL before an onset
# How far apart two notes' onsets may be from their stamps' distance, in samples. In delugemu's capture, and in the
# Engine's audio, onsets land within a range of 24 samples (in steps of 4) around where their stamps put them, with
# the sample clock or without, so that spread is the render's or the capture's, not the queue's (gismya/deluge-engine#79).
# Without the clock, each 1 s gap here comes out about 90 samples long.
ONSET_SLACK = 32

# Lines the test port must refuse with a parse error: nothing queued, nothing played.
REFUSED = (
    "midi f0",  # sysex start: no sysex over this line
    "midi f7",
    "midi 9f 3c",  # a note on takes two data bytes
    "midi 9f 3c 64 00",
    "midi 9f 3c 80",  # a data byte with its top bit set
    "midi 3c 64",  # no status byte
    "midi 9f 3c 1g",
    "midi 9f 3c 064",  # a byte is one or two hex digits
    "midi",
    "load synth",
    "load kit   ",
    "report sample now",  # seam S8: "report sample" takes no argument
    "report samples",
)


def card_with_preset(master, card):
    """Clones the factory card `master` to `card` and puts PRESETS on the clone, from pack/."""
    gen_emu.clone_card(master, card)
    with fat_image.FatImage(card) as image:
        for preset in PRESETS:
            with open(os.path.join(REPO, "pack", *preset.split("/")), "rb") as fh:
                image.write_file(preset, fh.read())


def inject(emu, line):
    """Queues one line under icount: the VM runs in fixed steps until its reply (gen_emu.send_recipe())."""
    gen_emu.send_recipe(emu, [line])


def refused(emu, line):
    """Whether the test port refuses `line` with a parse error."""
    try:
        emu.port.inject_stepped(
            line,
            lambda: emu.wait(gen_emu.LINK_STEP_MS),
            gen_emu.REPLY_LIMIT_MS // gen_emu.LINK_STEP_MS,
        )
    except deluge_probe.InjectRejected as error:
        return error.status == deluge_probe.PARSE_ERROR
    return False


def wait_event(emu, prefix, seen, limit_s=LOAD_LIMIT_S):
    """The first event after the first `seen` that starts with `prefix`, without its timestamp: the VM runs in STEP_MS
    steps until one arrives. None after `limit_s` of virtual time."""
    end = emu.t + limit_s * gen_emu.SEC
    while True:
        emu.port.pump(0.01)
        for line in emu.port.events[seen:]:
            text = line.partition(": ")[2]
            if text.startswith(prefix):
                return text
        seen = len(emu.port.events)
        if emu.t >= end:
            gen_emu.log(f"no {prefix} event in {limit_s} s of virtual time")
            return None
        emu.wait(STEP_MS)


def load(emu, kind, path):
    """Sends "load KIND PATH" and returns its preset_loaded or preset_load_failed event, or None."""
    seen = len(
        emu.port.events
    )  # a short load sends its event before the inject's reply is read
    inject(emu, f"load {kind} {path}")
    return wait_event(emu, "preset_load", seen)


def note_lines(
    on, off, note, held_ms=HELD_MS, quiet_ms=QUIET_MS, release_ms=RELEASE_MS
):
    """One note as test-port lines: `quiet_ms` of nothing, the note on for `held_ms`, then `release_ms` after its off."""
    return [
        f"wait {quiet_ms}",
        f"midi {on:02x} {note:02x} {VELOCITY:02x}",
        f"wait {held_ms}",
        f"midi {off:02x} {note:02x} 40",
        f"wait {release_ms}",
    ]


def wait_samples(ms):
    """A "wait <ms>" under the sample clock, in samples: ms * 44.1, rounded half up (startSampleWait())."""
    return (ms * (gen_emu.RATE // 100) + 5) // 10


def clock_lines(on, off, note):
    """Seam S8's script, for "hold sample_clock": a lead-in, then two notes CLOCK_GAP_MS apart, each straight after a
    "report sample" (the same window start: the stamp is the sample the note is due on), then an odd wait and a last
    stamp, then the second note's release."""
    note_on = f"midi {on:02x} {note:02x} {VELOCITY:02x}"
    note_off = f"midi {off:02x} {note:02x} 40"
    return [
        f"wait {LEAD_IN_MS}",
        "report sample",
        note_on,
        f"wait {CLOCK_HELD_MS}",
        note_off,
        f"wait {CLOCK_GAP_MS - CLOCK_HELD_MS}",
        "report sample",
        note_on,
        f"wait {CLOCK_HELD_MS}",
        note_off,
        f"wait {CLOCK_ODD_MS}",
        "report sample",
        f"wait {RELEASE_MS}",
    ]


def stamp_gaps(lines):
    """The samples between one "report sample" in `lines` and the next under the sample clock: their waits'
    wait_samples(), added up."""
    gaps, run = [], None
    for line in lines:
        if line == "report sample":
            if run is not None:
                gaps.append(run)
            run = 0
        elif line.startswith("wait ") and run is not None:
            run += wait_samples(int(line.split()[1]))
    return gaps


def stamps(events):
    """The samples of the sample_timer events in `events` (timestamped lines), in order."""
    out = []
    for line in events:
        text = line.partition(": ")[2]
        if text.startswith("sample_timer sample="):
            out.append(int(text.split("=", 1)[1]))
    return out


def differences(samples):
    """The distance from each sample timer reading to the next, across the timer's wrap."""
    return [(b - a) % SAMPLE_LIMIT for a, b in itertools.pairwise(samples)]


def onsets(pcm, level=ONSET_LEVEL, quiet=ONSET_QUIET):
    """The frames of S32LE stereo audio where the left channel first goes over `level` after `quiet` frames under it."""
    left = struct.unpack(f"<{len(pcm) // 4}i", pcm)[0::2]
    found, under = [], 0
    for i, v in enumerate(left):
        if abs(v) > level:
            if under >= quiet:
                found.append(i)
            under = 0
        else:
            under += 1
    return found


def rms(pcm, start_s, end_s):
    """The left channel's RMS between `start_s` and `end_s` of S32LE stereo audio, of full scale."""
    a = int(start_s * gen_emu.RATE) * gen_emu.FRAME
    b = int(end_s * gen_emu.RATE) * gen_emu.FRAME
    chunk = pcm[a:b]
    left = struct.unpack(f"<{len(chunk) // 4}i", chunk)[0::2]
    if not left:
        return 0.0
    return math.sqrt(sum(v * v for v in left) / len(left)) / 2**31


def load_and_play(emu, kind, path, lines):
    """Loads the preset (load()), then queues `lines` (the notes, with their waits) and runs until they have played.
    Returns (the load's event, the audio from just before the first line went in). The lines are queued at once, one
    reply step apart: the firmware times them by its own waits."""
    event = load(emu, kind, path)
    if event is None or not event.startswith("preset_loaded "):
        return event, b""
    start = emu.dump_size()
    for line in lines:
        inject(emu, line)
    played_ms = sum(int(line.split()[1]) for line in lines if line.startswith("wait "))
    emu.wait(played_ms)
    gen_emu.run_for_audio(
        emu, start, played_ms / 1000
    )  # the audio lags the virtual clock a little
    return event, emu.audio(start, played_ms / 1000)


def sample_clock_checks(emu, check, wav=None):
    """Seam S8: "report sample" without the hold, then CLOCK_PRESET's notes under "hold sample_clock" (clock_lines()),
    then a line that comes in late. Leaves the hold off."""
    seen = len(emu.port.events)
    inject(emu, "report sample")  # the buttons task takes it
    event = wait_event(emu, "sample_timer sample=", seen, 1)
    check("report sample", event is not None, event or "no sample_timer event")

    event = load(emu, "synth", CLOCK_PRESET)
    if event is None or not event.startswith("preset_loaded type=synth "):
        check("load the clock's synth", False, event or "no preset_load event")
        return
    inject(emu, "hold sample_clock")
    lines = clock_lines(FOLLOW_ON, FOLLOW_OFF, NOTE)
    seen = len(emu.port.events)
    start = emu.dump_size()
    for line in lines:
        inject(emu, line)
    played_ms = sum(int(line.split()[1]) for line in lines if line.startswith("wait "))
    emu.wait(played_ms)
    gen_emu.run_for_audio(emu, start, played_ms / 1000)
    pcm = emu.audio(start, played_ms / 1000)
    emu.port.pump(0.01)
    events = emu.port.events[seen:]
    got = differences(stamps(events))
    want = stamp_gaps(lines)
    check("stamps on the sample clock", got == want, f"gaps {got}, want {want}")
    late = [line for line in events if "sample_late" in line]
    check("no line late", not late, "; ".join(late))
    found = onsets(pcm)
    check(
        "the notes' onsets are their stamps apart",
        len(found) == 2
        and bool(got)
        and abs(found[1] - found[0] - got[0]) <= ONSET_SLACK,
        f"onsets {found}, stamps {got[:1]} apart",
    )
    if wav:
        gen_emu.write_wav(wav, pcm)

    # A line that comes in after the wait before it has ended runs at once, and says so. The hold line again starts a
    # new script: the buttons task takes it, so the "wait 20" after it isn't late for the release wait above.
    inject(emu, "hold sample_clock")
    seen = len(emu.port.events)
    inject(emu, "wait 20")
    emu.wait(200)
    inject(emu, "report sample")
    late = wait_event(emu, "sample_late ", seen, 1)
    stamp = wait_event(emu, "sample_timer ", seen, 1)
    fields = dict(f.split("=", 1) for f in (late or "").split()[1:])
    ok = (
        late is not None
        and stamp is not None
        and 0
        < (int(fields["at"]) - int(fields["due"])) % SAMPLE_LIMIT
        < SAMPLE_LIMIT // 2
        and stamp == f"sample_timer sample={fields['at']}"
    )
    check("a late line says so", ok, f"{late}; {stamp}")
    inject(emu, "release sample_clock")


def run(args, elf):
    results = []

    def check(name, ok, detail=""):
        results.append(ok)
        gen_emu.log(
            f"{'PASS' if ok else 'FAIL'} {name}" + (f": {detail}" if detail else "")
        )

    os.makedirs(args.out, exist_ok=True)
    card = os.path.join(args.out, "preset-card.img")
    card_with_preset(args.card, card)
    try:
        emu = gen_emu.boot(args, elf, args.out, "preset", card=card, test_port=True)
        try:
            inject(emu, "hold midi_setup")
            for line in REFUSED:
                check(f"refused {line!r}", refused(emu, line))

            event, pcm = load_and_play(
                emu, "synth", PRESET, note_lines(FOLLOW_ON, FOLLOW_OFF, NOTE)
            )
            loaded = event is not None and event.startswith("preset_loaded type=synth ")
            check(
                "load synth",
                loaded and event.endswith(" path=" + PRESET),
                event or "no preset_load event",
            )
            if loaded:
                quiet = rms(pcm, EDGE_S, QUIET_MS / 1000 - EDGE_S)
                held = rms(
                    pcm, QUIET_MS / 1000 + EDGE_S, (QUIET_MS + HELD_MS) / 1000 - EDGE_S
                )
                check(
                    "silent before the note",
                    quiet < gen_emu.SILENCE_RMS,
                    f"rms {quiet:.2e}",
                )
                check("the held note sounds", held >= LOUD_RMS, f"rms {held:.2e}")
                if args.wav:
                    gen_emu.write_wav(os.path.join(args.out, "preset-synth.wav"), pcm)

            event = load(emu, "kit", "KITS/NO SUCH KIT.XML")
            check(
                "a missing kit",
                event
                == "preset_load_failed type=kit why=missing path=KITS/NO SUCH KIT.XML",
                event or "no preset_load event",
            )

            if args.kit:
                event, pcm = load_and_play(
                    emu, "kit", args.kit, note_lines(FOLLOW_ON, FOLLOW_OFF, args.drum)
                )
                check(
                    "load kit",
                    bool(event) and event.startswith("preset_loaded type=kit "),
                    event or "no event",
                )
                if pcm:
                    quiet = rms(pcm, EDGE_S, QUIET_MS / 1000 - EDGE_S)
                    hit = rms(pcm, QUIET_MS / 1000, (QUIET_MS + HELD_MS) / 1000)
                    check(
                        "silent before the drum",
                        quiet < gen_emu.SILENCE_RMS,
                        f"rms {quiet:.2e}",
                    )
                    check("the drum sounds", hit >= LOUD_RMS, f"rms {hit:.2e}")
            sample_clock_checks(
                emu,
                check,
                os.path.join(args.out, "preset-clock.wav") if args.wav else None,
            )
            inject(emu, "release midi_setup")
        finally:
            emu.close()
    finally:
        for attempt in range(1, test_port_emu.BOOT_TRIES + 1):
            dump = os.path.join(args.out, gen_emu.boot_name("preset", attempt) + ".s32")
            if os.path.exists(dump):
                os.remove(dump)
        if os.path.exists(card):
            os.remove(card)
    failed = results.count(False)
    gen_emu.log(f"{len(results)} checks, {failed} failed")
    return 1 if failed else 0


def parser():
    p = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    p.add_argument(
        "--elf",
        help="this test-port firmware (ENABLE_SYSEX_TEST) instead of building build-testport/",
    )
    p.add_argument(
        "--out",
        default=os.path.join(REPO, "build", "preset_emu"),
        help="scratch folder: card, logs",
    )
    p.add_argument(
        "--kit", help="also load this kit, a path on the card, and play a drum"
    )
    p.add_argument(
        "--drum", type=lambda s: int(s, 0), default=36, help="--kit's note (default 36)"
    )
    p.add_argument(
        "--wav",
        action="store_true",
        help="keep the synth's audio as preset-synth.wav, and the sample clock's as preset-clock.wav, in --out",
    )
    p.add_argument(
        "--card",
        default=test_port_emu.SD_MASTER,
        help="the factory card image (never written)",
    )
    p.add_argument("--delugemu", default=test_port_emu.DELUGEMU)
    p.add_argument("--qemu", default=gen_emu.QEMU)
    return p


def main():
    args = parser().parse_args()
    args.out = os.path.abspath(args.out)  # run.sh runs in the delugemu checkout
    elf = args.elf or test_port_emu.build_testport()
    sys.exit(run(args, elf))


if __name__ == "__main__":
    main()
