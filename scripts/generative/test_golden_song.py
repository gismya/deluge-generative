"""Unit tests for golden_song.py: python3 -m unittest discover -s scripts/generative -p 'test_*.py'"""

import os
import re
import unittest

import golden_song as g

REPO = g.REPO
CORE = os.path.join(REPO, "src", "deluge", "generative", "core")

HEADER = """# techno-acid's golden (spec 21.2): its default Recipe, seed 1, 16 bars from SHIFT+PLAY.
format 1
genre techno-acid version 2
recipe entropy 0: G minor, 125.00 BPM, swing 0, energy 25, density 25, complexity 25, motion 25
parts 0 DRUMS, 1 ACID, 2 DRONE, 3 FX
fingerprint 6efee21d65dc81f6, 1514111 events, 0 lost (60 pieces with random macros, scales, keys and seeds)

"""

RECIPE = """<?xml version="1.0" encoding="UTF-8"?>
<generativeRecipe genre="techno-acid" genreVersion="2" tempo="12500" swing="0" swingInterval="0" key="7"
\tscale="minor" seed="1">
\t<macros energy="1600" density="1600" complexity="1600" motion="1600" />
\t<part name="DRUMS" take="0" octave="0" />
\t<part name="ACID" take="0" octave="0" sound="SYNTHS/005 Sweet Mono Bass.XML" />
\t<part name="DRONE" take="0" octave="0" sound="SYNTHS/148 Warm 5th Pad.XML" />
\t<part name="FX" take="0" octave="0" />
</generativeRecipe>
"""


def golden(*lines):
    return (
        HEADER
        + "\n".join(g.event_line(t, owner, what) for t, owner, what in lines)
        + "\n"
    )


def note_data(*notes):
    """noteDataWithSplitProb for (position, length, velocity) notes: lift 64, probability 20, no iterance or fill."""
    return "0x" + "".join(f"{p:08X}{n:08X}{v:02X}4014000000" for p, n, v in notes)


def song(drums=(), acid=(), drone=()):
    """A Compose song's shape: DRUMS (a Kit: KICK, CLOSED HAT), ACID and DRONE synths; FX never sounds."""
    rows = lambda pairs, attr: "".join(
        f'<noteRow {attr}="{k}" noteDataWithSplitProb="{note_data(*v)}" />'
        for k, v in pairs
    )
    return f"""<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0">
<instruments>
<kit presetName="DRUMS" presetFolder="KITS"><soundSources><sound name="KICK" /><sound name="CLOSED HAT" />
</soundSources></kit>
<sound presetName="005 Sweet Mono Bass" presetFolder="SYNTHS" />
<sound presetName="148 Warm 5th Pad" presetFolder="SYNTHS" />
</instruments>
<sessionClips>
<instrumentClip instrumentPresetName="DRUMS" length="6144"><noteRows>{rows(drums, "drumIndex")}
<noteRow drumIndex="1" /></noteRows></instrumentClip>
<instrumentClip instrumentPresetName="005 Sweet Mono Bass" length="6144"><noteRows>{rows(acid, "y")}</noteRows>
</instrumentClip>
<instrumentClip instrumentPresetName="148 Warm 5th Pad" length="6144"><noteRows>{rows(drone, "y")}</noteRows>
</instrumentClip>
</sessionClips>
</song>
"""


# A golden's notes, and the same song: a Kick, an ornament hat, a muted Acid note Compose drops, an Acid note, and a
# Drone note still sounding at the golden's last tick (its stop's note-off), longer in the song.
GOLDEN = golden(
    (0, "DRUMS", "Kick on v88"),
    (0, "DRONE", "G3 on v88"),
    (6, "DRUMS", "Kick off"),
    (24, "DRUMS", "HatC on v70 ornament"),
    (30, "DRUMS", "HatC off"),
    (48, "ACID", "F2 on v84 muted"),
    (48, "ACID", "Brightness -16"),
    (64, "ACID", "F2 off"),
    (96, "ACID", "G1 on v100"),
    (108, "ACID", "G1 off"),
    (6000, "DRUMS", "Kick on v90"),
    (6006, "DRUMS", "Kick off"),
    (6132, "DRONE", "G3 off"),
)
SONG = song(drums=[(0, [(0, 6, 88), (6000, 6, 90), (6130, 6, 90)]), (1, [(24, 6, 70)])],
            acid=[(31, [(96, 12, 100)])], drone=[(55, [(0, 6144, 88)])])  # fmt: skip


class CoreTables(unittest.TestCase):
    """The module's copies of the core's grid and names match the C++ they mirror."""

    def constant(self, path, name):
        with open(path) as fh:
            return int(
                re.search(rf"constexpr int32_t {name} = (\d+);", fh.read()).group(1)
            )

    def strings(self, path, start):
        with open(path) as fh:
            text = fh.read()
        body = text[text.index(start) :]
        return tuple(re.findall(r'"([^"]*)"', body[: body.index("}")]))

    def test_the_grid(self):
        types = os.path.join(CORE, "types.h")
        self.assertEqual(g.TICKS_PER_STEP, self.constant(types, "kTicksPerStep"))
        self.assertEqual(g.STEPS_PER_BAR, self.constant(types, "kStepsPerBar"))
        self.assertEqual(g.MAX_LEAN, self.constant(types, "kMaxLean"))
        recipe = os.path.join(CORE, "recipe.h")
        self.assertEqual(
            g.MACRO_UNITS_PER_POINT, self.constant(recipe, "kMacroUnitsPerPoint")
        )

    def test_the_lane_names(self):
        self.assertEqual(
            g.SONG_LANES,
            self.strings(os.path.join(CORE, "lane_names.h"), "kNames[kNumLanes]"),
        )
        names = os.path.join(REPO, "tests", "spec", "generator", "render", "names.cpp")
        self.assertEqual(g.GOLDEN_LANES, self.strings(names, "kLaneNames[kNumLanes]"))
        self.assertEqual(g.PITCH_NAMES, self.strings(names, "kPitchNames[12]"))

    def test_midi_lane_notes(self):
        with open(os.path.join(CORE, "midi_routing.h")) as fh:
            text = fh.read()
        body = text[text.index("midiLaneNote(Lane") :]
        body = body[: body.index("case Lane::None:")]
        cases = dict(re.findall(r"case Lane::(\w+):\s*return (\d+);", body))
        lanes_cpp = {
            "Kick": "KICK",
            "Snare": "SNARE",
            "Clap": "CLAP",
            "Rim": "RIM",
            "ClosedHat": "CLOSED HAT",
            "OpenHat": "OPEN HAT",
            "Ride": "RIDE",
            "Crash": "CRASH",
            "Tom": "TOM",
            "Perc1": "PERC 1",
            "Perc2": "PERC 2",
            "Riser": "RISER",
            "Fall": "FALL",
            "Impact": "IMPACT",
            "Siren": "SIREN",
        }
        by_song_lane = {lanes_cpp[k]: int(v) for k, v in cases.items()}
        expected = tuple(by_song_lane[name] for name in g.SONG_LANES)
        self.assertEqual(g.MIDI_LANE_NOTES, expected)


class GoldenText(unittest.TestCase):
    def test_every_line_of_a_committed_golden_is_written_back_the_same(self):
        with open(g.golden_path("techno-acid")) as fh:
            lines = [line for line in fh.read().splitlines() if line.startswith(" ")]
        self.assertGreater(len(lines), 1000)
        for line in lines:
            tick, _, owner, what = g.EVENT_LINE.match(line).groups()
            self.assertEqual(g.event_line(int(tick), owner, what), line)

    def test_note_names(self):
        self.assertEqual(
            [g.note_name(p) for p in (31, 41, 0, 127)], ["G1", "F2", "C-1", "G9"]
        )

    def test_the_header_and_the_notes_paired_without_the_muted_one(self):
        parsed = g.Golden(GOLDEN)
        self.assertEqual(
            (parsed.genre, parsed.version, parsed.seed), ("techno-acid", 2, 1)
        )
        self.assertEqual(parsed.parts, ["DRUMS", "ACID", "DRONE", "FX"])
        self.assertEqual(parsed.last_tick, 6132)
        self.assertEqual(
            sorted(parsed.notes),
            [(0, 6, "DRUMS", "Kick", 88), (0, 6132, "DRONE", "G3", 88), (24, 6, "DRUMS", "HatC", 70),
             (96, 12, "ACID", "G1", 100), (6000, 6, "DRUMS", "Kick", 90)],
        )  # fmt: skip

    def test_a_note_off_ends_the_earliest_open_note_of_its_key(self):
        parsed = g.Golden(
            golden(
                (0, "ACID", "G1 on v1"),
                (12, "ACID", "G1 on v2"),
                (24, "ACID", "G1 off"),
            )
        )
        self.assertEqual(parsed.notes, [(0, 24, "ACID", "G1", 1)])

    def test_a_file_with_no_header_is_refused(self):
        with self.assertRaises(g.GoldenError):
            g.Golden("      0  1.1.1     DRUMS    Kick on v88\n")


class SongNotes(unittest.TestCase):
    def test_note_data_reads_each_note(self):
        self.assertEqual(
            g.read_note_data(note_data((0, 6, 88), (0x60, 0x18, 127))),
            [(0, 6, 88), (96, 24, 127)],
        )
        with self.assertRaises(g.GoldenError):
            g.read_note_data("0x00000000")

    def test_a_note_that_doesnt_play_as_compose_writes_it_is_refused(self):
        good = note_data((0, 6, 88))
        for name, tail in (
            ("lift", "3F14000000"),
            ("probability", "4013000000"),
            ("iterance", "4014000100"),
            ("fill", "4014000001"),
        ):
            with (
                self.subTest(name),
                self.assertRaisesRegex(g.GoldenError, "not Compose's"),
            ):
                g.read_note_data(good[: -len(tail)] + tail)
        # the second note's tail is checked too
        with self.assertRaisesRegex(g.GoldenError, "note at 96"):
            g.read_note_data(good + "00000060" + "00000006" + "58" + "4013000000")

    def test_rows_named_as_the_golden_names_them(self):
        sounds, _ = g.recipe_sounds(RECIPE)
        self.assertEqual(
            sounds, {"ACID": "005 Sweet Mono Bass", "DRONE": "148 Warm 5th Pad"}
        )
        notes = g.song_notes(SONG, ["DRUMS", "ACID", "DRONE", "FX"], sounds)
        self.assertIn((24, 6, "DRUMS", "HatC", 70), notes)
        self.assertIn((96, 12, "ACID", "G1", 100), notes)
        self.assertIn((0, 6144, "DRONE", "G3", 88), notes)

    def test_an_instrument_no_part_owns_is_refused(self):
        with self.assertRaisesRegex(g.GoldenError, "no part"):
            g.song_notes(
                SONG,
                ["DRUMS", "ACID", "DRONE", "FX"],
                {"ACID": "Other", "DRONE": "148 Warm 5th Pad"},
            )

    def _midi_song(
        self,
        drums_ch=9,
        acid_ch=1,
        acid_in_key=1,
        acid_midi_params="",
        drum_notes=None,
    ):
        notes_list = drum_notes if drum_notes is not None else g.MIDI_LANE_NOTES[:11]
        sources = "".join(
            f'<midiOutput channel="{drums_ch}" note="{n}" />' for n in notes_list
        )
        rows = lambda pairs, attr: "".join(
            f'<noteRow {attr}="{k}" noteDataWithSplitProb="{note_data(*v)}" />'
            for k, v in pairs
        )
        drums_rows = rows(
            [(0, [(0, 6, 88), (6000, 6, 90), (6130, 6, 90)]), (4, [(24, 6, 70)])],
            "drumIndex",
        )
        acid_rows = rows([(31, [(96, 12, 100)])], "y")
        drone_rows = rows([(55, [(0, 6144, 88)])], "y")
        return f"""<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0">
<instruments>
<kit presetName="DRUMS" presetFolder="KITS"><soundSources>{sources}</soundSources></kit>
<midi channel="{acid_ch}" suffix="-1" />
<sound presetName="148 Warm 5th Pad" presetFolder="SYNTHS" />
</instruments>
<sessionClips>
<instrumentClip instrumentPresetName="DRUMS" inKeyMode="0" length="6144"><noteRows>{drums_rows}</noteRows></instrumentClip>
<instrumentClip midiChannel="{acid_ch}" inKeyMode="{acid_in_key}" length="6144">{acid_midi_params}<noteRows>{acid_rows}</noteRows></instrumentClip>
<instrumentClip instrumentPresetName="148 Warm 5th Pad" inKeyMode="1" length="6144"><noteRows>{drone_rows}</noteRows></instrumentClip>
</sessionClips>
</song>
"""

    def test_midi_track_and_midi_kit_notes_match_golden(self):
        xml = self._midi_song()
        problems, song_lines, golden_lines = g.compare(
            GOLDEN, xml, RECIPE, midi_routes={"DRUMS": 10, "ACID": 2}
        )
        self.assertEqual(problems, [])
        self.assertEqual(song_lines, golden_lines)

    def test_midi_song_refuses_wrong_channel_note_scale_or_automation(self):
        sounds, _ = g.recipe_sounds(RECIPE)
        with self.assertRaisesRegex(g.GoldenError, "no part"):
            g.song_notes(
                self._midi_song(acid_ch=3),
                ["DRUMS", "ACID", "DRONE", "FX"],
                sounds,
                midi_routes={"DRUMS": 10, "ACID": 2},
            )
        with self.assertRaisesRegex(g.GoldenError, "MIDI Kit"):
            g.song_notes(
                self._midi_song(drums_ch=4),
                ["DRUMS", "ACID", "DRONE", "FX"],
                sounds,
                midi_routes={"DRUMS": 10, "ACID": 2},
            )
        with self.assertRaisesRegex(g.GoldenError, "MIDI Kit"):
            bad_notes = (35,) + g.MIDI_LANE_NOTES[1:11]
            g.song_notes(
                self._midi_song(drum_notes=bad_notes),
                ["DRUMS", "ACID", "DRONE", "FX"],
                sounds,
                midi_routes={"DRUMS": 10, "ACID": 2},
            )
        with self.assertRaisesRegex(g.GoldenError, "inKeyMode"):
            g.song_notes(
                self._midi_song(acid_in_key=0),
                ["DRUMS", "ACID", "DRONE", "FX"],
                sounds,
                midi_routes={"DRUMS": 10, "ACID": 2},
            )
        # Valid <midiParams> is allowed on pitched MIDI clips (#586) and checked by check_midi_clip_cc_automation.
        auto_val = "0x000000001000000000000000200000008000000C"
        with_cc = self._midi_song(
            acid_midi_params=(
                f"<midiParams><param><cc>74</cc><value>{auto_val}</value></param></midiParams>"
            )
        )
        self.assertEqual(
            g.check_midi_clip_cc_automation(with_cc, ui_channel=2),
            {"-1": [74]},
        )
        # Missing required automated CC fails.
        with self.assertRaisesRegex(g.GoldenError, "missing automated CC"):
            g.check_midi_clip_cc_automation(
                self._midi_song(
                    acid_midi_params="<midiParams><param><cc>74</cc><value>0x00000000</value></param></midiParams>"
                ),
                ui_channel=2,
            )
        # Unexpected CC outside allowed_ccs fails.
        with self.assertRaisesRegex(g.GoldenError, "unexpected CC 99"):
            g.check_midi_clip_cc_automation(
                self._midi_song(
                    acid_midi_params=(
                        f"<midiParams><param><cc>74</cc><value>{auto_val}</value></param>"
                        f"<param><cc>99</cc><value>{auto_val}</value></param></midiParams>"
                    )
                ),
                ui_channel=2,
            )
        # Malformed <midiParams> fails in song_notes() too.
        with self.assertRaisesRegex(g.GoldenError, "midiParams"):
            g.song_notes(
                self._midi_song(
                    acid_midi_params="<midiParams><param><cc>74</cc><value>bad</value></param></midiParams>"
                ),
                ["DRUMS", "ACID", "DRONE", "FX"],
                sounds,
                midi_routes={"DRUMS": 10, "ACID": 2},
            )

    def test_two_pitched_midi_parts_on_one_channel_stay_distinct(self):
        rows = lambda pairs: "".join(
            f'<noteRow y="{k}" noteDataWithSplitProb="{note_data(*v)}" />'
            for k, v in pairs
        )
        xml = f"""<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0">
<instruments>
<midi channel="0" suffix="-1" />
<midi channel="0" suffix="0" />
</instruments>
<sessionClips>
<instrumentClip midiChannel="0" inKeyMode="1" length="6144"><noteRows>{rows([(31, [(96, 12, 100)])])}</noteRows></instrumentClip>
<instrumentClip midiChannel="0" midiChannelSuffix="0" inKeyMode="1" length="6144"><noteRows>{rows([(55, [(0, 48, 88)])])}</noteRows></instrumentClip>
</sessionClips>
</song>
"""
        notes = g.song_notes(
            xml,
            ["DRUMS", "ACID", "DRONE", "FX"],
            {},
            midi_routes={"ACID": 1, "DRONE": 1},
        )
        self.assertEqual(
            notes,
            [(96, 12, "ACID", "G1", 100), (0, 48, "DRONE", "G3", 88)],
        )

    def test_unrouted_synth_sounds_skips_midi_and_kit_parts(self):
        xml = self._midi_song()
        self.assertEqual(
            g.unrouted_synth_sounds(
                xml, ["DRUMS", "ACID", "DRONE", "FX"], {"DRUMS": 10, "ACID": 2}
            ),
            {"DRONE": "148 Warm 5th Pad"},
        )
        # An unrouted Kit freed as silent leaves no <kit>: the next <sound> is still the synth part's, not the Kit's.
        freed = "\n".join(
            line
            for line in xml.splitlines()
            if not line.startswith(("<kit ", "<midi "))
        )
        self.assertEqual(
            g.unrouted_synth_sounds(freed, ["DRUMS", "DRONE"], {}),
            {"DRONE": "148 Warm 5th Pad"},
        )

    def test_check_midi_compose_song_passes_and_catches_missing_or_wrong_channel(self):
        xml = self._midi_song()
        inst = ' clipInstances="0x000000000000180000000000"'
        xml_with_inst = (
            xml.replace(
                '<kit presetName="DRUMS" presetFolder="KITS">',
                f'<kit presetName="DRUMS" presetFolder="KITS"{inst}>',
            )
            .replace(
                '<midi channel="1" suffix="-1" />',
                f'<midi channel="1" suffix="-1"{inst} />',
            )
            .replace(
                '<sound presetName="148 Warm 5th Pad" presetFolder="SYNTHS" />',
                f'<sound presetName="148 Warm 5th Pad" presetFolder="SYNTHS"{inst} />',
            )
        )
        count = g.check_midi_compose_song(
            xml_with_inst, GOLDEN, {"DRUMS": 10, "ACID": 2}
        )
        self.assertEqual(count, 5)
        # Missing MIDI part's notes fails.
        no_acid_notes = xml_with_inst.replace(
            f'<noteRow y="31" noteDataWithSplitProb="{note_data((96, 12, 100))}" />', ""
        )
        with self.assertRaisesRegex(g.GoldenError, "notes differ"):
            g.check_midi_compose_song(no_acid_notes, GOLDEN, {"DRUMS": 10, "ACID": 2})
        # MIDI track on wrong channel fails.
        wrong_ch = xml_with_inst.replace('channel="1"', 'channel="5"').replace(
            'midiChannel="1"', 'midiChannel="5"'
        )
        with self.assertRaisesRegex(g.GoldenError, "no part|missing"):
            g.check_midi_compose_song(wrong_ch, GOLDEN, {"DRUMS": 10, "ACID": 2})
        # Missing clipInstances on MIDI track fails.
        no_inst = xml_with_inst.replace(
            f'<midi channel="1" suffix="-1"{inst} />',
            '<midi channel="1" suffix="-1" />',
        )
        with self.assertRaisesRegex(g.GoldenError, "clipInstances"):
            g.check_midi_compose_song(no_inst, GOLDEN, {"DRUMS": 10, "ACID": 2})
        # Routed part saved as audio <sound> instead of <midi> fails.
        as_sound = xml_with_inst.replace(
            f'<midi channel="1" suffix="-1"{inst} />',
            f'<sound presetName="005 Sweet Mono Bass" presetFolder="SYNTHS"{inst} />',
        )
        with self.assertRaises(g.GoldenError):
            g.check_midi_compose_song(as_sound, GOLDEN, {"DRUMS": 10, "ACID": 2})

    def test_check_shared_channel_tracks_requires_distinct_tracks_clips_and_instances(
        self,
    ):
        inst = ' clipInstances="0x000000000000180000000000"'
        r1 = f'<noteRow y="31" noteDataWithSplitProb="{note_data((24, 12, 89))}" />'
        r2 = f'<noteRow y="67" noteDataWithSplitProb="{note_data((0, 12, 116))}" />'
        good = f"""<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0">
<instruments>
<midi channel="0" suffix="-1"{inst} />
<midi channel="0" suffix="0"{inst} />
</instruments>
<sessionClips>
<instrumentClip midiChannel="0" inKeyMode="1" length="6144"><noteRows>{r1}</noteRows></instrumentClip>
<instrumentClip midiChannel="0" midiChannelSuffix="0" inKeyMode="1" length="6144"><noteRows>{r2}</noteRows></instrumentClip>
</sessionClips>
</song>
"""
        tracks = g.check_shared_channel_tracks(good, ui_channel=1, expected_count=2)
        self.assertEqual(tracks, [("-1", 1, 1), ("0", 1, 1)])
        # Collapsed onto one track fails.
        one_track = good.replace(f'<midi channel="0" suffix="0"{inst} />', "")
        with self.assertRaisesRegex(g.GoldenError, "expected 2"):
            g.check_shared_channel_tracks(one_track, ui_channel=1, expected_count=2)
        # Missing clipInstances on second track fails.
        no_inst = good.replace(
            f'<midi channel="0" suffix="0"{inst} />', '<midi channel="0" suffix="0" />'
        )
        with self.assertRaisesRegex(g.GoldenError, "clipInstances"):
            g.check_shared_channel_tracks(no_inst, ui_channel=1, expected_count=2)

    def test_check_midi_capture_song_verifies_header_channel_and_cut_clips(self):
        two_inst = ' clipInstances="0x000000000000060000000000000006000000060000000001"'
        r1 = f'<noteRow y="31" noteDataWithSplitProb="{note_data((0, 12, 100))}" />'
        r2 = f'<noteRow y="33" noteDataWithSplitProb="{note_data((0, 12, 100))}" />'
        good = f"""<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0">
<instruments>
<midi channel="1" suffix="-1"{two_inst} />
</instruments>
<sessionClips>
<instrumentClip midiChannel="1" inKeyMode="1" length="1536"><noteRows>{r1}</noteRows></instrumentClip>
<instrumentClip midiChannel="1" inKeyMode="0" length="1536"><noteRows>{r2}</noteRows></instrumentClip>
</sessionClips>
</song>
"""
        clips, instances, notes = g.check_midi_capture_song(
            good, ui_channel=2, min_clips=2, forbidden_channels=(5,)
        )
        self.assertEqual((clips, instances, notes), (2, 2, 2))
        # Wrong channel (e.g. post-leave routing instead of header's) fails.
        with self.assertRaisesRegex(g.GoldenError, "expected 1 <midi>"):
            g.check_midi_capture_song(good, ui_channel=5, min_clips=2)
        with self.assertRaisesRegex(g.GoldenError, "forbidden"):
            g.check_midi_capture_song(
                good, ui_channel=2, min_clips=2, forbidden_channels=(2,)
            )
        # Empty second cut clip fails.
        empty_second = good.replace(r2, "")
        with self.assertRaisesRegex(g.GoldenError, "at least 2 cut clips with notes"):
            g.check_midi_capture_song(empty_second, ui_channel=2, min_clips=2)
        # MIDI Kit route check passes when present and fails if missing or audio.
        sources = "".join(
            f'<midiOutput channel="9" note="{n}" />' for n in g.MIDI_LANE_NOTES[:11]
        )
        kit_inst = ' clipInstances="0x0000000000000c0000000000"'
        kick = f'<noteRow drumIndex="0" noteDataWithSplitProb="{note_data((0, 12, 100))}" />'
        kit_clip = f'<instrumentClip instrumentPresetName="DRUMS" inKeyMode="0" length="1536"><noteRows>{kick}</noteRows></instrumentClip>\n'
        with_kit = good.replace(
            "<instruments>\n",
            f'<instruments>\n<kit presetName="DRUMS" presetFolder="KITS"{kit_inst}><soundSources>{sources}</soundSources></kit>\n',
        ).replace("<sessionClips>\n", "<sessionClips>\n" + kit_clip)
        self.assertEqual(
            g.check_midi_capture_song(
                with_kit,
                ui_channel=2,
                min_clips=2,
                forbidden_channels=(6,),
                midi_kit_routes={"DRUMS": 10},
            ),
            (2, 2, 2),
        )
        # The Kit's clip must be there, with notes, out of key mode.
        with self.assertRaisesRegex(g.GoldenError, "no clip with notes"):
            g.check_midi_capture_song(
                with_kit.replace(kit_clip, ""),
                ui_channel=2,
                min_clips=2,
                midi_kit_routes={"DRUMS": 10},
            )
        with self.assertRaisesRegex(g.GoldenError, "inKeyMode"):
            g.check_midi_capture_song(
                with_kit.replace(
                    'instrumentPresetName="DRUMS" inKeyMode="0"',
                    'instrumentPresetName="DRUMS" inKeyMode="1"',
                ),
                ui_channel=2,
                min_clips=2,
                midi_kit_routes={"DRUMS": 10},
            )
        with self.assertRaisesRegex(g.GoldenError, "missing MIDI Kit"):
            g.check_midi_capture_song(
                good, ui_channel=2, min_clips=2, midi_kit_routes={"DRUMS": 10}
            )
        audio_kit = with_kit.replace(
            f"<soundSources>{sources}</soundSources>",
            '<soundSources><sound name="KICK" /></soundSources>',
        )
        with self.assertRaisesRegex(g.GoldenError, "MIDI Kit"):
            g.check_midi_capture_song(
                audio_kit, ui_channel=2, min_clips=2, midi_kit_routes={"DRUMS": 10}
            )
        # Only one clip / instance fails.
        one_inst = ' clipInstances="0x000000000000060000000000"'
        uncut = good.replace(two_inst, one_inst).replace(
            f'<instrumentClip midiChannel="1" inKeyMode="0" length="1536"><noteRows>{r2}</noteRows></instrumentClip>',
            "",
        )
        with self.assertRaisesRegex(g.GoldenError, "at least 2"):
            g.check_midi_capture_song(uncut, ui_channel=2, min_clips=2)


class Compare(unittest.TestCase):
    def test_the_same_notes_pass(self):
        problems, song, expected = g.compare(GOLDEN, SONG, RECIPE)
        self.assertEqual(problems, [])
        self.assertEqual(song, expected)
        # the note too close to the golden's end to be compared is left out; the Drone is cut at the last tick
        self.assertNotIn(g.event_line(6130, "DRUMS", "Kick on v90"), song)
        self.assertIn(g.event_line(6132, "DRONE", "G3 off"), song)

    def test_a_changed_velocity_length_or_pitch_differs(self):
        for changed in (
            song(drums=[(0, [(0, 6, 89), (6000, 6, 90)]), (1, [(24, 6, 70)])], acid=[(31, [(96, 12, 100)])],
                 drone=[(55, [(0, 6144, 88)])]),
            song(drums=[(0, [(0, 6, 88), (6000, 6, 90)]), (1, [(24, 6, 70)])], acid=[(31, [(96, 13, 100)])],
                 drone=[(55, [(0, 6144, 88)])]),
            song(drums=[(0, [(0, 6, 88), (6000, 6, 90)]), (1, [(24, 6, 70)])], acid=[(32, [(96, 12, 100)])],
                 drone=[(55, [(0, 6144, 88)])]),
        ):  # fmt: skip
            _, song_lines, golden_lines = g.compare(GOLDEN, changed, RECIPE)
            self.assertNotEqual(song_lines, golden_lines)

    def test_a_missing_note_differs(self):
        changed = song(drums=[(0, [(0, 6, 88), (6000, 6, 90)])], acid=[(31, [(96, 12, 100)])],
                       drone=[(55, [(0, 6144, 88)])])  # fmt: skip
        _, song_lines, golden_lines = g.compare(GOLDEN, changed, RECIPE)
        self.assertNotEqual(song_lines, golden_lines)

    def test_a_recipe_file_off_the_golden_case_is_named(self):
        changed = RECIPE.replace('seed="1"', 'seed="2"').replace(
            'energy="1600"', 'energy="1664"'
        )
        changed = changed.replace('name="ACID" take="0"', 'name="ACID" take="3"')
        problems, _, _ = g.compare(GOLDEN, SONG, changed)
        self.assertEqual(len(problems), 3)
        self.assertTrue(problems[0].startswith("seed='2'"))


class CaptureSongSummary(unittest.TestCase):
    def captured(self, drums=(), acid=(), instances=True, dup_kit=False):
        inst = ' clipInstances="0x000000000000180000000000"' if instances else ""
        extra_kit = (
            f'<kit presetName="DRUMS" presetFolder="KITS"{inst}></kit>'
            if dup_kit
            else ""
        )
        rows = lambda pairs, attr: "".join(
            f'<noteRow {attr}="{k}" noteDataWithSplitProb="{note_data(*v)}" />'
            for k, v in pairs
        )
        return f"""<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0">
<instruments>
<kit presetName="DRUMS" presetFolder="KITS"{inst}><soundSources><sound name="KICK" /></soundSources></kit>
{extra_kit}
<sound presetName="005 Sweet Mono Bass" presetFolder="SYNTHS"{inst} />
</instruments>
<sessionClips>
<instrumentClip instrumentPresetName="DRUMS" length="6144"><noteRows>{rows(drums, "drumIndex")}</noteRows></instrumentClip>
<instrumentClip instrumentPresetName="005 Sweet Mono Bass" length="6144"><noteRows>{rows(acid, "y")}</noteRows></instrumentClip>
</sessionClips>
</song>
"""

    def test_counts_tracks_instances_and_notes_in_a_captured_song(self):
        xml = self.captured(
            drums=[(0, [(0, 6, 88), (24, 6, 90)])], acid=[(31, [(96, 12, 100)])]
        )
        self.assertEqual(g.capture_song_summary(xml), (2, 2, 3))

    def test_refuses_a_song_with_no_notes_or_no_instances(self):
        with self.assertRaisesRegex(g.GoldenError, "no notes"):
            g.capture_song_summary(self.captured())
        with self.assertRaisesRegex(g.GoldenError, "no clipInstances"):
            g.capture_song_summary(
                self.captured(drums=[(0, [(0, 6, 88)])], instances=False)
            )

    def test_refuses_duplicate_instrument_names(self):
        with self.assertRaisesRegex(g.GoldenError, "duplicate"):
            g.capture_song_summary(
                self.captured(drums=[(0, [(0, 6, 88)])], dup_kit=True)
            )

    def test_refuses_corrupt_note_data(self):
        xml = self.captured(drums=[(0, [(0, 6, 88)])]).replace(
            "4014000000", "4013000000"
        )
        with self.assertRaisesRegex(g.GoldenError, "not Compose's"):
            g.capture_song_summary(xml)

    def test_allows_two_midi_tracks_with_distinct_suffixes_and_refuses_duplicates(self):
        inst = ' clipInstances="0x000000000000180000000000"'
        row = f'<noteRow y="36" noteDataWithSplitProb="{note_data((0, 12, 100))}" />'
        distinct = f"""<?xml version="1.0" encoding="UTF-8"?>
<song firmwareVersion="c1.3.0">
<instruments>
<midi channel="0" suffix="-1"{inst} />
<midi channel="0" suffix="0"{inst} />
</instruments>
<sessionClips>
<instrumentClip midiChannel="0" inKeyMode="1" length="6144"><noteRows>{row}</noteRows></instrumentClip>
<instrumentClip midiChannel="0" midiChannelSuffix="0" inKeyMode="1" length="6144"><noteRows>{row}</noteRows></instrumentClip>
</sessionClips>
</song>
"""
        self.assertEqual(g.capture_song_summary(distinct), (2, 2, 2))
        duplicate = distinct.replace('suffix="0"', 'suffix="-1"')
        with self.assertRaisesRegex(g.GoldenError, "duplicate"):
            g.capture_song_summary(duplicate)


if __name__ == "__main__":
    unittest.main()
