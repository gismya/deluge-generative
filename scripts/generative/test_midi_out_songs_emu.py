"""Unit tests for midi_out_songs_emu.py (no emulator needed).

python3 scripts/generative/test_midi_out_songs_emu.py
"""

import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import golden_song
import midi_out_songs_emu as mod


def _note_data(*notes):
    return "0x" + "".join(f"{p:08X}{n:08X}{v:02X}4014000000" for p, n, v in notes)


def _compose_xml_from_golden(golden_text, midi_routes, synth_presets):
    """Synthesizes a minimal valid Compose song XML matching `golden_text` for unit testing verify_compose_songs()."""
    gold = golden_song.Golden(golden_text)
    inst_tag = ' clipInstances="0x000000000000180000000000"'
    instruments = []
    clips = []
    notes_by_part = {p: [] for p in gold.parts}
    for n in gold.notes:
        notes_by_part[n[2]].append(n)
    suffix_by_ch = {}
    for part in gold.parts:
        pnotes = notes_by_part[part]
        if not pnotes:
            continue
        is_kit = part in ("DRUMS", "FX")
        if part in midi_routes:
            stock_ch = midi_routes[part] - 1
            if is_kit:
                is_fx = part == "FX"
                lane_notes = (
                    golden_song.MIDI_LANE_NOTES[golden_song.NUM_DRUM_LANES :]
                    if is_fx
                    else golden_song.MIDI_LANE_NOTES[: golden_song.NUM_DRUM_LANES]
                )
                lane_names = (
                    golden_song.GOLDEN_LANES[golden_song.NUM_DRUM_LANES :]
                    if is_fx
                    else golden_song.GOLDEN_LANES[: golden_song.NUM_DRUM_LANES]
                )
                sources = "".join(
                    f'<midiOutput channel="{stock_ch}" note="{n}" />'
                    for n in lane_notes
                )
                instruments.append(
                    f'<kit presetName="{part}" presetFolder="KITS"{inst_tag}>'
                    f"<soundSources>{sources}</soundSources></kit>"
                )
                by_row = {}
                for tick, length, _, key, vel in pnotes:
                    by_row.setdefault(lane_names.index(key), []).append(
                        (tick, length, vel)
                    )
                rows = "".join(
                    f'<noteRow drumIndex="{idx}" noteDataWithSplitProb="{_note_data(*vals)}" />'
                    for idx, vals in sorted(by_row.items())
                )
                clips.append(
                    f'<instrumentClip instrumentPresetName="{part}" inKeyMode="0" length="{gold.last_tick}">'
                    f"<noteRows>{rows}</noteRows></instrumentClip>"
                )
            else:
                suffix = suffix_by_ch.get(stock_ch, -1)
                suffix_by_ch[stock_ch] = suffix + 1
                instruments.append(
                    f'<midi channel="{stock_ch}" suffix="{suffix}"{inst_tag} />'
                )
                by_pitch = {}
                for tick, length, _, key, vel in pnotes:
                    pitch = _note_to_midi(key)
                    by_pitch.setdefault(pitch, []).append((tick, length, vel))
                rows = "".join(
                    f'<noteRow y="{y}" noteDataWithSplitProb="{_note_data(*vals)}" />'
                    for y, vals in sorted(by_pitch.items())
                )
                suf_attr = "" if suffix == -1 else f' midiChannelSuffix="{suffix}"'
                midi_params = (
                    "<midiParams><param><cc>74</cc>"
                    "<value>0x000000001000000000000000200000008000000C</value>"
                    "</param></midiParams>"
                )
                clips.append(
                    f'<instrumentClip midiChannel="{stock_ch}"{suf_attr} inKeyMode="1" length="{gold.last_tick}">'
                    f"{midi_params}<noteRows>{rows}</noteRows></instrumentClip>"
                )
        elif is_kit:
            is_fx = part == "FX"
            song_lanes = (
                golden_song.SONG_LANES[golden_song.NUM_DRUM_LANES :]
                if is_fx
                else golden_song.SONG_LANES[: golden_song.NUM_DRUM_LANES]
            )
            gold_lanes = (
                golden_song.GOLDEN_LANES[golden_song.NUM_DRUM_LANES :]
                if is_fx
                else golden_song.GOLDEN_LANES[: golden_song.NUM_DRUM_LANES]
            )
            sources = "".join(f'<sound name="{name}" />' for name in song_lanes)
            instruments.append(
                f'<kit presetName="{part}" presetFolder="KITS"{inst_tag}>'
                f"<soundSources>{sources}</soundSources></kit>"
            )
            by_row = {}
            for tick, length, _, key, vel in pnotes:
                by_row.setdefault(gold_lanes.index(key), []).append((tick, length, vel))
            rows = "".join(
                f'<noteRow drumIndex="{idx}" noteDataWithSplitProb="{_note_data(*vals)}" />'
                for idx, vals in sorted(by_row.items())
            )
            clips.append(
                f'<instrumentClip instrumentPresetName="{part}" inKeyMode="0" length="{gold.last_tick}">'
                f"<noteRows>{rows}</noteRows></instrumentClip>"
            )
        else:
            preset = synth_presets[part]
            instruments.append(
                f'<sound presetName="{preset}" presetFolder="SYNTHS"{inst_tag} />'
            )
            by_pitch = {}
            for tick, length, _, key, vel in pnotes:
                pitch = _note_to_midi(key)
                by_pitch.setdefault(pitch, []).append((tick, length, vel))
            rows = "".join(
                f'<noteRow y="{y}" noteDataWithSplitProb="{_note_data(*vals)}" />'
                for y, vals in sorted(by_pitch.items())
            )
            clips.append(
                f'<instrumentClip instrumentPresetName="{preset}" inKeyMode="1" length="{gold.last_tick}">'
                f"<noteRows>{rows}</noteRows></instrumentClip>"
            )
    return (
        '<?xml version="1.0" encoding="UTF-8"?>\n<song firmwareVersion="c1.3.0">\n'
        f"<instruments>{''.join(instruments)}</instruments>\n"
        f"<sessionClips>{''.join(clips)}</sessionClips>\n</song>\n"
    )


def _note_to_midi(name):
    for i, pitch_name in enumerate(golden_song.PITCH_NAMES):
        if name.startswith(pitch_name) and (
            len(pitch_name) == 2 or not name.startswith(pitch_name + "#")
        ):
            octave = int(name[len(pitch_name) :])
            return (octave + 1) * 12 + i
    raise ValueError(f"bad note name: {name}")


class FakeFat:
    def __init__(self, files):
        self.files = files

    def read_file(self, path):
        if path not in self.files:
            raise FileNotFoundError(path)
        return self.files[path].encode()


class VerifyComposeSongs(unittest.TestCase):
    def setUp(self):
        with open(golden_song.golden_path(mod.MIDICOMP_GENRE)) as fh:
            acid_text = fh.read()
        with open(golden_song.golden_path(mod.MIDISHRD_GENRE)) as fh:
            melodic_text = fh.read()
        self.acid_xml = _compose_xml_from_golden(
            acid_text, mod.MIDICOMP_ROUTES, {"DRONE": "GEN Acid Drone"}
        )
        self.melodic_xml = _compose_xml_from_golden(
            melodic_text, mod.MIDISHRD_ROUTES, {"PAD": "GEN Melodic Pad"}
        )

    def test_valid_compose_songs_pass_all_checks(self):
        results = []
        mod.verify_compose_songs(
            FakeFat(
                {
                    mod.MIDICOMP_SONG: self.acid_xml,
                    mod.MIDISHRD_SONG: self.melodic_xml,
                }
            ),
            lambda name, ok: results.append((name, ok)),
        )
        self.assertEqual(len(results), 3)
        self.assertTrue(all(ok for _, ok in results), results)

    def test_wrong_channel_on_midi_part_fails(self):
        bad_acid = self.acid_xml.replace('channel="1"', 'channel="7"').replace(
            'midiChannel="1"', 'midiChannel="7"'
        )
        results = []
        mod.verify_compose_songs(
            FakeFat({mod.MIDICOMP_SONG: bad_acid, mod.MIDISHRD_SONG: self.melodic_xml}),
            lambda name, ok: results.append((name, ok)),
        )
        self.assertFalse(results[0][1])
        self.assertTrue(results[1][1])
        self.assertTrue(results[2][1])

    def test_missing_shared_channel_track_fails(self):
        bad_shrd = self.melodic_xml.replace('suffix="0"', 'suffix="-1"')
        results = []
        mod.verify_compose_songs(
            FakeFat({mod.MIDICOMP_SONG: self.acid_xml, mod.MIDISHRD_SONG: bad_shrd}),
            lambda name, ok: results.append((name, ok)),
        )
        self.assertTrue(results[0][1])
        self.assertFalse(results[1][1])

    def test_script_referenced_by_module_exists(self):
        self.assertTrue(os.path.isfile(mod.COMPOSE_SCRIPT))
        self.assertTrue(os.path.isfile(mod.CAPTURE_SCRIPT))
        self.assertTrue(os.path.isdir(mod.PACK_OVERLAY))

    def test_verify_capture_song_passes_and_catches_wrong_route(self):
        sources = "".join(
            f'<midiOutput channel="9" note="{n}" />'
            for n in golden_song.MIDI_LANE_NOTES[: golden_song.NUM_DRUM_LANES]
        )
        kit_inst = ' clipInstances="0x0000000000000c0000000000"'
        two_inst = ' clipInstances="0x000000000000060000000000000006000000060000000001"'
        r1 = f'<noteRow y="36" noteDataWithSplitProb="{_note_data((0, 12, 100))}" />'
        r2 = f'<noteRow y="38" noteDataWithSplitProb="{_note_data((0, 12, 100))}" />'
        midi_params = (
            "<midiParams><param><cc>74</cc>"
            "<value>0x000000001000000000000000200000008000000C</value>"
            "</param></midiParams>"
        )
        good = (
            '<?xml version="1.0" encoding="UTF-8"?><song firmwareVersion="c1.3.0">'
            "<instruments>"
            f'<kit presetName="DRUMS" presetFolder="KITS"{kit_inst}><soundSources>{sources}</soundSources></kit>'
            f'<midi channel="1" suffix="-1"{two_inst} />'
            "</instruments><sessionClips>"
            f'<instrumentClip instrumentPresetName="DRUMS" inKeyMode="0" length="3072"><noteRows>{r1}</noteRows></instrumentClip>'
            f'<instrumentClip midiChannel="1" inKeyMode="1" length="1536">{midi_params}<noteRows>{r1}</noteRows></instrumentClip>'
            f'<instrumentClip midiChannel="1" inKeyMode="0" length="1536">{midi_params}<noteRows>{r2}</noteRows></instrumentClip>'
            "</sessionClips></song>"
        )
        results = []
        mod.verify_capture_song(
            FakeFat({mod.CAPTURE_SONG: good}),
            lambda name, ok: results.append((name, ok)),
        )
        self.assertEqual(len(results), 1)
        self.assertTrue(results[0][1], results)

        # Missing CC 74 automation fails.
        no_cc = good.replace(midi_params, "")
        results = []
        mod.verify_capture_song(
            FakeFat({mod.CAPTURE_SONG: no_cc}),
            lambda name, ok: results.append((name, ok)),
        )
        self.assertFalse(results[0][1])

        # Post-leave live CC 71 instead of header CC 74 fails.
        wrong_cc = good.replace("<cc>74</cc>", "<cc>71</cc>")
        results = []
        mod.verify_capture_song(
            FakeFat({mod.CAPTURE_SONG: wrong_cc}),
            lambda name, ok: results.append((name, ok)),
        )
        self.assertFalse(results[0][1])

        # Post-leave ch 6 instead of header ch 2 fails.
        wrong = good.replace('channel="1"', 'channel="5"').replace(
            'midiChannel="1"', 'midiChannel="5"'
        )
        results = []
        mod.verify_capture_song(
            FakeFat({mod.CAPTURE_SONG: wrong}),
            lambda name, ok: results.append((name, ok)),
        )
        self.assertFalse(results[0][1])


if __name__ == "__main__":
    unittest.main()
