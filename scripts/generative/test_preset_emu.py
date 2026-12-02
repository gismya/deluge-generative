"""Tests for preset_emu.py's lines and its audio measure, without an emulator.

The emulator run itself is preset_emu.py, which check_all.py runs (ICOUNT_CHECKS).

    python3 scripts/generative/test_preset_emu.py
"""

import math
import os
import struct
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gen_emu
import preset_emu

RATE = gen_emu.RATE


def tone(seconds, amplitude):
    """S32LE stereo: a 220 Hz sine at `amplitude` of full scale."""
    frames = int(seconds * RATE)
    out = bytearray()
    for i in range(frames):
        v = int(amplitude * (2**31 - 1) * math.sin(2 * math.pi * 220 * i / RATE))
        out += struct.pack("<ii", v, v)
    return bytes(out)


class NoteLines(unittest.TestCase):
    def test_a_note_is_quiet_then_on_then_off_with_its_waits(self):
        self.assertEqual(
            preset_emu.note_lines(
                0x9F, 0x8F, 0x3C, held_ms=1000, quiet_ms=500, release_ms=1500
            ),
            ["wait 500", "midi 9f 3c 64", "wait 1000", "midi 8f 3c 40", "wait 1500"],
        )

    def test_the_bytes_are_two_hex_digits_as_the_test_port_reads_them(self):
        lines = preset_emu.note_lines(0x90, 0x80, 0x05)
        self.assertIn("midi 90 05 64", lines)
        self.assertIn("midi 80 05 40", lines)

    def test_the_refused_lines_are_notes_loads_or_stamps_the_port_must_not_take(self):
        for line in preset_emu.REFUSED:
            with self.subTest(line=line):
                self.assertTrue(line.startswith(("midi", "load ", "report sample")))


def silence_then_tone(frames_before, seconds, amplitude):
    """S32LE stereo: `frames_before` frames of dither-level noise (+-256, as the firmware's output), then tone()."""
    quiet = b"".join(
        struct.pack("<ii", v, v)
        for v in ((-256, 0)[i % 2] for i in range(frames_before))
    )
    return quiet + tone(seconds, amplitude)


class SampleClock(unittest.TestCase):
    def test_a_wait_is_44_1_samples_a_ms_rounded_as_the_firmware_does(self):
        self.assertEqual(preset_emu.wait_samples(1000), 44100)
        self.assertEqual(preset_emu.wait_samples(37), 1632)  # 1631.7
        self.assertEqual(preset_emu.wait_samples(1), 44)  # 44.1
        self.assertEqual(preset_emu.wait_samples(5), 221)  # 220.5 rounds up
        self.assertEqual(preset_emu.wait_samples(0), 0)

    def test_the_clock_script_stamps_the_sample_each_note_is_due_on(self):
        lines = preset_emu.clock_lines(0x9F, 0x8F, 0x3C)
        # each note on goes in right after a "report sample", with no wait between: same window start
        for i, line in enumerate(lines):
            if line.startswith("midi 9f"):
                self.assertEqual(lines[i - 1], "report sample")
        self.assertEqual(lines[0], f"wait {preset_emu.LEAD_IN_MS}")

    def test_the_expected_stamp_gaps_add_up_the_waits_between_them(self):
        lines = [
            "wait 200",
            "report sample",
            "wait 1000",
            "report sample",
            "wait 37",
            "wait 3",
            "report sample",
        ]
        self.assertEqual(preset_emu.stamp_gaps(lines), [44100, 1632 + 132])

    def test_stamps_are_read_from_the_events_in_order(self):
        events = [
            "5.4755: sample_timer sample=230386",
            "5.5000: preset_loaded type=synth ms=1 path=X",
            "6.6945: sample_timer sample=4294967295",
        ]
        self.assertEqual(preset_emu.stamps(events), [230386, 4294967295])

    def test_stamp_differences_wrap_with_the_32_bit_timer(self):
        self.assertEqual(preset_emu.differences([4294967000, 100]), [396])

    def test_an_onset_is_the_first_loud_frame_after_a_quiet_stretch(self):
        audio = silence_then_tone(5000, 0.2, 0.5) + silence_then_tone(6000, 0.2, 0.5)
        tone_frames = int(0.2 * RATE)
        # a 220 Hz sine starts at 0: its first frame over the threshold is the second
        self.assertEqual(
            preset_emu.onsets(audio), [5001, 5000 + tone_frames + 6000 + 1]
        )

    def test_dither_alone_has_no_onset(self):
        self.assertEqual(preset_emu.onsets(silence_then_tone(20000, 0.0, 0.0)), [])


class Rms(unittest.TestCase):
    def test_a_sine_measures_its_amplitude_over_root_two(self):
        audio = tone(1.0, 0.5)
        self.assertAlmostEqual(
            preset_emu.rms(audio, 0.1, 0.9), 0.5 / math.sqrt(2), places=3
        )

    def test_the_window_picks_its_part_of_the_audio(self):
        audio = tone(0.5, 0.0) + tone(0.5, 0.5)
        self.assertLess(preset_emu.rms(audio, 0.05, 0.45), gen_emu.SILENCE_RMS)
        self.assertGreater(preset_emu.rms(audio, 0.55, 0.95), preset_emu.LOUD_RMS)

    def test_a_window_past_the_audio_is_silent(self):
        self.assertEqual(preset_emu.rms(tone(0.1, 0.5), 1.0, 2.0), 0.0)


if __name__ == "__main__":
    unittest.main()
