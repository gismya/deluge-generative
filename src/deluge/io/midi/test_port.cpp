/*
 * Copyright © 2026 Synthstrom Audible Limited
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "io/midi/test_port.h"

#if ENABLE_SYSEX_TEST

#include "OSLikeStuff/scheduler_api.h"
#include "definitions_cxx.hpp"
#include "extern.h"
#include "gui/colour/colour.h"
#include "gui/colour/palette.h"
#include "gui/ui/audio_recorder.h"
#include "gui/ui/load/load_song_ui.h"
#include "gui/ui/save/save_song_ui.h"
#include "gui/ui/ui.h"
#include "gui/views/automation_view.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "hid/encoders.h"
#include "hid/led/pad_leds.h"
#include "hid/matrix/pad.h"
#include "io/debug/log.h"
#include "io/debug/print.h"
#include "io/midi/midi_device.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "io/midi/midi_follow.h"
#include "io/midi/sysex.h"
#include "io/midi/test_port_render.h"
#include "model/action/action.h"
#include "model/action/action_logger.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/midi/message.h"
#include "model/model_stack.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "storage/storage_manager.h"
#include "util/pack.h"
#include <algorithm>
#include <charconv>
#include <cstdarg>
#include <cstring>
#include <iterator>
#include <new>
#include <strings.h>

extern "C" {
#include "drivers/dmac/dmac.h"
}

namespace TestPort {
namespace {

namespace encoders = deluge::hid::encoders;

// ---- Input queue ----
// Written by the MIDI routine (tail), read by the buttons-and-pads task (head). Both run as scheduler tasks, never
// from an ISR, and each index has one writer, so no locking is needed.

enum class Kind : uint8_t {
	Hid,
	Encoder,
	FastGold,
	Wait,
	SetHold,
	LoadSong,
	SaveSong, ///< Shares LoadSong's path buffer and its one-at-a-time queue slot
	ReportInput,
	ReportBootDma,
	ReportSidebar,
	ReportRender, ///< "report render"
	LoadPreset,   ///< Seam S6, "load synth|kit": Entry::index the OutputType; as SaveSong, its path waits in songPath
	Midi,         ///< Seam S6, "midi": Entry::index the status byte, amount the data bytes, D1 | D2 << 8
	ReportSample, ///< Seam S8, "report sample"
};

/// Seam S8: the kinds the audio routine takes under "hold sample_clock" (takeClockedEntries()), at the start of a
/// render window. The buttons task takes the rest, and these too while the hold is off.
constexpr bool clocked(Kind kind) {
	return kind == Kind::Wait || kind == Kind::Midi || kind == Kind::ReportSample;
}

/// A "load song", "save song" or "load synth|kit" line: its path or name waits in songPath, one at a time.
constexpr bool songFile(Kind kind) {
	return kind == Kind::LoadSong || kind == Kind::SaveSong || kind == Kind::LoadPreset;
}

struct Entry {
	Kind kind;
	/// Hid: PIC byte. Encoder: 0 scroll Y, 1 scroll X, 2 tempo, 3 select, 4 upper gold, 5 lower gold. FastGold: 4 or
	/// 5. SetHold: a row of kHolds, or kAllHolds. Unused for the rest.
	uint8_t index;
	int32_t amount;     ///< Hid: velocity, 0 = release. Encoder, FastGold: signed detents. Wait: ms. SetHold: 1 or 0.
	double arrived = 0; ///< getSystemTime() when the line arrived: input lag counts from here, or the wait before it
};

/// The longest inject line, with its 0. The same as the Generative build's (a "next recipe lane" line with a 128-char
/// sound path), so the two builds take the same lines.
constexpr size_t kLineLength = 32 + 128;

/// The path of the queued "load song" or "load synth|kit" entry, or the name of a "save song" one: one at a time, so a
/// second waits as a full queue would.
char songPath[kLineLength];
bool songLoadQueued = false;
bool songLoading = false; ///< While loadSong(), loadPreset() or saveSong() runs: the test port can answer meanwhile,
                          ///< and must not say idle

constexpr uint32_t kQueueSize = 64; // a power of two
// One slot stays free, so putBackHidEvent() never lands on a slot the MIDI routine has refilled since the take.
constexpr uint32_t kQueueCapacity = kQueueSize - 1;
Entry queue[kQueueSize];
uint32_t queueHead = 0;
uint32_t queueTail = 0;

uint32_t queueDepth() {
	return queueTail - queueHead;
}

// Seam S8 ("hold sample_clock", takeClockedEntries())
bool sampleClock = false;   ///< See the sample_clock hold and takeClockedEntries()
bool sampleWaiting = false; ///< A "wait" taken under the sample clock runs until audioSampleTimer is sampleDue
uint32_t sampleDue = 0;     ///< AudioEngine::audioSampleTimer at which that wait ends
bool checkLate = false;     ///< The next clocked entry after that wait sends sample_late if it isn't on time
int32_t taking = 0;         ///< takeHidEvent() or takeClockedEntries() calls acting on an entry (they nest)
bool hidInFlight = false;   ///< takeHidEvent() returned a press or release that putBackHidEvent() may still put back

double resumeAt = 0;             ///< getSystemTime() at which a "wait" entry ends
bool holdingCardRoutine = false; ///< See cardRoutineHeld()

/// "hold midi_setup": MIDI settings for scripts, set in RAM only, so a script on a Deluge doesn't write over the
/// player's own (SETTINGS > MIDI saves to flash). Any cable: MIDI follow channel A on channel 16, its feedback at
/// the HIGH rate, and follow's Track 1, 2 and 3 channels on channels 13, 12 and 11; global commands on channel 15,
/// PLAYBACK_RESTART note 60, PLAY 61, RECORD 62, TAP 63, LOOP 64, LOOP_CONTINUOUS_LAYERING 65, UNDO 66, REDO 67, FILL
/// 68, NEXT_SONG 70, SHIFT 71; TRANSPOSE all of channel 14. MIDI follow maps CCs as stock's defaults do, and its
/// feedback filter is off. "release midi_setup" puts back what was there.
struct MidiSetup {
	LearnedMIDI commands[kNumGlobalMIDICommands];
	LearnedMIDI followA;
	LearnedMIDI followTracks[3];
	MIDIFollowFeedbackChannelType feedbackChannel;
	MIDIFollowFeedbackAutomationMode feedbackRate;
	bool feedbackFilter;
	decltype(MidiFollow::ccToSoundParam) ccToSoundParam;
	decltype(MidiFollow::ccToGlobalParam) ccToGlobalParam;
	decltype(MidiFollow::soundParamToCC) soundParamToCC;
	decltype(MidiFollow::globalParamToCC) globalParamToCC;
};
PLACE_SDRAM_BSS MidiSetup savedMidiSetup;
/// Room for a MidiFollow made only to read stock's default mappings: a card's MIDIFollow.XML may map other CCs.
alignas(MidiFollow) PLACE_SDRAM_BSS uint8_t defaultFollowMemory[sizeof(MidiFollow)];
bool holdingMidiSetup = false;

/// Copies MIDI follow's four mapping tables from `from` to `to`.
template <typename From, typename To>
void copyMappings(const From& from, To& to) {
	to.ccToSoundParam = from.ccToSoundParam;
	to.ccToGlobalParam = from.ccToGlobalParam;
	to.soundParamToCC = from.soundParamToCC;
	to.globalParamToCC = from.globalParamToCC;
}

void holdMidiSetup(bool hold) {
	if (hold == holdingMidiSetup) {
		return;
	}
	holdingMidiSetup = hold;
	LearnedMIDI& followA = midiEngine.midiFollowChannelType[util::to_underlying(MIDIFollowChannelType::A)];
	LearnedMIDI* followTracks = &midiEngine.midiFollowChannelType[util::to_underlying(MIDIFollowChannelType::Track1)];
	if (!hold) {
		std::copy_n(savedMidiSetup.commands, kNumGlobalMIDICommands, midiEngine.globalMIDICommands);
		followA = savedMidiSetup.followA;
		std::copy_n(savedMidiSetup.followTracks, 3, followTracks);
		midiEngine.midiFollowFeedbackChannelType = savedMidiSetup.feedbackChannel;
		midiEngine.midiFollowFeedbackAutomation = savedMidiSetup.feedbackRate;
		midiEngine.midiFollowFeedbackFilter = savedMidiSetup.feedbackFilter;
		copyMappings(savedMidiSetup, midiFollow);
		return;
	}
	std::copy_n(midiEngine.globalMIDICommands, kNumGlobalMIDICommands, savedMidiSetup.commands);
	savedMidiSetup.followA = followA;
	std::copy_n(followTracks, 3, savedMidiSetup.followTracks);
	savedMidiSetup.feedbackChannel = midiEngine.midiFollowFeedbackChannelType;
	savedMidiSetup.feedbackRate = midiEngine.midiFollowFeedbackAutomation;
	savedMidiSetup.feedbackFilter = midiEngine.midiFollowFeedbackFilter;
	copyMappings(midiFollow, savedMidiSetup);
	copyMappings(*new (defaultFollowMemory) MidiFollow(), midiFollow);
	constexpr uint8_t kCommandNotes[] = {60, 61, 62, 63, 64, 65, 66, 67, 68, 69, 70, 71, 255};
	static_assert(std::size(kCommandNotes) == kNumGlobalMIDICommands, "a note (or 255, none) for each command");
	for (int32_t c = 0; c < kNumGlobalMIDICommands; c++) {
		LearnedMIDI& command = midiEngine.globalMIDICommands[c];
		command.clear();
		if (static_cast<GlobalMIDICommand>(c) == GlobalMIDICommand::TRANSPOSE) {
			command.channelOrZone = 13;
		}
		else if (kCommandNotes[c] != 255) {
			command.channelOrZone = 14;
			command.noteOrCC = kCommandNotes[c];
		}
	}
	followA.clear();
	followA.channelOrZone = 15;
	for (int32_t t = 0; t < 3; t++) {
		followTracks[t].clear();
		followTracks[t].channelOrZone = static_cast<uint8_t>(12 - t);
	}
	midiEngine.midiFollowFeedbackChannelType = MIDIFollowFeedbackChannelType::A;
	midiEngine.midiFollowFeedbackAutomation = MIDIFollowFeedbackAutomationMode::HIGH;
	midiEngine.midiFollowFeedbackFilter = false;
}

/// The holds, the one list of them. "hold <name>" sets a row on and "release <name>" sets it off; "release all" sets
/// every row off, as start_state does (to_start_state() in deluge_probe.py), so a script that stopped mid-hold leaves
/// nothing held for the next. A new hold is a row here and its hook, and nothing else
/// needs it added: the probe's HOLDS_BEFORE_RELEASE_ALL is a frozen list for builds older than "release all".
struct Hold {
	const char* name;
	void (*set)(bool on);
};
constexpr Hold kHolds[] = {
    /// Injected presses reach their handlers as inside a card wait (sdRoutineLock set, inCardRoutine true), or as
    /// they come (see cardRoutineHeld())
    {"card_routine", [](bool on) { holdingCardRoutine = on; }},
    /// The song's fill mode on or off, as the MIDI-learnable FILL command (GlobalMIDICommand::FILL) sets it. There is
    /// no song partway through a song load, and start_state's "release all" can land there.
    {"midi_fill",
     [](bool on) {
	     if (currentSong != nullptr) {
		     currentSong->changeFillMode(on);
	     }
     }},
    /// MIDI follow, feedback and global commands for scripts, RAM only (see MidiSetup)
    {"midi_setup", holdMidiSetup},
    /// Seam S8: "wait", "midi" and "report sample" lines run on the audio sample clock, or as the buttons task takes
    /// them (see takeClockedEntries())
    {"sample_clock", [](bool on) { sampleClock = on; }},
};
constexpr uint8_t kAllHolds = 0xFF; ///< Entry::index of "release all"
static_assert(std::size(kHolds) < kAllHolds);
/// Input lag (spec §12.10's acceptance test), since the last "report input": the longest wait from a press being due
/// (its line arrived and the waits before it ended) to the buttons task taking it, and the longest gap between two
/// gold-knob edges of one turn (the knobs wait out a card read).
double waitEnded = 0;
double maxPressLag = 0;
int32_t presses = 0;
double maxGoldGap = 0;
double lastGoldEdgeAt = 0;
int32_t busyEncoder = -1;
int32_t goldEdgesLeft = 0; ///< Signed edges still to feed to busyEncoder (4 or 5)
double nextGoldEdgeAt = 0;
bool goldFast = false; ///< The turn feeds its edges as fast as the encoder task takes them (an "encoder N D fast" line)

constexpr int32_t kEdgesPerGoldDetent = 4; // one quadrature cycle, as the encoder hardware and delugemu produce
/// Gold-knob edges this far apart keep EncoderAcceleration at 1x (its steady-state multiplier is 0.15 s / interval),
/// so each edge moves the parameter by exactly one step. Faster feeding would multiply the turn by up to 3, unless
/// each edge resets the acceleration first, as a fast turn does.
constexpr double kGoldEdgeInterval = 0.16;
/// Spec §12.10's acceptance test, in seconds: act-at-once inputs and BACK within 20 ms, and a gold-knob turn late by
/// no more than one card wait (6–12 ms a sample in H8; 20 ms allows for a slow one).
constexpr double kMaxPressLag = 0.020;
constexpr double kMaxCardWait = 0.020;

/// Pads and buttons held down by injected events, by PIC byte.
uint32_t injectedHeld[256 / 32];
/// The last injected press: its PIC byte, and AudioEngine::audioSampleTimer when the buttons task took it.
uint8_t lastPressValue = 0;
uint32_t lastPressAt = 0;

encoders::ContinuousEncoder& goldEncoder(int32_t index) {
	return encoders::modEncoderAt(index == 4 ? 1 : 0);
}

bool encoderBusy() {
	if (busyEncoder < 0) {
		return false;
	}
	bool busy = busyEncoder < (int32_t)encoders::kNumFunctionEncoders
	                ? encoders::functionEncoderAt(busyEncoder).pending()
	                : goldEdgesLeft != 0 || goldEncoder(busyEncoder).pending();
	if (!busy) {
		busyEncoder = -1;
	}
	return busy;
}

/// True while a "wait" taken under the sample clock hasn't reached its due sample. The difference is signed: the
/// timer wraps. Its end counts as a wait's end for input lag.
bool sampleWaitRunning() {
	if (sampleWaiting && static_cast<int32_t>(sampleDue - AudioEngine::audioSampleTimer) <= 0) {
		sampleWaiting = false;
		waitEnded = getSystemTime();
	}
	return sampleWaiting;
}

/// True while an encoder turn, a wait or a song load taken from the queue is still running.
bool entryRunning() {
	return songLoading || encoderBusy() || getSystemTime() < resumeAt || sampleWaitRunning();
}

/// Counts in `taking` for its lifetime: an entry is being acted on, so the audio routine (which can run inside a card
/// read) takes nothing meanwhile.
struct Taking {
	Taking() { taking++; }
	~Taking() { taking--; }
	Taking(const Taking&) = delete;
	Taking& operator=(const Taking&) = delete;
};

// ---- Parsing ----

constexpr int32_t kMaxTokens = 5;

struct Tokens {
	char* token[kMaxTokens];
	int32_t count;
};

bool isSeparator(char c) {
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

Tokens tokenize(char* line) {
	Tokens t{{}, 0};
	char* p = line;
	while (*p != 0) {
		while (isSeparator(*p)) {
			*p++ = 0;
		}
		if (*p == 0) {
			break;
		}
		if (t.count == kMaxTokens) {
			t.count = kMaxTokens + 1; // too many
			break;
		}
		t.token[t.count++] = p;
		while (*p != 0 && !isSeparator(*p)) {
			p++;
		}
	}
	return t;
}

bool parseInt(const char* s, int32_t min, int32_t max, int32_t* out) {
	if (*s == '+') {
		s++;
	}
	const char* end = s + strlen(s);
	int32_t value;
	auto [last, error] = std::from_chars(s, end, value);
	if (error != std::errc{} || last != end || value < min || value > max) {
		return false;
	}
	*out = value;
	return true;
}

bool parseUint32(const char* s, uint32_t* out) {
	const char* end = s + strlen(s);
	auto [last, error] = std::from_chars(s, end, *out);
	return error == std::errc{} && last == end;
}

/// `start` with the separators around it cut off, or nullptr if nothing is left: a path that is the rest of a line.
const char* restOfLine(char* start) {
	while (isSeparator(*start)) {
		start++;
	}
	char* end = start + strlen(start);
	while (end > start && isSeparator(end[-1])) {
		*--end = 0;
	}
	return end == start ? nullptr : start;
}

/// A "midi" line's bytes, after its first word: a status byte and the data bytes it takes (bytesPerStatusMessage()),
/// each one or two hex digits, as deluge_probe.py's own "midi" line. No sysex: F0 and F7 are refused.
bool parseMidi(const Tokens& t, Entry* entry) {
	uint8_t bytes[3] = {0, 0, 0};
	for (int32_t i = 1; i < t.count; i++) {
		const char* s = t.token[i];
		const char* end = s + strlen(s);
		auto [last, error] = std::from_chars(s, end, bytes[i - 1], 16);
		if (error != std::errc{} || last != end || end - s > 2) {
			return false;
		}
	}
	const uint8_t status = bytes[0];
	if (status < 0x80 || status == 0xF0 || status == 0xF7 || bytes[1] >= 0x80 || bytes[2] >= 0x80
	    || static_cast<size_t>(t.count - 1) != bytesPerStatusMessage(status)) {
		return false;
	}
	*entry = {Kind::Midi, status, bytes[1] | bytes[2] << 8};
	return true;
}

bool parseDown(const char* s, bool* down) {
	if (strcmp(s, "down") == 0) {
		*down = true;
		return true;
	}
	if (strcmp(s, "up") == 0) {
		*down = false;
		return true;
	}
	return false;
}

bool buttonFromName(const char* name, uint8_t* value) {
	// The mod buttons by the names on the panel, F1 to F8 (getButtonName() knows only MOD7).
	int32_t f;
	if ((name[0] == 'F' || name[0] == 'f') && parseInt(name + 1, 1, std::size(deluge::hid::button::ZmodButtonX), &f)) {
		*value = deluge::hid::button::fromXY(deluge::hid::button::ZmodButtonX[f - 1],
		                                     deluge::hid::button::ZmodButtonY[f - 1]);
		return true;
	}
	for (int32_t y = 0; y < NUM_BUTTON_ROWS; y++) {
		for (int32_t x = 0; x < NUM_BUTTON_COLS; x++) {
			uint8_t b = deluge::hid::button::fromXY(x, y);
			if (strcasecmp(Buttons::getButtonName(b), name) == 0) {
				*value = b;
				return true;
			}
		}
	}
	return false;
}

/// Line syntax, as delugemu's dz-event plus names and waits:
///   button <x> <y> down|up      button at matrix column x (0-8), row y (0-3)
///   button <NAME> down|up       a name from Buttons::getButtonName(), e.g. SHIFT, SESSION_VIEW, or a mod button's
///                               panel name, F1 to F8
///   pad <x> <y> down|up [vel]   grid pad, x 0-17 (16 and 17 are the sidebar), y 0-7, vel 1-127
///   encoder <i> <detents>       0 scroll Y, 1 scroll X, 2 tempo, 3 select, 4 upper gold, 5 lower gold. A gold
///                               detent is kEdgesPerGoldDetent edges 0.16 s apart, each a one-step edit: 4 edits
///   encoder <4|5> <detents> fast  a gold turn that feeds each detent's edges at once, as fast as the encoder task
///                               takes them: one edit of the same 4 steps per detent, 32 detents in about a second
///   wait <ms>                   holds back the following entries; under "hold sample_clock" for ms * 44.1 samples
///                               (rounded) from the render window it is taken at, see takeClockedEntries()
///   hold <name> | release <name>  sets a hold on or off: <name> is a row of kHolds, which says what each does
///   release all                 sets every hold off
///   load song <path>            loads the song file at <path> on the card (the rest of the line), see loadSong()
///   load synth|kit <path>       seam S6: the preset file at <path> (the rest of the line) becomes the current Clip's
///                               Instrument, see loadPreset()
///   midi <status> [<d1> [<d2>]] seam S6: one MIDI message, in hex (midi 9f 3c 64), into the firmware's MIDI input as
///                               if it came from DIN, see feedMidi()
///   report sample               seam S8: sample_timer sample=<n>, AudioEngine::audioSampleTimer as the line is taken:
///                               the first sample of the next render, where a note from a "midi" line taken at the
///                               same time starts
///   report input                an input_lag event: the longest press lag and gold-knob edge gap since the last one
///   report sidebar              pads_sidebar lit=<n>: how many of the 16 sidebar pads are lit in the frame sent to
///                               the pads (PadLEDs::image)
///   report render               render_stats: the audio engine's render time and culls since the last report (in any
///                               mode), then starts a new window, see reportRender()
///   report boot_dma             boot_dma events: the DMA channels that were still running, or had stopped on an
///                               error, when this firmware started (left by the firmware that chainloaded it, see
///                               dmaRecordBootStates() and reportBootDma())
///   save song <name>            saves the current song as SONGS/<name>.XML (the rest of the line), see saveSong()
/// For a "load song" or "load synth|kit" line, *path points at its path inside `line`; for "save song", at the name.
bool parseLine(char* line, Entry* entry, const char** path) {
	constexpr char kLoadSong[] = "load song ";
	constexpr char kSaveSong[] = "save song ";
	constexpr char kLoadSynth[] = "load synth ";
	constexpr char kLoadKit[] = "load kit ";
	const bool synth = strncmp(line, kLoadSynth, sizeof(kLoadSynth) - 1) == 0;
	if (synth || strncmp(line, kLoadKit, sizeof(kLoadKit) - 1) == 0) {
		*path = restOfLine(line + (synth ? sizeof(kLoadSynth) : sizeof(kLoadKit)) - 1);
		if (*path == nullptr) {
			return false;
		}
		*entry = {Kind::LoadPreset, static_cast<uint8_t>(synth ? OutputType::SYNTH : OutputType::KIT), 0};
		return true;
	}
	static_assert(sizeof(kLoadSong) == sizeof(kSaveSong));
	const bool save = strncmp(line, kSaveSong, sizeof(kSaveSong) - 1) == 0;
	if (save || strncmp(line, kLoadSong, sizeof(kLoadSong) - 1) == 0) {
		*path = restOfLine(line + sizeof(kLoadSong) - 1);
		if (*path == nullptr) {
			return false;
		}
		*entry = {save ? Kind::SaveSong : Kind::LoadSong, 0, 0};
		return true;
	}

	Tokens t = tokenize(line);
	if (t.count < 2 || t.count > kMaxTokens) {
		return false;
	}
	const char* kind = t.token[0];
	int32_t x, y;
	bool down;

	if (strcmp(kind, "button") == 0) {
		uint8_t value;
		if (t.count == 3 && buttonFromName(t.token[1], &value) && parseDown(t.token[2], &down)) {}
		else if (t.count == 4 && parseInt(t.token[1], 0, NUM_BUTTON_COLS - 1, &x)
		         && parseInt(t.token[2], 0, NUM_BUTTON_ROWS - 1, &y) && parseDown(t.token[3], &down)) {
			value = deluge::hid::button::fromXY(x, y);
		}
		else {
			return false;
		}
		*entry = {Kind::Hid, value, down ? USE_DEFAULT_VELOCITY : 0};
		return true;
	}

	if (strcmp(kind, "pad") == 0) {
		int32_t velocity = USE_DEFAULT_VELOCITY;
		if (t.count < 4 || !parseInt(t.token[1], 0, kDisplayWidth + kSideBarWidth - 1, &x)
		    || !parseInt(t.token[2], 0, kDisplayHeight - 1, &y) || !parseDown(t.token[3], &down)
		    || (t.count == 5 && (!down || !parseInt(t.token[4], 1, 127, &velocity)))) {
			return false;
		}
		*entry = {Kind::Hid, Pad(x, y).toChar(), down ? velocity : 0};
		return true;
	}

	if (strcmp(kind, "encoder") == 0) {
		int32_t detents;
		const bool fast = t.count == 4 && strcmp(t.token[3], "fast") == 0;
		if ((t.count != 3 && !fast) || !parseInt(t.token[1], fast ? 4 : 0, 5, &x)
		    || !parseInt(t.token[2], -1000, 1000, &detents)) {
			return false;
		}
		*entry = {fast ? Kind::FastGold : Kind::Encoder, static_cast<uint8_t>(x), detents};
		return true;
	}

	if (strcmp(kind, "hold") == 0 || strcmp(kind, "release") == 0) {
		if (t.count != 2) {
			return false;
		}
		const bool on = kind[0] == 'h';
		if (!on && strcmp(t.token[1], "all") == 0) {
			*entry = {Kind::SetHold, kAllHolds, 0};
			return true;
		}
		for (uint8_t row = 0; row < std::size(kHolds); row++) {
			if (strcmp(t.token[1], kHolds[row].name) == 0) {
				*entry = {Kind::SetHold, row, on ? 1 : 0};
				return true;
			}
		}
		return false;
	}

	if (strcmp(kind, "report") == 0) {
		if (t.count == 2 && strcmp(t.token[1], "input") == 0) {
			*entry = {Kind::ReportInput, 0, 0};
			return true;
		}
		if (t.count == 2 && strcmp(t.token[1], "boot_dma") == 0) {
			*entry = {Kind::ReportBootDma, 0, 0};
			return true;
		}
		if (t.count == 2 && strcmp(t.token[1], "sidebar") == 0) {
			*entry = {Kind::ReportSidebar, 0, 0};
			return true;
		}
		if (t.count == 2 && strcmp(t.token[1], "render") == 0) {
			*entry = {Kind::ReportRender, 0, 0};
			return true;
		}
		if (t.count == 2 && strcmp(t.token[1], "sample") == 0) {
			*entry = {Kind::ReportSample, 0, 0};
			return true;
		}
		return false;
	}

	if (strcmp(kind, "midi") == 0) {
		return t.count <= 4 && parseMidi(t, entry);
	}

	if (strcmp(kind, "wait") == 0) {
		int32_t ms;
		if (t.count != 2 || !parseInt(t.token[1], 0, 60000, &ms)) {
			return false;
		}
		*entry = {Kind::Wait, 0, ms};
		return true;
	}

	return false;
}

// ---- Replies ----

const uint8_t kReplyHeader[] = {SysEx::SYSEX_START,           SysEx::DELUGE_SYSEX_ID_BYTE0,
                                SysEx::DELUGE_SYSEX_ID_BYTE1, SysEx::DELUGE_SYSEX_ID_BYTE2,
                                SysEx::DELUGE_SYSEX_ID_BYTE3, SysEx::SysexCommands::HID};

void sendStatus(MIDICable& cable, uint8_t seq, Status status) {
	uint8_t reply[sizeof(kReplyHeader) + 4];
	memcpy(reply, kReplyHeader, sizeof(kReplyHeader));
	reply[sizeof(kReplyHeader)] = kStatusReply;
	reply[sizeof(kReplyHeader) + 1] = seq;
	reply[sizeof(kReplyHeader) + 2] = static_cast<uint8_t>(status);
	reply[sizeof(kReplyHeader) + 3] = SysEx::SYSEX_END;
	cable.sendSysex(reply, sizeof(reply));
}

/// Checks the optional key after the sequence byte: 00 <key:5>. Returns the offset of the rest of the payload, or -1
/// for a wrong key. `data` is the payload from the HID command byte on, ending in F7.
int32_t checkKey(uint8_t* data, int32_t len) {
	constexpr int32_t kStart = 3;
	if (len < kStart + 7 || data[kStart] != 0x00) {
		return kStart;
	}
	uint32_t received;
	unpack_7bit_to_8bit(reinterpret_cast<uint8_t*>(&received), sizeof(received), data + kStart + 1, 5);
	uint32_t key = runtimeFeatureSettings.get(RuntimeFeatureSettingType::DevSysexAllowed);
	return (key != 0 && received == key) ? kStart + 6 : -1;
}

// ---- Events ----
// Written by event() (tail), sent by sendPendingEvent() (head), both from task context.

// Bursts of lines come faster than they leave (one a pass of the main loop, each after the last has gone). In SDRAM:
// test builds only.
constexpr uint32_t kEventQueueSize = 64;
static_assert((kEventQueueSize & (kEventQueueSize - 1)) == 0, "a power of two: % stays right as the counters wrap");
// A line holds its timestamp (12 chars) and the event. Longer than the Generative build's 192, for render_stats'
// fields on the window's work before renderAudio().
constexpr size_t kEventLength = 288;
PLACE_SDRAM_BSS char events[kEventQueueSize][kEventLength];
uint32_t eventHead = 0;
uint32_t eventTail = 0;
uint32_t eventsDropped = 0;
/// Dropped since the last line queued: test_events_dropped n=N marks the place in the log, queued as soon as there is
/// room (sendPendingEvent()), or before the next line that fits.
uint32_t droppedUnmarked = 0;

/// Writes the next free line, its timestamp and then `format` filled from `args`, and moves eventTail on. Its caller
/// has made sure there is room.
void queueLine(const char* format, va_list args) {
	char* line = events[eventTail % kEventQueueSize];
	int32_t prefix = snprintf(line, kEventLength, "%.4f: ", getSystemTime());
	vsnprintf(line + prefix, kEventLength - prefix, format, args);
	eventTail++;
}

void queueLinef(const char* format, ...) {
	va_list args;
	va_start(args, format);
	queueLine(format, args);
	va_end(args);
}

/// Queues test_events_dropped n=N for the lines dropped since the last mark. Its caller has made sure there is room.
void queueDropMark() {
	queueLinef("test_events_dropped n=%lu", static_cast<unsigned long>(droppedUnmarked));
	droppedUnmarked = 0;
}

} // namespace

void injectReceived(MIDICable& cable, uint8_t* data, int32_t len) {
	if (len < 4) {
		return;
	}
	uint8_t seq = data[2] & 0x7F;
	int32_t start = checkKey(data, len);
	if (start < 0) {
		sendStatus(cable, seq, Status::BadKey);
		return;
	}

	char line[kLineLength];
	int32_t lineLength = len - 1 - start; // drop the F7
	if (lineLength <= 0 || lineLength >= (int32_t)sizeof(line)) {
		sendStatus(cable, seq, Status::ParseError);
		return;
	}
	memcpy(line, data + start, lineLength);
	line[lineLength] = 0;

	Entry entry;
	const char* path = nullptr;
	if (!parseLine(line, &entry, &path)) {
		sendStatus(cable, seq, Status::ParseError);
		return;
	}
	if (queueDepth() >= kQueueCapacity || (songFile(entry.kind) && songLoadQueued)) {
		sendStatus(cable, seq, Status::QueueFull);
		return;
	}
	if (songFile(entry.kind)) {
		strcpy(songPath, path); // both are kLineLength
		songLoadQueued = true;
	}
	entry.arrived = getSystemTime();
	queue[queueTail % kQueueSize] = entry;
	queueTail++;
	sendStatus(cable, seq, Status::Queued);
}

namespace {

/// Actions in one direction of the undo log: BEFORE = undoable, AFTER = redoable.
uint32_t actionLogLength(TimeType time) {
	uint32_t count = 0;
	for (Action* action = actionLogger.firstAction[time]; action != nullptr; action = action->nextAction) {
		count++;
	}
	return count;
}

/// "report boot_dma": boot_dma running=<n> mask=<channels> (running or errored), then boot_dma_channel ch=... for each
/// of them. A channel counts if it was enabled or mid-transfer (EN, TACT), or had stopped on an error (ER, DER): a load
/// whose channel stopped on an error doesn't pass. END alone (a channel that finished) doesn't count.
void reportBootDma() {
	// Every line fits in the event queue, also with a few others already queued
	static_assert(kEventQueueSize >= 2 * (1 + NUM_DMA_CHANNELS));
	constexpr uint32_t kCounted = DMAC0_CHSTAT_n_EN | DMAC0_CHSTAT_n_TACT | DMAC0_CHSTAT_n_ER | DMAC0_CHSTAT_n_DER;
	uint32_t mask = 0;
	int32_t running = 0;
	for (int32_t ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
		if (dmaBootStates[ch].chstat & kCounted) {
			mask |= 1u << ch;
			running++;
		}
	}
	event("boot_dma running=%d mask=0x%04x", static_cast<int>(running), static_cast<unsigned>(mask));
	for (int32_t ch = 0; ch < NUM_DMA_CHANNELS; ch++) {
		const DmaBootState& b = dmaBootStates[ch];
		if (mask & (1u << ch)) {
			event("boot_dma_channel ch=%d chstat=0x%08x crla=0x%08x crsa=0x%08x crda=0x%08x", static_cast<int>(ch),
			      static_cast<unsigned>(b.chstat), static_cast<unsigned>(b.crla), static_cast<unsigned>(b.crsa),
			      static_cast<unsigned>(b.crda));
		}
	}
}

const char* recordingName() {
	switch (playbackHandler.recording) {
	case RecordingMode::OFF:
		return "off";
	case RecordingMode::NORMAL:
		return "normal";
	case RecordingMode::ARRANGEMENT:
		return "arrangement";
	}
	return "unknown";
}

} // namespace

void stateReceived(MIDICable& cable, uint8_t* data, int32_t len) {
	if (len < 4) {
		return;
	}
	uint8_t seq = data[2] & 0x7F;
	if (checkKey(data, len) < 0) {
		sendStatus(cable, seq, Status::BadKey);
		return;
	}

	UI* ui = getCurrentUI();
	RootUI* root = getRootUI();
	uint8_t reply[sizeof(kReplyHeader) + 2 + 480];
	size_t pos = sizeof(kReplyHeader);
	memcpy(reply, kReplyHeader, pos);
	reply[pos++] = kStateReply;
	reply[pos++] = seq;
	size_t room = sizeof(reply) - pos; // the F7 goes where snprintf puts its 0
	int32_t jsonLength = snprintf(
	    reinterpret_cast<char*>(reply + pos), room,
	    "{\"ui\":\"%s\",\"root_ui\":\"%s\",\"ui_mode\":%u,\"playing\":%s,\"bpm\":%.2f,\"swing\":%d,"
	    "\"voices\":%d,\"cpu_direness\":%d,\"sd_routine_lock\":%s,\"accessing_card\":%u,"
	    "\"inject_queue\":%u,\"event_queue\":%u,\"events_dropped\":%u,\"sample_timer\":%u,\"recording\":\"%s\","
	    "\"resampling\":%s,"
	    "\"undo_log\":%u,\"redo_log\":%u,\"reversion\":%s}",
	    ui ? ui->getUIName() : "none", root ? root->getUIName() : "none", static_cast<unsigned>(currentUIMode),
	    playbackHandler.isEitherClockActive() ? "true" : "false",
	    currentSong ? playbackHandler.calculateBPMForDisplay() : 0.0f, currentSong ? currentSong->swingAmount : 0,
	    static_cast<int>(AudioEngine::getNumVoices()), static_cast<int>(AudioEngine::cpuDireness),
	    sdRoutineLock ? "true" : "false", static_cast<unsigned>(currentlyAccessingCard),
	    static_cast<unsigned>(queueDepth() + (entryRunning() ? 1 : 0)), static_cast<unsigned>(eventTail - eventHead),
	    static_cast<unsigned>(eventsDropped), static_cast<unsigned>(AudioEngine::audioSampleTimer), recordingName(),
	    audioRecorder.isCurrentlyResampling() ? "true" : "false", static_cast<unsigned>(actionLogLength(BEFORE)),
	    static_cast<unsigned>(actionLogLength(AFTER)), actionLogger.allowedToDoReversion() ? "true" : "false");
	pos += std::min<int32_t>(jsonLength, room - 1);
	reply[pos++] = SysEx::SYSEX_END;
	cable.sendSysex(reply, pos);
}

namespace {

/// "load song PATH": loads the song file at PATH the way the boot song is loaded (setupStartupSong()): the current
/// song takes the path, the song browser opens on that file, and performLoad() swaps the song in. Sends
/// song_loaded with the time it took, or song_load_failed with why: busy (something is open over the root UI; nothing
/// changed), missing (no such file, nothing changed) or load (the browser's load failed and left another song).
void loadSong(const char* path) {
	if (getCurrentUI() != getRootUI()) {
		event("song_load_failed path=%s why=busy", path);
		return;
	}
	if (!StorageManager::fileExists(path)) {
		event("song_load_failed path=%s why=missing", path);
		return;
	}
	// A loaded song is named after its file, without the extension (Browser::setEnteredTextFromCurrentFilename()).
	const char* slash = strrchr(path, '/');
	const char* file = slash != nullptr ? slash + 1 : path;
	const char* dot = strrchr(file, '.');
	size_t stemLength = dot != nullptr ? dot - file : strlen(file);

	double start = getSystemTime();
	songLoading = true;
	currentSong->setSongFullPath(path);
	if (openUI(&loadSongUI)) {
		loadSongUI.performLoad();
	}
	songLoading = false;
	const char* name = currentSong->name.get();
	if (strlen(name) == stemLength && strncasecmp(name, file, stemLength) == 0) {
		long outputs = 0;
		long instances = 0;
		for (Output* out = currentSong->firstOutput; out != nullptr; out = out->next) {
			outputs++;
			instances += out->clipInstances.getNumElements();
		}
		event("song_loaded path=%s ms=%d outputs=%ld instances=%ld", path,
		      static_cast<int>((getSystemTime() - start) * 1000), outputs, instances);
	}
	else {
		event("song_load_failed path=%s why=load", path);
	}
}

/// "load synth|kit PATH" (seam S6): the preset file at PATH becomes the current Clip's Instrument, as stepping to it
/// with the select knob would (View::navigateThroughPresetsForInstrumentClip()): read fresh from the card with its
/// samples, it replaces the old Instrument in every Clip that plays it (Song::replaceInstrument()), and MIDI follow
/// (hold midi_setup) then plays it. A preset already in the song is loaded again, so every load starts from the file.
/// Sends preset_loaded with the time it took, or preset_load_failed with why: busy (as loadSong()), clip (the current
/// Clip isn't a synth or kit Clip), notes (synth to kit or back, with notes in the Clip or the Instrument: as the
/// browser, which keeps them), missing (no such file) or load (the file or its samples didn't load, with the error
/// number). Nothing changed on a failure. The path goes last: it may hold spaces.
void loadPreset(OutputType type, const char* path) {
	const char* kind = type == OutputType::KIT ? "kit" : "synth";
	InstrumentClip* clip = getCurrentInstrumentClip();
	Instrument* old = clip != nullptr ? static_cast<Instrument*>(clip->output) : nullptr;
	const char* why = nullptr;
	FilePointer file;
	if (getCurrentUI() != getRootUI()) {
		why = "busy";
	}
	else if (old == nullptr || (old->type != OutputType::SYNTH && old->type != OutputType::KIT)) {
		why = "clip";
	}
	else if (old->type != type && (!clip->isEmpty() || !old->isEmpty())) {
		why = "notes";
	}
	else if (!StorageManager::fileExists(path, &file)) {
		why = "missing";
	}
	if (why != nullptr) {
		event("preset_load_failed type=%s why=%s path=%s", kind, why, path);
		return;
	}
	// The Instrument is named after its file, without the extension, in the file's folder.
	const char* slash = strrchr(path, '/');
	const char* name = slash != nullptr ? slash + 1 : path;
	const char* dot = strrchr(name, '.');
	String dirPath;
	String presetName;
	dirPath.set(path, slash != nullptr ? slash - path : 0);
	presetName.set(name, dot != nullptr ? dot - name : -1);

	double start = getSystemTime();
	songLoading = true;
	Instrument* loaded = nullptr;
	Error error = StorageManager::loadInstrumentFromFile(currentSong, nullptr, type, false, &loaded, &file, &presetName,
	                                                     &dirPath);
	if (error == Error::NONE) {
		error = loaded->loadAllAudioFiles(true);
		if (error != Error::NONE) {
			currentSong->deleteOutput(loaded); // as LoadInstrumentPresetUI::performLoad() does
		}
	}
	if (error != Error::NONE) {
		songLoading = false;
		event("preset_load_failed type=%s why=load error=%d path=%s", kind, static_cast<int>(error), path);
		return;
	}
	actionLogger.deleteAllLogs(); // can't undo past a new Instrument, as preset navigation
	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack = setupModelStackWithTimelineCounter(modelStackMemory, currentSong, clip);
	currentSong->replaceInstrument(old, loaded);
	if (type == OutputType::KIT) {
		clip->ensureScrollWithinKitBounds();
		static_cast<Kit*>(loaded)->selectedDrum = nullptr;
	}
	view.instrumentChanged(modelStack, loaded);
	currentSong->ensureAllInstrumentsHaveAClipOrBackedUpParamManager("E058", "H058");
	RootUI* root = getRootUI();
	if (root == &instrumentClipView || root == &automationView) {
		instrumentClipView.recalculateColours();
		uiNeedsRendering(root);
	}
	songLoading = false;
	event("preset_loaded type=%s ms=%d path=%s", kind, static_cast<int>((getSystemTime() - start) * 1000), path);
}

/// "midi S D1 D2" (seam S6): one MIDI message into the firmware's MIDI input as if it came from the DIN port, the call
/// its parser makes for a whole message (MidiEngine::checkIncomingSerialMidi()), so MIDI follow, MIDI thru and learned
/// inputs see it as they would. With no timestamp: a clock message counts from when it is taken.
void feedMidi(uint8_t status, int32_t data) {
	midiEngine.midiMessageReceived(MIDIDeviceManager::dinMIDIPorts, status >> 4, status & 0x0F, data & 0x7F,
	                               (data >> 8) & 0x7F, nullptr);
}

/// "report sample" (seam S8): the audio sample timer as the line is taken. Between renders that is the first sample
/// of the next one, so a note a "midi" line feeds at the same time starts on it.
void reportSample() {
	event("sample_timer sample=%lu", static_cast<unsigned long>(AudioEngine::audioSampleTimer));
}

/// "report render": the audio engine's renders since the last report, in any mode, then a new window starts.
/// render_stats renders=<renderAudio() calls> samples=<rendered> counts=<getSystemTicks() counts in renderAudio()>
/// ns_per_sample=<counts / samples, in ns> max_us=<the slowest render> culls=<voices culled for CPU> voices=<sounding
/// now> underruns=<audio routine entries after the TX ring ran dry> dire_renders=<renders with cpuDireness above 0,
/// which swaps in cheaper interpolation and oscillators> direness_max=<the highest>, as the 1.3 build's line, then the
/// rest of each window's work, before renderAudio(): tick_ns_per_sample=<the song tick, tickSongFinalizeWindows()>
/// pre_ns_per_sample=<DeferredNoteOns::sendWhatCanStart() and usb_audio::fillInputRing()> total_ns_per_sample=<the
/// three together> total_max_us=<the slowest window, the three together>. Send one to start a window: the first after
/// boot covers everything since.
void reportRender() {
	const TestPort::RenderTiming render = TestPort::renderTiming;
	TestPort::renderTiming = {};
	uint32_t renders = 0;
	for (uint32_t n : render.hist) {
		renders += n;
	}
	constexpr uint64_t kNsPerCount = 1'000'000'000;
	const uint64_t nsTotal = uint64_t{render.counts} * kNsPerCount / DELUGE_CLOCKS_PER;
	const auto nsPerSample = [&](uint64_t counts) {
		return static_cast<unsigned long>(render.samples > 0 ? counts * kNsPerCount / DELUGE_CLOCKS_PER / render.samples
		                                                     : 0);
	};
	event("render_stats renders=%lu samples=%lu counts=%lu ns_per_sample=%lu max_us=%lu culls=%lu voices=%ld "
	      "underruns=%lu dire_renders=%lu direness_max=%ld tick_ns_per_sample=%lu pre_ns_per_sample=%lu "
	      "total_ns_per_sample=%lu total_max_us=%lu",
	      static_cast<unsigned long>(renders), static_cast<unsigned long>(render.samples),
	      static_cast<unsigned long>(render.counts),
	      static_cast<unsigned long>(render.samples > 0 ? nsTotal / render.samples : 0),
	      static_cast<unsigned long>(render.maxCounts / (DELUGE_CLOCKS_PER / 1'000'000)),
	      static_cast<unsigned long>(render.culls), static_cast<long>(AudioEngine::getNumVoices()),
	      static_cast<unsigned long>(render.underruns), static_cast<unsigned long>(render.direRenders),
	      static_cast<long>(render.direnessMax), nsPerSample(render.tickCounts), nsPerSample(render.preCounts),
	      nsPerSample(uint64_t{render.counts} + render.tickCounts + render.preCounts),
	      static_cast<unsigned long>(render.totalMaxCounts / (DELUGE_CLOCKS_PER / 1'000'000)));
}

/// A "wait <ms>" taken under the sample clock, at the start of a render window: it ends ms * 44.1 samples (rounded)
/// later, and takeClockedEntries() ends a window there.
void startSampleWait(int32_t ms) {
	const uint32_t samples = (static_cast<uint32_t>(ms) * (kSampleRate / 100) + 5) / 10; // ms <= 60000: no overflow
	sampleDue = AudioEngine::audioSampleTimer + samples;
	sampleWaiting = samples != 0;
	checkLate = true;
}

/// The first clocked entry after a sample-clock wait: sample_late when it runs after the wait's due sample (its line
/// came in late, or something kept the queue from it then), so a capture can refuse the run.
void noteIfLate() {
	if (!checkLate) {
		return;
	}
	checkLate = false;
	if (AudioEngine::audioSampleTimer != sampleDue) {
		event("sample_late due=%lu at=%lu", static_cast<unsigned long>(sampleDue),
		      static_cast<unsigned long>(AudioEngine::audioSampleTimer));
	}
}

/// "save song <name>": saves the current song as SONGS/<name>.XML through the stock save UI, overwriting, as SAVE twice
/// with that name would, then sends song_saved name=... ms=..., or song_save_failed name=... why=busy|save (busy: in
/// something open over the root UI).
void saveSong(const char* name) {
	if (getCurrentUI() != getRootUI()) {
		event("song_save_failed name=%s why=busy", name);
		return;
	}
	double start = getSystemTime();
	songLoading = true;
	currentSong->name.set(name);
	currentSong->dirPath.set("SONGS");
	const bool saved = openUI(&saveSongUI) && saveSongUI.performSave(true);
	if (getCurrentUI() == &saveSongUI) {
		saveSongUI.close(); // performSave() closes it only on success
	}
	songLoading = false;
	if (saved) {
		// Where the save UI wrote it: it names the song after the file.
		event("song_saved name=%s ms=%d path=%s/%s.XML", name, static_cast<int>((getSystemTime() - start) * 1000),
		      currentSong->dirPath.get(), currentSong->name.get());
	}
	else {
		event("song_save_failed name=%s why=save", name);
	}
}

} // namespace

std::optional<HidEvent> takeHidEvent() {
	hidInFlight = false; // the last press's handler has returned without putting it back
	Taking guard;
	while (queueHead != queueTail) {
		if (entryRunning()) {
			return std::nullopt;
		}
		Entry entry = queue[queueHead % kQueueSize];
		if (songFile(entry.kind) && sdRoutineLock) {
			return std::nullopt; // the browser loads only outside the card routine
		}
		if (sampleClock && clocked(entry.kind)) {
			return std::nullopt; // the audio routine takes it, see takeClockedEntries()
		}
		queueHead++;
		checkLate = false; // only a clocked entry is due on the sample
		switch (entry.kind) {
		case Kind::Hid: {
			const double lag = getSystemTime() - std::max(entry.arrived, waitEnded);
			maxPressLag = std::max(maxPressLag, lag);
			presses += entry.amount != 0 ? 1 : 0;
			if (lag > kMaxPressLag) {
				event("input_late value=%u on=%d lag_ms=%d sd_lock=%d", static_cast<unsigned>(entry.index),
				      entry.amount != 0 ? 1 : 0, static_cast<int>(lag * 1000 + 0.5), sdRoutineLock ? 1 : 0);
			}
			uint32_t bit = 1u << (entry.index % 32);
			if (entry.amount != 0) {
				injectedHeld[entry.index / 32] |= bit;
				lastPressValue = entry.index;
				lastPressAt = AudioEngine::audioSampleTimer;
			}
			else {
				injectedHeld[entry.index / 32] &= ~bit;
			}
			hidInFlight = true;
			return HidEvent{entry.index, entry.amount};
		}

		case Kind::Wait:
			resumeAt = getSystemTime() + entry.amount / 1000.0;
			waitEnded = resumeAt;
			break;

		case Kind::ReportSample:
			reportSample();
			break;

		case Kind::ReportBootDma:
			reportBootDma();
			break;

		case Kind::ReportRender:
			reportRender();
			break;

		case Kind::ReportSidebar: {
			// What the sidebar pads show: PadLEDs::image is the frame last sent to them.
			int32_t lit = 0;
			for (int32_t y = 0; y < kDisplayHeight; y++) {
				for (int32_t x = kDisplayWidth; x < kDisplayWidth + kSideBarWidth; x++) {
					lit += PadLEDs::image[y][x] != deluge::gui::colours::black ? 1 : 0;
				}
			}
			event("pads_sidebar lit=%d", static_cast<int>(lit));
			break;
		}

		case Kind::ReportInput: {
			// Spec §12.10's bounds: a press within 20 ms, and a knob edge late by no more than a card wait.
			const bool ok = maxPressLag <= kMaxPressLag && maxGoldGap <= kGoldEdgeInterval + kMaxCardWait;
			event("input_lag ok=%s max_ms=%d presses=%d gold_gap_ms=%d", ok ? "yes" : "no",
			      static_cast<int>(maxPressLag * 1000 + 0.5), static_cast<int>(presses),
			      static_cast<int>(maxGoldGap * 1000 + 0.5));
			maxPressLag = 0;
			presses = 0;
			maxGoldGap = 0;
			break;
		}

		case Kind::SetHold:
			if (entry.index == kAllHolds) {
				for (const Hold& hold : kHolds) {
					hold.set(false);
				}
				break;
			}
			kHolds[entry.index].set(entry.amount != 0);
			break;

		case Kind::LoadSong:
			loadSong(songPath);
			songLoadQueued = false;
			return std::nullopt; // one load per call: let the main loop catch up after it

		case Kind::SaveSong:
			saveSong(songPath);
			songLoadQueued = false;
			return std::nullopt; // as a load: let the main loop catch up after it

		case Kind::LoadPreset:
			loadPreset(static_cast<OutputType>(entry.index), songPath);
			songLoadQueued = false;
			return std::nullopt; // as a song load: let the main loop catch up after it

		case Kind::Midi:
			feedMidi(entry.index, entry.amount);
			break;

		case Kind::Encoder:
		case Kind::FastGold:
			busyEncoder = entry.index;
			if (entry.index < encoders::kNumFunctionEncoders) {
				encoders::functionEncoderAt(entry.index).restore(entry.amount);
			}
			else {
				goldEdgesLeft = entry.amount * kEdgesPerGoldDetent;
				goldFast = entry.kind == Kind::FastGold;
				lastGoldEdgeAt = 0; // a new turn: its first edge has no gap
			}
			unblockTask(encoders::EncoderTaskID);
			break;
		}
	}
	return std::nullopt;
}

void putBackHidEvent() {
	event("input_deferred value=%u", static_cast<unsigned>(queue[(queueHead - 1) % kQueueSize].index));
	queueHead--;
	hidInFlight = false;
}

size_t takeClockedEntries(size_t numSamples) {
	// Not while an entry is being acted on (this can run inside a card read), nor while a press's handler may still
	// put it back: putBackHidEvent() puts it in the slot before the queue's head.
	if (sampleClock && taking == 0 && !hidInFlight) {
		Taking guard;
		while (queueHead != queueTail && !entryRunning()) {
			const Entry entry = queue[queueHead % kQueueSize];
			if (!clocked(entry.kind)) {
				break; // the buttons task's: it takes it once any wait before it has ended
			}
			queueHead++;
			noteIfLate();
			switch (entry.kind) {
			case Kind::Wait:
				startSampleWait(entry.amount);
				break;
			case Kind::Midi:
				feedMidi(entry.index, entry.amount);
				break;
			case Kind::ReportSample:
				reportSample();
				break;
			default:
				break;
			}
		}
	}
	if (sampleWaitRunning()) {
		numSamples = std::min<size_t>(numSamples, sampleDue - AudioEngine::audioSampleTimer);
	}
	return numSamples;
}

bool holdingInjectedPresses() {
	for (uint32_t word : injectedHeld) {
		if (word != 0) {
			return true;
		}
	}
	return false;
}

void feedEncoderEdges() {
	if (goldEdgesLeft == 0 || busyEncoder < (int32_t)encoders::kNumFunctionEncoders) {
		return;
	}
	auto& encoder = goldEncoder(busyEncoder);
	// One edge per take, slow enough to stay clear of the acceleration: one edit per edge. A fast turn instead
	// feeds a whole detent per take, as a quick hardware turn batches its edges, with the acceleration reset so the
	// batch reads as a turn's first at 1x: one edit of kEdgesPerGoldDetent steps per detent.
	double now = getSystemTime();
	if (!encoder.pending() && (goldFast || now >= nextGoldEdgeAt)) {
		const int8_t edge =
		    static_cast<int8_t>(goldFast ? std::clamp(goldEdgesLeft, -kEdgesPerGoldDetent, kEdgesPerGoldDetent)
		                                 : (goldEdgesLeft > 0 ? 1 : -1));
		if (goldFast) {
			encoder.resetAcceleration();
		}
		if (lastGoldEdgeAt > 0) {
			maxGoldGap = std::max(maxGoldGap, now - lastGoldEdgeAt);
		}
		lastGoldEdgeAt = now;
		encoder.apply_edges(edge);
		goldEdgesLeft -= edge;
		nextGoldEdgeAt = now + kGoldEdgeInterval;
	}
}

int32_t injectedHoldMs(uint8_t value) {
	if (value != lastPressValue || (injectedHeld[value / 32] & (1u << (value % 32))) == 0) {
		return -1;
	}
	return samplesToMs(AudioEngine::audioSampleTimer - lastPressAt);
}

int32_t samplesToMs(uint32_t samples) {
	return static_cast<int32_t>(static_cast<uint64_t>(samples) * 1000 / kSampleRate);
}

bool cardRoutineHeld() {
	return holdingCardRoutine;
}

void event(const char* format, ...) {
	if (Debug::midiDebugCable == nullptr) {
		return;
	}
	// Room for this line, and for the mark before it when lines were dropped.
	if (eventTail - eventHead + (droppedUnmarked > 0 ? 1 : 0) >= kEventQueueSize) {
		eventsDropped++;
		droppedUnmarked++;
		return;
	}
	if (droppedUnmarked > 0) {
		queueDropMark();
	}
	va_list args;
	va_start(args, format);
	queueLine(format, args);
	va_end(args);
}

void sendPendingEvent() {
	// No cable: logging is off, so drop what's queued and any drop count, or the next session starts with a stale mark.
	if (Debug::midiDebugCable == nullptr) {
		eventHead = eventTail;
		droppedUnmarked = 0;
		return;
	}
	// Drops at the end of a burst, with no line after them, still get their mark once a line has left.
	if (droppedUnmarked > 0 && eventTail - eventHead < kEventQueueSize) {
		queueDropMark();
	}
	if (eventHead == eventTail) {
		return;
	}
	// Bursts overflow the USB and DIN sysex buffers, which drop what doesn't fit. So one line at a time, each after
	// the previous one has left.
	if (midiEngine.anythingInOutputBuffer()) {
		midiEngine.flushMIDI();
		return;
	}
	Debug::sysexDebugPrint(*Debug::midiDebugCable, events[eventHead % kEventQueueSize], true, kEventCategory);
	midiEngine.flushMIDI();
	eventHead++;
}

} // namespace TestPort

#endif // ENABLE_SYSEX_TEST
