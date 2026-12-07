"""The firmware check's reading side (spec §21.3): a Compose song the firmware saved, read back into the golden's text
dump, and the Recipe file saved beside it, against a harness golden (tests/spec/generator/goldens/<genre>.txt).

gen_emu.py golden builds a golden's case through Compose in delugemu (golden_compose.txt) and calls compare() on the
files it reads off the card. Stdlib only; no emulator here, so the unit tests (test_golden_song.py) run it on text.

What is compared: the notes, as the golden's note-on and note-off lines. Compose writes no muted note (spec §15.2), so
a muted note-on and its note-off leave the golden's side; an ornament is a plain note in a song, so the word goes. The
golden stops at its last line, where Perform's stop ends what still sounds, so both sides keep the notes that start
more than kMaxLean before that tick (a later one may come of a decision the golden never made) and cut them there:
compose_driver_spec's "from the Groove, plays each golden's notes" is the harness side of the same rule. Notes that
start together sort by their line's text, as play order within a tick is the core's, not the song's.
"""

import os
import re
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
GOLDENS = os.path.join(REPO, "tests", "spec", "generator", "goldens")

# The core's grid (generative/core/types.h); test_golden_song.py checks these against it.
TICKS_PER_STEP = 24
STEPS_PER_BAR = 16
MAX_LEAN = 12
MACRO_UNITS_PER_POINT = 64  # generative/core/recipe.h
# The Drums and FX lanes, in Lane order: the Kit rows' names in a song (generative/core/lane_names.h) and the
# golden's (tests/spec/generator/render/names.cpp kLaneNames).
SONG_LANES = ("KICK", "SNARE", "CLAP", "RIM", "CLOSED HAT", "OPEN HAT", "RIDE", "CRASH", "TOM", "PERC 1", "PERC 2",
              "RISER", "FALL", "IMPACT", "SIREN")  # fmt: skip
GOLDEN_LANES = ("Kick", "Snare", "Clap", "Rim", "HatC", "HatO", "Ride", "Crash", "Tom", "Perc1", "Perc2", "Riser",
                "Fall", "Impact", "Siren")  # fmt: skip
NUM_DRUM_LANES = 11  # generative/core/types.h kNumDrumLanes
# The Kit parts' names: every genre's Drums and FX parts (Role::Drums, Role::Fx) are named so.
KIT_PARTS = ("DRUMS", "FX")
# Fixed MIDI notes per lane (spec §10.8, generative/core/midi_routing.h midiLaneNote()), in SONG_LANES order.
MIDI_LANE_NOTES = (36, 38, 39, 37, 42, 46, 51, 49, 47, 63, 64, 60, 62, 64, 65)
PITCH_NAMES = ("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")
NOTE_BYTES = 14  # noteDataWithSplitProb: position 4, length 4, velocity, lift, probability, iterance 2, fill
# What Compose writes after the velocity on every note (ComposeSong::addNote(), spec §15.4): lift 64
# (kDefaultLiftValue), probability 20 of 20 (always), no iterance, fill off. Anything else plays differently.
COMPOSE_NOTE_TAIL = bytes([64, 20, 0, 0, 0])

EVENT_LINE = re.compile(r"^\s*(\d+)\s+(\S+)\s+(\S+)\s+(.*?)\s*$")
NOTE_ON = re.compile(r"^(\S+) on v(\d+)((?: ornament)?)((?: muted)?)$")
NOTE_OFF = re.compile(r"^(\S+) off$")
RECIPE_LINE = re.compile(
    r"^recipe entropy \d+: (\S+) (.+), (\d+)\.(\d\d) BPM, swing (-?\d+), energy (\d+), density (\d+), "
    r"complexity (\d+), motion (\d+)$"
)
SEED_LINE = re.compile(r"^#.*\bseed (\d+),")


class GoldenError(Exception):
    """A file that isn't what the check reads: the message says which and why."""


def golden_path(genre):
    return os.path.join(GOLDENS, genre + ".txt")


def note_name(pitch):
    """A MIDI note as the golden names it (render::noteName()): 31 is "G1"."""
    return f"{PITCH_NAMES[pitch % 12]}{pitch // 12 - 1}"


def position(tick):
    """Where a tick falls, as the golden writes it (goldens::positionOf()): "bar.beat.16th", "+ticks" past it."""
    step, rest = divmod(tick, TICKS_PER_STEP)
    out = f"{step // STEPS_PER_BAR + 1}.{step % STEPS_PER_BAR // 4 + 1}.{step % 4 + 1}"
    return out if rest == 0 else f"{out}+{rest}"


def event_line(tick, owner, what):
    """One golden line (goldens::dumpEvents()): "    384  1.4.1     ACID     G2 on v100"."""
    return f"{tick:>7}  {position(tick):<10}{owner:<9}{what}"


class Golden:
    """A golden file's header facts and its notes, (tick, length, part, key, velocity), paired as the harness pairs
    Perform's stream (compose_driver_spec's pairNotes(): a note-off ends the earliest open note-on of its part and key;
    a muted note-on opens nothing)."""

    def __init__(self, text):
        self.genre = self.version = self.seed = None
        self.recipe = None
        self.parts = []
        self.notes = []
        self.last_tick = 0
        open_notes = []
        for line in text.splitlines():
            if line.startswith("genre "):
                _, self.genre, _, version = line.split()
                self.version = int(version)
            elif line.startswith("parts "):
                self.parts = [
                    p.split(" ", 1)[1] for p in line[len("parts ") :].split(", ")
                ]
            elif RECIPE_LINE.match(line):
                self.recipe = RECIPE_LINE.match(line).groups()
            elif SEED_LINE.match(line) and self.seed is None:
                self.seed = int(SEED_LINE.match(line).group(1))
            event = EVENT_LINE.match(line)
            if not event or not line.startswith(" "):
                continue
            tick, _, owner, what = event.groups()
            tick = int(tick)
            self.last_tick = max(self.last_tick, tick)
            on, off = NOTE_ON.match(what), NOTE_OFF.match(what)
            if on and not on.group(4):
                open_notes.append((tick, owner, on.group(1), int(on.group(2))))
            elif off:
                for i, (start, part, key, velocity) in enumerate(open_notes):
                    if (part, key) == (owner, off.group(1)):
                        self.notes.append((start, tick - start, part, key, velocity))
                        del open_notes[i]
                        break
        if (
            self.genre is None
            or not self.parts
            or self.recipe is None
            or self.seed is None
        ):
            raise GoldenError(
                "not a golden: no genre, parts, recipe or seed line in its header"
            )


def read_note_data(hex_text):
    """The notes of a noteRow's noteDataWithSplitProb: [(position, length, velocity)]. A note whose lift,
    probability, iterance or fill isn't what Compose writes (COMPOSE_NOTE_TAIL) is refused: it would play otherwise."""
    if not hex_text.startswith("0x"):
        raise GoldenError(f"noteDataWithSplitProb without 0x: {hex_text[:20]}")
    data = bytes.fromhex(hex_text[2:])
    if len(data) % NOTE_BYTES:
        raise GoldenError(
            f"noteDataWithSplitProb of {len(data)} bytes, not whole {NOTE_BYTES}-byte notes"
        )
    for i in range(0, len(data), NOTE_BYTES):
        tail = data[i + 9 : i + NOTE_BYTES]
        if tail != COMPOSE_NOTE_TAIL:
            raise GoldenError(
                f"note at {int.from_bytes(data[i : i + 4], 'big')}: lift, probability, iterance and fill "
                f"{tail.hex()}, not Compose's {COMPOSE_NOTE_TAIL.hex()}"
            )
    return [
        (
            int.from_bytes(data[i : i + 4], "big"),
            int.from_bytes(data[i + 4 : i + 8], "big"),
            data[i + 8],
        )
        for i in range(0, len(data), NOTE_BYTES)
    ]


def recipe_sounds(recipe_xml):
    """A Recipe file's synth parts' sounds, {part name: preset name} ("SYNTHS/005 Sweet Mono Bass.XML" gives
    "005 Sweet Mono Bass"), and the file's root element."""
    root = ET.fromstring(recipe_xml)
    if root.tag != "generativeRecipe":
        raise GoldenError(f"not a Recipe file: its root is <{root.tag}>")
    sounds = {}
    for part in root.findall("part"):
        path = part.get("sound")
        if path:
            sounds[part.get("name")] = os.path.splitext(os.path.basename(path))[0]
    return sounds, root


def _midi_kit_lanes(part, instrument, ui_channel):
    """Validates a MIDI Kit's <soundSources> (all <midiOutput> on `ui_channel` with §10.8's fixed notes) and returns
    its lane names in golden order."""
    sources = instrument.find("soundSources")
    children = [] if sources is None else list(sources)
    is_fx = part == "FX"
    expected_notes = (
        MIDI_LANE_NOTES[NUM_DRUM_LANES:] if is_fx else MIDI_LANE_NOTES[:NUM_DRUM_LANES]
    )
    expected_lanes = (
        GOLDEN_LANES[NUM_DRUM_LANES:] if is_fx else GOLDEN_LANES[:NUM_DRUM_LANES]
    )
    stock_ch = str(ui_channel - 1)
    if len(children) != len(expected_notes) or any(
        c.tag != "midiOutput" for c in children
    ):
        raise GoldenError(
            f"{part}'s MIDI Kit expected {len(expected_notes)} <midiOutput> rows, got "
            f"{len(children)} ({', '.join(c.tag for c in children[:4])})"
        )
    for idx, (row, want_note) in enumerate(zip(children, expected_notes)):
        if row.get("channel") != stock_ch or row.get("note") != str(want_note):
            raise GoldenError(
                f"{part}'s MIDI Kit row {idx} has channel={row.get('channel')!r} note={row.get('note')!r}, "
                f"expected channel={stock_ch!r} note={str(want_note)!r}"
            )
    return list(expected_lanes)


def song_notes(song_xml, parts, sounds, midi_routes=None):
    """The notes of a Compose song, (tick, length, part, key, velocity), the part and key named as the golden names
    them. `parts` is the genre's roster (the golden's parts line); `sounds` the synth parts' presets (recipe_sounds());
    `midi_routes` an optional {part_name: ui_channel} map for parts routed to MIDI (spec §10.8).
    A Compose song's instruments are its parts' in roster order (a part that never sounds has none): a Kit is named
    after its part, a synth after its preset, and a pitched MIDI part is a <midi> on its 0-based channel."""
    root = ET.fromstring(song_xml)
    instruments = root.find("instruments")
    clips = root.find("sessionClips")
    if root.tag != "song" or instruments is None or clips is None:
        raise GoldenError("not a song: no <song> with <instruments> and <sessionClips>")
    routes = midi_routes or {}
    found = list(instruments)
    owners = []  # (part, instrument) in roster order
    for part in parts:
        if not found:
            break
        inst = found[0]
        if part in routes:
            stock_ch = str(routes[part] - 1)
            if (inst.tag == "kit" and inst.get("presetName") == part) or (
                inst.tag == "midi" and inst.get("channel") == stock_ch
            ):
                owners.append((part, found.pop(0)))
        elif (inst.tag == "kit" and inst.get("presetName") == part) or (
            inst.tag == "sound" and inst.get("presetName") == sounds.get(part)
        ):
            owners.append((part, found.pop(0)))
    if found:
        names = ", ".join(
            f"{i.tag} {i.get('presetName') or ('ch=' + str(i.get('channel')))}"
            for i in found
        )
        raise GoldenError(
            f"instruments no part of {', '.join(parts)} owns, in roster order: {names}"
        )
    notes = []
    for part, instrument in owners:
        kind = "instrumentClip"
        if instrument.tag == "midi":
            ch = instrument.get("channel")
            suffix = instrument.get("suffix") or "-1"
            clip = next(
                (
                    c
                    for c in clips
                    if c.tag == kind
                    and c.get("midiChannel") == ch
                    and (c.get("midiChannelSuffix") or "-1") == suffix
                ),
                None,
            )
            if clip is None:
                raise GoldenError(
                    f"no clip for {part} (midi channel={ch} suffix={suffix})"
                )
            if clip.get("inKeyMode") != "1":
                raise GoldenError(
                    f"{part}'s MIDI clip has inKeyMode={clip.get('inKeyMode')!r}, expected '1'"
                )
            clip_midi_param_ccs(clip)
            drums = []
        else:
            clip = next(
                (
                    c
                    for c in clips
                    if c.tag == kind
                    and c.get("instrumentPresetName") == instrument.get("presetName")
                ),
                None,
            )
            if clip is None:
                raise GoldenError(
                    f"no clip for {part} ({instrument.get('presetName')})"
                )
            if instrument.tag == "kit" and part in routes:
                if clip.get("inKeyMode") not in (None, "0"):
                    raise GoldenError(
                        f"{part}'s MIDI Kit clip has inKeyMode={clip.get('inKeyMode')!r}, expected '0'"
                    )
                drums = _midi_kit_lanes(part, instrument, routes[part])
            else:
                drums = [
                    s.get("name") for s in instrument.findall("soundSources/sound")
                ]
        midi_kit = instrument.tag == "kit" and part in routes
        for row in clip.findall("noteRows/noteRow"):
            data = row.get("noteDataWithSplitProb")
            if data is None:
                continue  # a Kit row with no notes; a song with notes in another format fails below
            if row.get("drumIndex") is not None:
                idx = int(row.get("drumIndex"))
                if midi_kit:
                    if idx < 0 or idx >= len(drums):
                        raise GoldenError(
                            f"{part}'s MIDI Kit drumIndex {idx} out of range"
                        )
                    key = drums[idx]
                else:
                    name = drums[idx]
                    if name not in SONG_LANES:
                        raise GoldenError(f"{part}'s Kit row {name!r} is no lane's")
                    key = GOLDEN_LANES[SONG_LANES.index(name)]
            else:
                key = note_name(int(row.get("y")))
            notes += [
                (tick, length, part, key, velocity)
                for tick, length, velocity in read_note_data(data)
            ]
        if any(
            r.get("noteData") or r.get("noteDataWithLift")
            for r in clip.findall("noteRows/noteRow")
        ):
            raise GoldenError(
                f"{part}'s clip has notes in an older format than noteDataWithSplitProb"
            )
    return notes


def dump(notes, cut, parts):
    """The notes as the golden's note lines, those starting more than MAX_LEAN before `cut` and cut there, sorted by
    tick, then by the part's place in the roster and the line's text."""
    events = []
    for tick, length, part, key, velocity in notes:
        if tick >= cut - MAX_LEAN:
            continue
        end = min(tick + length, cut)
        events.append(
            (tick, parts.index(part), event_line(tick, part, f"{key} on v{velocity}"))
        )
        events.append((end, parts.index(part), event_line(end, part, f"{key} off")))
    return [line for _, _, line in sorted(events)]


def recipe_problems(root, golden):
    """How the Recipe file differs from the golden's case: [text], empty when it is the same Recipe."""
    key, scale, bpm, cents, swing, *macros = golden.recipe
    want = {
        "genre": golden.genre,
        "genreVersion": str(golden.version),
        "tempo": str(int(bpm) * 100 + int(cents)),
        "swing": swing,
        "key": str(PITCH_NAMES.index(key)),
        "seed": str(golden.seed),
    }
    problems = [
        f"{name}={root.get(name)!r}, the golden's is {value!r}"
        for name, value in want.items()
        if root.get(name) != value
    ]
    if re.sub(r"[^a-z]", "", (root.get("scale") or "").lower()) != re.sub(
        r"[^a-z]", "", scale.lower()
    ):
        problems.append(f"scale={root.get('scale')!r}, the golden's is {scale!r}")
    held = root.find("macros")
    for name, points in zip(("energy", "density", "complexity", "motion"), macros):
        units = None if held is None else held.get(name)
        if units is None or int(units) != int(points) * MACRO_UNITS_PER_POINT:
            problems.append(f"{name}={units!r} units, the golden's is {points} points")
    problems += [
        f"part {p.get('name')} take={p.get('take')!r}, the golden plays take 0"
        for p in root.findall("part")
        if p.get("take") != "0"
    ]
    return problems


def compare(golden_text, song_xml, recipe_xml, midi_routes=None):
    """(problems, song_lines, golden_lines): the Recipe file's differences from the golden's case, then both note
    dumps. The check passes when there are no problems and the dumps are equal."""
    golden = Golden(golden_text)
    sounds, recipe_root = recipe_sounds(recipe_xml)
    problems = recipe_problems(recipe_root, golden)
    cut = golden.last_tick
    song = dump(
        song_notes(song_xml, golden.parts, sounds, midi_routes=midi_routes),
        cut,
        golden.parts,
    )
    expected = dump(golden.notes, cut, golden.parts)
    return problems, song, expected


CLIP_INSTANCE_BYTES = 12  # pos 4, length 4, clipCode 4


def capture_song_summary(song_xml):
    """Validates a Capture song's XML and returns (tracks, clip_instances, notes).

    Checks that the file is a <song> with <instruments> and <sessionClips>, every instrument is unique so clips match
    their Outputs on reload (a <midi> track by (channel, suffix), any other by (tag, presetName, presetFolder)), at
    least one instrument has valid clipInstances, and every noteRow's noteDataWithSplitProb decodes cleanly via
    read_note_data() with at least one note in all. Raises GoldenError if not."""
    root = ET.fromstring(song_xml)
    instruments = root.find("instruments")
    clips = root.find("sessionClips")
    if root.tag != "song" or instruments is None or clips is None:
        raise GoldenError("not a song: no <song> with <instruments> and <sessionClips>")
    seen = set()
    tracks = 0
    instances = 0
    for inst in instruments:
        tracks += 1
        if inst.tag == "midi":
            key = (inst.tag, inst.get("channel") or "", inst.get("suffix") or "-1")
            if key in seen:
                raise GoldenError(
                    f"duplicate instrument midi channel={inst.get('channel')!r} suffix={inst.get('suffix')!r}"
                )
        else:
            key = (
                inst.tag,
                (inst.get("presetName") or "").lower(),
                (inst.get("presetFolder") or "").lower(),
            )
            if key in seen:
                raise GoldenError(
                    f"duplicate instrument {inst.tag} {inst.get('presetName')!r} in {inst.get('presetFolder')!r}"
                )
        seen.add(key)
        instances += _clip_instance_count(inst)
    if instances == 0:
        raise GoldenError("Capture song has no clipInstances")
    notes = sum(_clip_note_count(clip) for clip in clips)
    if notes == 0:
        raise GoldenError("Capture song has no notes")
    return tracks, instances, notes


def _clip_instance_count(inst):
    """Number of arranger clipInstances on an <instruments> child, validating hex framing."""
    raw = inst.get("clipInstances")
    if not raw:
        return 0
    if not raw.startswith("0x"):
        raise GoldenError(f"clipInstances without 0x: {raw[:20]}")
    data = bytes.fromhex(raw[2:])
    if len(data) % CLIP_INSTANCE_BYTES:
        raise GoldenError(
            f"clipInstances of {len(data)} bytes, not whole {CLIP_INSTANCE_BYTES}-byte entries"
        )
    return len(data) // CLIP_INSTANCE_BYTES


def _clip_note_count(clip):
    """Total notes across a clip's <noteRows>, validating every note's Compose tail."""
    total = 0
    for row in clip.findall("noteRows/noteRow"):
        if row.get("noteData") or row.get("noteDataWithLift"):
            raise GoldenError(
                "clip has notes in an older format than noteDataWithSplitProb"
            )
        data = row.get("noteDataWithSplitProb")
        if data is not None:
            total += len(read_note_data(data))
    return total


def unrouted_synth_sounds(song_xml, parts, midi_routes):
    """Maps each unrouted synth part in `parts` to its saved <sound presetName=...> in roster order.

    Used when comparing a Compose song without a separate Recipe file: Kit parts match by part name, routed MIDI parts
    match by channel or Kit name, and remaining <sound> elements in roster order supply the unrouted synths' preset
    names."""
    root = ET.fromstring(song_xml)
    instruments = root.find("instruments")
    if root.tag != "song" or instruments is None:
        raise GoldenError("not a song: no <song> with <instruments>")
    found = list(instruments)
    routes = midi_routes or {}
    sounds = {}
    idx = 0
    for part in parts:
        if idx >= len(found):
            break
        inst = found[idx]
        if part in routes:
            stock_ch = str(routes[part] - 1)
            if (inst.tag == "kit" and inst.get("presetName") == part) or (
                inst.tag == "midi" and inst.get("channel") == stock_ch
            ):
                idx += 1
        elif inst.tag == "kit" and inst.get("presetName") == part:
            idx += 1
        elif inst.tag == "sound" and part not in KIT_PARTS:
            # A Kit part with no <kit> here was freed as silent: the <sound> is the next synth part's.
            sounds[part] = inst.get("presetName")
            idx += 1
    return sounds


def check_midi_compose_song(song_xml, golden_text, midi_routes):
    """Validates a Compose song with MIDI routing against a harness golden.

    Checks capture_song_summary(), confirms every routed MIDI instrument has valid clipInstances, extracts all notes
    via song_notes(..., midi_routes=midi_routes) (checking MIDI Kit rows/notes, MIDI channels/suffixes and inKeyMode),
    and requires the dumped note stream to match the golden note-for-note. Returns the number
    of matched notes."""
    capture_song_summary(song_xml)
    golden = Golden(golden_text)
    sounds = unrouted_synth_sounds(song_xml, golden.parts, midi_routes)
    notes = song_notes(song_xml, golden.parts, sounds, midi_routes=midi_routes)
    root = ET.fromstring(song_xml)
    for inst in root.find("instruments"):
        is_midi = inst.tag == "midi" or (
            inst.tag == "kit" and inst.get("presetName") in midi_routes
        )
        if is_midi and _clip_instance_count(inst) == 0:
            raise GoldenError(
                f"MIDI instrument {inst.tag} (ch={inst.get('channel')}, name={inst.get('presetName')}) "
                "has no clipInstances"
            )
    song_lines = dump(notes, golden.last_tick, golden.parts)
    expected_lines = dump(golden.notes, golden.last_tick, golden.parts)
    if song_lines != expected_lines:
        raise GoldenError(
            f"MIDI Compose notes differ from {golden.genre} golden "
            f"({len(song_lines) // 2} notes in song vs {len(expected_lines) // 2} in golden)"
        )
    return len(song_lines) // 2


DEFAULT_MIDI_CCS = (74, 72, 76, 91, 1, 75)


def clip_midi_param_ccs(clip):
    """Returns {cc: automated_bool} for each <param> in `clip`'s <midiParams> (empty dict if absent).
    A param is automated when its <value> hex string holds nodes past the 8-hex-digit current value."""
    out = {}
    mp = clip.find("midiParams")
    if mp is None:
        return out
    for param in mp.findall("param"):
        cc_el = param.find("cc")
        val_el = param.find("value")
        cc_text = cc_el.text if cc_el is not None else param.get("cc")
        val_text = val_el.text if val_el is not None else param.get("value")
        if cc_text is None or val_text is None:
            raise GoldenError("malformed <midiParams><param> without cc/value")
        try:
            cc = int(cc_text.strip())
        except ValueError as exc:
            raise GoldenError(f"non-numeric <midiParams> cc {cc_text!r}") from exc
        val = val_text.strip()
        if not val.startswith("0x") or len(val) < 10:
            raise GoldenError(f"malformed <midiParams> value for CC {cc}: {val!r}")
        out[cc] = len(val) > 10
    return out


def check_midi_clip_cc_automation(
    song_xml, ui_channel, required_ccs=(74,), allowed_ccs=DEFAULT_MIDI_CCS
):
    """Checks that every <midi> track on `ui_channel` (1..16) writes stock <midiParams> CC automation (#586,
    spec §10.8, §15.6): every CC in `required_ccs` has automated nodes on at least one clip of the track, and no
    clip holds a CC outside `allowed_ccs`. Returns {suffix: sorted_automated_ccs}."""
    root = ET.fromstring(song_xml)
    instruments = root.find("instruments")
    clips = root.find("sessionClips")
    stock_ch = str(ui_channel - 1)
    allowed = set(allowed_ccs)
    midi_tracks = [
        inst
        for inst in instruments
        if inst.tag == "midi" and inst.get("channel") == stock_ch
    ]
    if not midi_tracks:
        raise GoldenError(
            f"no <midi> track on channel {ui_channel} (stock {stock_ch}) for CC check"
        )
    summary = {}
    for inst in midi_tracks:
        suffix = inst.get("suffix") or "-1"
        track_clips = [
            c
            for c in clips
            if c.tag == "instrumentClip"
            and c.get("midiChannel") == stock_ch
            and (c.get("midiChannelSuffix") or "-1") == suffix
        ]
        automated = set()
        for clip in track_clips:
            for cc, is_auto in clip_midi_param_ccs(clip).items():
                if cc not in allowed:
                    raise GoldenError(
                        f"<midi channel={stock_ch!r} suffix={suffix!r}> clip has unexpected CC {cc} "
                        f"(allowed {sorted(allowed)})"
                    )
                if is_auto:
                    automated.add(cc)
        missing = [cc for cc in required_ccs if cc not in automated]
        if missing:
            raise GoldenError(
                f"<midi channel={stock_ch!r} suffix={suffix!r}> missing automated CC(s) {missing} "
                f"(found automated {sorted(automated)})"
            )
        summary[suffix] = sorted(automated)
    return summary


def check_shared_channel_tracks(song_xml, ui_channel, expected_count):
    """Checks that `song_xml` has `expected_count` distinct <midi> tracks on `ui_channel` (1..16), each with a unique
    suffix, at least one arranger clipInstance, and at least one matching <instrumentClip> with notes.
    Returns [(suffix, clip_count, instance_count)] in instrument order."""
    capture_song_summary(song_xml)
    root = ET.fromstring(song_xml)
    instruments = root.find("instruments")
    clips = root.find("sessionClips")
    stock_ch = str(ui_channel - 1)
    midi_tracks = [
        inst
        for inst in instruments
        if inst.tag == "midi" and inst.get("channel") == stock_ch
    ]
    if len(midi_tracks) != expected_count:
        raise GoldenError(
            f"expected {expected_count} <midi> tracks on channel {ui_channel} (stock {stock_ch}), "
            f"got {len(midi_tracks)}"
        )
    seen_suffixes = set()
    summary = []
    for inst in midi_tracks:
        suffix = inst.get("suffix") or "-1"
        if suffix in seen_suffixes:
            raise GoldenError(
                f"duplicate <midi> suffix {suffix!r} on channel {ui_channel}"
            )
        seen_suffixes.add(suffix)
        inst_count = _clip_instance_count(inst)
        if inst_count == 0:
            raise GoldenError(
                f"<midi channel={stock_ch!r} suffix={suffix!r}> has no clipInstances"
            )
        track_clips = [
            c
            for c in clips
            if c.tag == "instrumentClip"
            and c.get("midiChannel") == stock_ch
            and (c.get("midiChannelSuffix") or "-1") == suffix
        ]
        if not track_clips:
            raise GoldenError(
                f"<midi channel={stock_ch!r} suffix={suffix!r}> has no matching <instrumentClip>"
            )
        for clip in track_clips:
            if clip.get("inKeyMode") != "1":
                raise GoldenError(
                    f"<midi channel={stock_ch!r} suffix={suffix!r}> clip has inKeyMode={clip.get('inKeyMode')!r}"
                )
            clip_midi_param_ccs(clip)
        if sum(_clip_note_count(c) for c in track_clips) == 0:
            raise GoldenError(
                f"<midi channel={stock_ch!r} suffix={suffix!r}> clips have no notes"
            )
        summary.append((suffix, len(track_clips), inst_count))
    return summary


def check_midi_capture_song(
    song_xml, ui_channel, min_clips=2, forbidden_channels=(), midi_kit_routes=None
):
    """Checks a saved Capture song whose pitched MIDI part was routed to `ui_channel` (1..16) in the piece header and
    cut by a key change (spec §10.8, §17.6): exactly one <midi> track on `ui_channel`, no <midi> track on any
    `forbidden_channels` (e.g. a post-leave route), at least `min_clips` matching <instrumentClip>s (each with notes)
    and arranger clipInstances on that track, and every routed MIDI Kit in `midi_kit_routes` present with its fixed
    MIDI rows, clipInstances and a clip with notes, none in key mode. check_midi_clip_cc_automation() checks the CCs.
    Returns (clip_count, instance_count, note_count)."""
    capture_song_summary(song_xml)
    root = ET.fromstring(song_xml)
    instruments = root.find("instruments")
    clips = root.find("sessionClips")
    stock_ch = str(ui_channel - 1)
    bad = {str(ch - 1) for ch in forbidden_channels}
    for inst in instruments:
        if inst.tag == "midi" and inst.get("channel") in bad:
            raise GoldenError(
                f"Capture song unexpectedly has <midi channel={inst.get('channel')!r}> from forbidden channels"
            )
    for part_name, kit_ch in (midi_kit_routes or {}).items():
        kit = next(
            (
                inst
                for inst in instruments
                if inst.tag == "kit" and inst.get("presetName") == part_name
            ),
            None,
        )
        if kit is None:
            raise GoldenError(f"Capture song missing MIDI Kit {part_name!r}")
        _midi_kit_lanes(part_name, kit, kit_ch)
        if _clip_instance_count(kit) == 0:
            raise GoldenError(f"Capture MIDI Kit {part_name!r} has no clipInstances")
        kit_clips = [
            c
            for c in clips
            if c.tag == "instrumentClip" and c.get("instrumentPresetName") == part_name
        ]
        if not any(_clip_note_count(c) for c in kit_clips):
            raise GoldenError(f"Capture MIDI Kit {part_name!r} has no clip with notes")
        for c in kit_clips:
            if c.get("inKeyMode") not in (None, "0"):
                raise GoldenError(
                    f"Capture MIDI Kit {part_name!r} clip has inKeyMode={c.get('inKeyMode')!r}, expected '0'"
                )
    midi_tracks = [
        inst
        for inst in instruments
        if inst.tag == "midi" and inst.get("channel") == stock_ch
    ]
    if len(midi_tracks) != 1:
        raise GoldenError(
            f"expected 1 <midi> track on header channel {ui_channel} (stock {stock_ch}), got {len(midi_tracks)}"
        )
    track = midi_tracks[0]
    suffix = track.get("suffix") or "-1"
    inst_count = _clip_instance_count(track)
    track_clips = [
        c
        for c in clips
        if c.tag == "instrumentClip"
        and c.get("midiChannel") == stock_ch
        and (c.get("midiChannelSuffix") or "-1") == suffix
    ]
    if len(track_clips) < min_clips or inst_count < min_clips:
        raise GoldenError(
            f"expected at least {min_clips} cut clips and clipInstances on <midi channel={stock_ch!r}>, "
            f"got {len(track_clips)} clips and {inst_count} clipInstances"
        )
    total_notes = 0
    sounding_clips = 0
    for clip in track_clips:
        clip_midi_param_ccs(clip)
        clip_notes = _clip_note_count(clip)
        if clip_notes > 0:
            sounding_clips += 1
            total_notes += clip_notes
    if sounding_clips < min_clips:
        raise GoldenError(
            f"expected at least {min_clips} cut clips with notes on <midi channel={stock_ch!r}>, "
            f"got {sounding_clips}"
        )
    return len(track_clips), inst_count, total_notes
