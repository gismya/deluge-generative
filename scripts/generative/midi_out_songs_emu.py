"""MIDI out Compose & Capture song XML verification in delugemu (#583, spec §10.8, §15.3, §15.4, §17.2).

    python3 scripts/generative/midi_out_songs_emu.py [--elf ELF] [--out DIR] [--build]

Boots the test-port firmware once on the Generative pack card overlay (fixtures/generative_pack), runs the MIDI-out
Compose (and Capture) probe script(s), keeps the card clone long enough to read back every saved song XML, and checks:
  - SONGS/MIDICOMP.XML (Acid techno golden case, Drums ch 10 + Bass ch 2): MIDI track + MIDI Kit of fixed GM notes,
    inKeyMode=1 on pitched MIDI, <midiParams> CC automation on the MIDI track, clipInstances present, and notes
    matching techno-acid's golden.
  - SONGS/MIDISHRD.XML (Melodic techno golden case, Bass ch 1 + Lead ch 1): two distinct <midi> tracks on channel 1
    with different suffixes, each with its own clip and clipInstances, and notes matching techno-melodic's golden.
  - SONGS/GEN ACID TECHNO 0000001 LIVE.XML (Capture with Drums ch 10 + Bass ch 2 in header, key change cutting Bass's
    clip, live routing changed to Drums OFF + Bass ch 6 before leave): header routes preserved (ch 10 Kit + ch 2 MIDI
    track, nothing on ch 6), >= 2 cut clips + clipInstances on the MIDI track, and the header's CC 74 automation, not
    the live CC 71 set before leave.

Picked by check_all.py through its # covers: lines (like preset_emu.py). Prints PASS/FAIL lines and ends with
"N checks, M failed".
"""

# covers: src/deluge/generative/core/midi_routing.*
# covers: src/deluge/generative/core/steering_log.*
# covers: src/deluge/generative/core/lane_names.h
# covers: src/deluge/generative/core/genres/techno.cpp
# covers: src/deluge/generative/compose/
# covers: src/deluge/generative/firmware/midi_routing.*
# covers: src/deluge/generative/firmware/perform_song.*
# covers: src/deluge/generative/firmware/compose_job.cpp
# covers: src/deluge/generative/firmware/compose_song.*
# covers: src/deluge/generative/firmware/capture_job.*
# covers: src/deluge/generative/firmware/sound_controls.cpp
# covers: src/deluge/generative/perform/sound_mapping.*
# covers: src/deluge/generative/firmware/log_header.*
# covers: src/deluge/generative/firmware/settings_tracker.*
# covers: scripts/generative/compose_midi_out.txt
# covers: scripts/generative/perform_capture_midi_out.txt
# covers: scripts/generative/golden_song.py

import argparse
import os
import sys
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import fat_image
import golden_song
import test_port_emu

REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
PACK_OVERLAY = os.path.join(HERE, "fixtures", "generative_pack")
COMPOSE_SCRIPT = os.path.join(HERE, "compose_midi_out.txt")
CAPTURE_SCRIPT = os.path.join(HERE, "perform_capture_midi_out.txt")

MIDICOMP_SONG = "SONGS/MIDICOMP.XML"
MIDICOMP_GENRE = "techno-acid"
MIDICOMP_ROUTES = {"DRUMS": 10, "ACID": 2}

MIDISHRD_SONG = "SONGS/MIDISHRD.XML"
MIDISHRD_GENRE = "techno-melodic"
MIDISHRD_ROUTES = {"BASS": 1, "ARP": 1}

CAPTURE_SONG = "SONGS/GEN ACID TECHNO 0000001 LIVE.XML"
CAPTURE_MIDI_CHANNEL = 2
CAPTURE_FORBIDDEN_CHANNELS = (6,)
CAPTURE_KIT_ROUTES = {"DRUMS": 10}
CAPTURE_HEADER_CCS = golden_song.DEFAULT_MIDI_CCS
CAPTURE_REQUIRED_CCS = (74,)
CAPTURE_FORBIDDEN_CCS = (71,)


def log(msg):
    print("[midi-out-songs] " + msg, flush=True)


def verify_compose_songs(fat, check):
    """Checks MIDICOMP.XML and MIDISHRD.XML on `fat` against their harness goldens and MIDI track invariants."""
    with open(golden_song.golden_path(MIDICOMP_GENRE)) as fh:
        acid_golden = fh.read()
    with open(golden_song.golden_path(MIDISHRD_GENRE)) as fh:
        melodic_golden = fh.read()

    try:
        comp_xml = fat.read_file(MIDICOMP_SONG).decode()
        matched = golden_song.check_midi_compose_song(
            comp_xml, acid_golden, MIDICOMP_ROUTES
        )
        ccs = golden_song.check_midi_clip_cc_automation(comp_xml, ui_channel=2)
        check(
            f"{MIDICOMP_SONG}: MIDI track + MIDI Kit match {MIDICOMP_GENRE} golden ({matched} notes, CCs {ccs})",
            True,
        )
    except (OSError, KeyError, ET.ParseError, golden_song.GoldenError) as exc:
        check(f"{MIDICOMP_SONG}: {exc}", False)

    try:
        shrd_xml = fat.read_file(MIDISHRD_SONG).decode()
        tracks = golden_song.check_shared_channel_tracks(
            shrd_xml, ui_channel=1, expected_count=2
        )
        check(
            f"{MIDISHRD_SONG}: 2 distinct MIDI tracks on ch 1 ({tracks})",
            True,
        )
        matched = golden_song.check_midi_compose_song(
            shrd_xml, melodic_golden, MIDISHRD_ROUTES
        )
        ccs = golden_song.check_midi_clip_cc_automation(shrd_xml, ui_channel=1)
        check(
            f"{MIDISHRD_SONG}: shared-channel MIDI tracks match {MIDISHRD_GENRE} golden ({matched} notes, CCs {ccs})",
            True,
        )
    except (OSError, KeyError, ET.ParseError, golden_song.GoldenError) as exc:
        check(f"{MIDISHRD_SONG}: {exc}", False)


def verify_capture_song(fat, check):
    """Checks the saved Capture song XML on `fat`: header's MIDI routes preserved and cut clips stay on the MIDI track."""
    try:
        cap_xml = fat.read_file(CAPTURE_SONG).decode()
        clips, instances, notes = golden_song.check_midi_capture_song(
            cap_xml,
            ui_channel=CAPTURE_MIDI_CHANNEL,
            min_clips=2,
            forbidden_channels=CAPTURE_FORBIDDEN_CHANNELS,
            midi_kit_routes=CAPTURE_KIT_ROUTES,
        )
        ccs = golden_song.check_midi_clip_cc_automation(
            cap_xml,
            ui_channel=CAPTURE_MIDI_CHANNEL,
            required_ccs=CAPTURE_REQUIRED_CCS,
            allowed_ccs=CAPTURE_HEADER_CCS,
        )
        for bad_cc in CAPTURE_FORBIDDEN_CCS:
            for suffix, found in ccs.items():
                if bad_cc in found:
                    raise golden_song.GoldenError(
                        f"MIDI track ch {CAPTURE_MIDI_CHANNEL} suffix {suffix} used live CC {bad_cc} instead of header CCs"
                    )
        check(
            f"{CAPTURE_SONG}: header routes (ch {CAPTURE_MIDI_CHANNEL} + Drums ch 10) & header CCs kept "
            f"(no live CC {CAPTURE_FORBIDDEN_CCS[0]}), "
            f"{clips} cut clips / {instances} instances ({notes} notes, CCs {ccs}) on MIDI track",
            True,
        )
    except (OSError, KeyError, ET.ParseError, golden_song.GoldenError) as exc:
        check(f"{CAPTURE_SONG}: {exc}", False)


def verify_card(card_path, check):
    """Opens `card_path` and validates every saved MIDI song XML."""
    with fat_image.FatImage(card_path) as fat:
        verify_compose_songs(fat, check)
        verify_capture_song(fat, check)


def run(args):
    elf = args.elf or test_port_emu.TESTPORT_ELF
    if args.build:
        elf = test_port_emu.build_testport() if not args.elf else elf
    if not os.path.exists(elf):
        sys.exit(f"{elf} doesn't exist: run with --build, or pass --elf")
    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    scripts = [COMPOSE_SCRIPT, CAPTURE_SCRIPT]

    failed = total = 0

    def check(name, ok):
        nonlocal failed, total
        failed += 0 if ok else 1
        total += 1
        log("{} {}".format("PASS" if ok else "FAIL", name))

    emu_run = test_port_emu.EmuRun(
        elf,
        out,
        args.delugemu,
        args.qemu,
        args.card,
        keep_card=True,
        tag="midi-out-songs",
        card_overlay=PACK_OVERLAY,
    )
    try:
        with emu_run as emu:
            results = test_port_emu.run_scripts(
                emu,
                scripts,
                out=lambda line: None if ": PASS " in line else log(line),
            )
        all_scripts_ok = True
        for script_path, s_failed, s_total, error, _ in results:
            ok = not s_failed and not error
            all_scripts_ok = all_scripts_ok and ok
            name = os.path.basename(script_path)
            check(
                f"{name}: {s_total} expects, {s_failed} failed"
                + (f" ({error})" if error else ""),
                ok,
            )
        if all_scripts_ok:
            verify_card(emu_run.card, check)
    except (RuntimeError, ValueError, OSError) as exc:
        check(f"midi_out_songs_emu ran ({exc})", False)
    finally:
        if not args.keep_card and os.path.exists(emu_run.card):
            os.unlink(emu_run.card)

    log(f"{total} checks, {failed} failed")
    return 1 if failed else 0


def main(argv=None):
    p = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    p.add_argument("--elf", help="test-port firmware ELF")
    p.add_argument(
        "--out",
        default=os.path.join(REPO, "build", "midi_out_songs_emu"),
        help="scratch directory for card clone and logs",
    )
    p.add_argument("--build", action="store_true", help="(re)build build-testport/")
    p.add_argument("--card", default=test_port_emu.SD_MASTER)
    p.add_argument("--delugemu", default=test_port_emu.DELUGEMU)
    p.add_argument("--qemu", default=test_port_emu.QEMU)
    p.add_argument("--keep-card", action="store_true")
    return run(p.parse_args(argv))


if __name__ == "__main__":
    sys.exit(main())
