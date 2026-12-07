/*
 * Copyright © 2026 Lars Johansson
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

// The Perform driver's firmware adapter (spec §2.5): it owns the Generator blocks, the steering queue and the
// portable driver for as long as Perform is entered, runs them from the Session tick (F1, spec §12.1), and plays
// their events into the roster's Outputs with sendNote and noteOnPreKitArp.

#pragma once

#include "definitions_cxx.hpp"
#include "generative/core/generator.h"
#include "generative/core/recipe.h"
#include "generative/core/steering.h"
#include "generative/core/steering_log.h"
#include "generative/core/variants.h"
#include "generative/firmware/current_recipe.h"
#include "generative/firmware/entry_source.h"
#include "generative/firmware/log_header.h"
#include "generative/firmware/perform_song.h"
#include "generative/firmware/transitions.h"
#include "generative/perform/capture.h"
#include "generative/perform/clip_page.h"
#include "generative/perform/keyboard_page.h"
#include "generative/perform/perform_driver.h"
#include "generative/perform/perform_steering.h"
#include "generative/perform/press_outcome.h"
#include "generative/runner/runner.h"
#include <cstddef>
#include <cstdint>

class ModelStackWithAutoParam;
class Song;

namespace deluge::generative::firmware {

class EntryJob;
class FreeJob;
class LeaveJob;
class SoundJob;
class SoundSwaps;
class TransitionJob;
class Transitions;

/// Plays events into the roster's Outputs, building a ModelStack per call.
class OutputSink final : public perform::NoteSink {
public:
	void play(const Event& event) override;
	/// Writes the song tempo without logging an undo action (spec §12.7). Never under an external clock, which owns it.
	void setTempo(int32_t tempo) override;
	void setSwing(int32_t amount) override;
	/// After every jump: allNotesOff(), the safety net (spec §12.5).
	void jumped() override { allNotesOff(); }
	/// A sample's length at the system rate, for a lane row that plays one to its end (spec §9.5): 0 for a synth row.
	int32_t sampleMicros(const Event& noteOn) override;
	int32_t fallbackMicros(const Event& noteOn) override;
	/// Under an external clock the master owns tempo, and setTempo() writes nothing (spec §9.7, §12.7).
	bool tempoFollowsMaster() override;
	/// A transition's new roster plays from here (spec §12.9): `roster` becomes `outgoing`, and the incoming roster
	/// takes its place.
	void transitionStarts(int32_t startTick) override;
	/// The transition's command landed, or the core dropped it: the lifecycle's phase follows (spec §12.9).
	void transitionLanded() override;
	void transitionDropped() override;
	/// The outgoing instance's note-offs and late hits, for the outgoing roster.
	void playOutgoing(const Event& event) override;
	/// The outgoing roster has had its last note-off: it retires.
	void outgoingDrained() override;
	/// A stop or jump cut its Throws short: its Space goes home (spec §11.4).
	void outgoingThrowsCut() override;
	/// Test builds time the piece's opening from here, with its header.
	void pieceOpening() override;
	/// Each part's MIDI route as the playing roster was built (spec §10.8, §17.2).
	[[nodiscard]] PartMidiRoutes pieceMidiRoutes() const override;
	/// The sound-control CC map when the piece opens (spec §10.8, §17.2).
	[[nodiscard]] MidiCcMap pieceMidiCcs() const override;
	/// The piece's header: the Current Recipe's picks, and the params of the song and of each part edited since they
	/// loaded (spec §17.2).
	void logPieceHeader(SteeringLog& log) override;
	/// A re-roll's new picks, from its waiting sound (spec §17.2).
	void logSoundPaths(SteeringLog& log, int32_t step, uint8_t part, uint8_t token) override;
	/// Non-param sound-editor setting edits queued since the step before (spec §17.2).
	void logSettings(SteeringLog& log, int32_t step) override;
	/// A restart reached its line (spec §13.2): the adapter starts the piece again (PerformAdapter::restartPiece()).
	void restartPiece(Generator& generator) override;
	/// The safety net after a flush: every voice on every part's Output released. Tails ring out (spec §12.5).
	void allNotesOff();

	Roster roster;
	/// After a transition's start step, until the outgoing instance has drained: the roster it plays.
	Roster outgoing;
	/// A live ramp's length: one unswung 16th in the song's internal ticks, at its magnitude now (spec §11.7).
	int32_t rampTicks = kTicksPerStep;
#if ENABLE_SYSEX_TEST
	uint32_t outgoingSpaces =
	    0; ///< The outgoing roster's Throw Space changes since its start step, for its drain event.
#endif
	/// The last Section event played, for the OLED.
	SectionKind section = SectionKind::Intro;
	uint16_t occurrence = 0;
	int32_t sectionTick = 0; ///< Where it started, in Generator ticks.
	bool sectionKnown = false;
#if ENABLE_SYSEX_TEST
	/// Test builds: note-ons played from tick `fillFrom` up to `fillTo`, while a held fill played (gen_fill_notes).
	int32_t fillFrom = INT32_MAX;
	int32_t fillTo = INT32_MAX;
	int32_t fillKicks = 0;
	int32_t fillPitched = 0;
	int32_t fillDrums = 0;
	/// Test builds: the audio sample time the Riser's note-on played at (0: none sounding), and its sample's length.
	uint32_t riserOnSampleTime = 0;
	int32_t riserSampleMicros = 0;
	/// Test builds: the part `sound` plays in (a synth part's Output, or one of a Kit part's drums), by its name in
	/// `genre`, the roster's; "outgoing" for the transition's outgoing roster, "other" for any other Sound.
	[[nodiscard]] const char* partName(const Sound* sound, const Genre* genre) const;
#endif
	/// Plays `event`'s note on, or its note off, on `part`'s Output (its lane's drum on a Kit), in Perform's song.
	/// The preset preview's audition note goes through it too, on an Output no roster holds (spec §13.3).
	static void playNote(const PartOutput& part, const Event& event, bool on);

private:
	void note(const Roster& parts, const Event& event, bool on);
#if ENABLE_SYSEX_TEST
	/// Test builds: gen_riser_on and gen_riser, how close a Riser's sample ended to its note-off (the Drop).
	void reportRiserTiming(const Event& event);
#endif
	static void allNotesOff(const Roster& parts);
};

/// The steering's firmware adapter (perform/perform_steering.h): the Current Recipe, the transition's phase, the
/// song, MIDI feedback, the tick's wake and the test port. Its presses are the view's, the menus' and MIDI's.
class Steering final : public perform::PerformSteering<Steering> {
private:
	friend class perform::PerformSteering<Steering>;
	[[nodiscard]] perform::PerformDriver& driver() const;
	[[nodiscard]] perform::NoteSink& sink() const;
	[[nodiscard]] Recipe& recipe() const { return currentRecipe.recipe; }
	[[nodiscard]] uint32_t& seed() const { return currentRecipe.seed; }
	[[nodiscard]] Takes& takes() const { return currentRecipe.takes; }
	[[nodiscard]] bool changePending() const;
	void glideStarted();
	void swingIntervalChanged(int32_t interval);
	void keyChanged(Key key);
	void macroCentreMoved(Macro macro);
#if ENABLE_SYSEX_TEST
	void takeSetStopped(int32_t part, int32_t take);
	void keySet(Key key, perform::KeySet how);
	void fillPressed(int32_t value);
#else
	void takeSetStopped(int32_t /*part*/, int32_t /*take*/) {}
	void keySet(Key /*key*/, perform::KeySet /*how*/) {}
	void fillPressed(int32_t /*value*/) {}
#endif
};

/// Perform entry ended, in the job's task. On Done, Perform's song is current and stopped, and the caller opens the
/// Perform view; otherwise the player's song is untouched, and `error` says why on Failed.
using EntryEnded = void (*)(JobOutcome outcome, Error error);
/// Leaving ended, in the job's task. On Done a new blank song is current, in session view. Otherwise (the job's task
/// couldn't start) Perform's song is still current and Perform carries on.
using LeaveEnded = void (*)(JobOutcome outcome);

class PerformAdapter {
public:
	/// Builds Perform's song from the Current Recipe as a modal runner job (spec §14.3, §12.10): privately while the
	/// player's song plays, then swapped in stopped with the Generator blocks allocated. For a genre the job first
	/// rolls a fresh Current Recipe (its sound picks read the card); for a file it first loads the file into the
	/// Current Recipe, re-rolling missing sounds (CurrentRecipe::load()). Once rolled or loaded, it stays the Current
	/// Recipe whatever happens after. A cancel before the swap, or a card error, leaves the player's song untouched,
	/// and a card error in the roll or the load leaves the Current Recipe as it was.
	/// @return false, with nothing started and the Current Recipe unchanged, if the runner is busy, or if the source is
	/// the Current Recipe and none exists.
	bool beginEntry(const EntrySource& source, EntryEnded ended);
	/// LEAVE (spec §13.8): stops the transport and the piece at once, cancels the runner's work, and tears Perform's
	/// song and the Generator blocks down as a runner job of its own, which ends on a new blank song.
	///
	/// `keep` is the leave menu's choice (spec §13.8). If it keeps a piece, the steering log outlives the teardown,
	/// and Capture builds the kept pieces behind it (spec §17.7): beginCapture(), which frees the log when done.
	void leave(LeaveEnded ended, perform::LeaveOption keep = perform::LeaveOption::Nothing);
	/// The jobs beginEntry() and leave() submit, for the modal screen over them (GenerativeModalUI::open()).
	[[nodiscard]] const Job& entryJob() const;
	[[nodiscard]] const Job& leaveJob() const;
	[[nodiscard]] bool active() const { return generator_ != nullptr; }
	/// Between LEAVE and the teardown's start: the tick plays nothing, and a teardown that can't start undoes it. Read
	/// by the working animation's rule too (working_animation.h).
	[[nodiscard]] bool leaving() const { return steering_.leaving(); }

	/// F1: called from Session::doTickForward with the swung tick count since playback started.
	/// @return Song ticks until it next needs a call.
	int32_t tick(int32_t swungTick);
	/// The transport stopped: flush and release every note (spec §12.5).
	void playbackEnded();

	// ---- Transport (spec §13.2, §12.4) ----

	/// F14: the panel's PLAY under Perform, with SHIFT as `groove`. From stop it starts the next piece, in Groove with
	/// SHIFT, unless a transition that commits when loaded still preloads: then playback starts once it has loaded,
	/// and PLAY again cancels that (spec §12.10). Playing, it stops, as stock PLAY does.
	/// X held (CROSS SCREEN with accessibility shortcuts, as stock's restart shortcut) makes it pressRestart().
	void pressPlay(bool groove);
	/// X+PLAY, or RESTART ▸ AS IT IS (spec §13.2): playing, the piece starts again at the next bar line from the
	/// Current Recipe as it is then (pressed again while it waits, it cancels); stopped, it is PLAY. Shows its popup:
	/// RESTART, RESTART CANCELLED, or why it was refused (CHANGE PENDING while a transition is pending).
	void pressRestart();

	// ---- Capture marks (spec §17.4) ----

	/// RECORD or MIDI RECORD (F9, F10): the current piece's mark, toggled at once, playing or stopped (the last
	/// piece). A refusal shows its popup: LOG FULL, or NOTHING PLAYED before any piece.
	perform::MarkOutcome pressMark();
	/// A CAPTURE menu row: piece `piece`'s mark, toggled.
	perform::MarkOutcome pressMark(int32_t piece);
	[[nodiscard]] perform::CaptureStatus captureStatus() const { return perform::captureStatus(log_); }

	/// Counts the restarts that reached their line: the view returns the Arc map to now when it changes.
	[[nodiscard]] uint32_t restarts() const { return restarts_; }
	/// A song position pointer while following an external clock: the next tick is a jump to `songTick` (spec §12.4).
	void songPositionPointer(int32_t songTick);

	/// The steering presses and edits (spec §2.6): the view, the menus and MIDI press them here.
	[[nodiscard]] Steering& steering() { return steering_; }
	/// The piece playing, for the sidebar's and status line's queries (spec §2.8); nullptr when stopped.
	[[nodiscard]] const Generator* playingGenerator() const {
		return active() && driver_.running() ? generator_ : nullptr;
	}

	// ---- Homes (spec §11.6) ----

	/// F3: the player set the param `stack` addresses to `value`, from a knob, a fader, the sound editor or MIDI.
	/// While a piece plays, a param a sound control moves gets a new home, logged at the next undecided step.
	void playerEdited(const ModelStackWithAutoParam& stack, int32_t value);

	/// What a piece's header snapshots (spec §17.2, H13 option A): the parts whose Output was edited since it loaded,
	/// and whether the song's params were. Set by any player edit, playing or stopped.
	[[nodiscard]] EditedOutputs editedOutputs() const { return edited_; }
	/// Part `part`'s Output loaded, or swapped in by a re-roll: its params and settings are its preset's.
	void outputLoaded(int32_t part);
	/// Replaces the edited marks with AS IT BEGAN's header snapshot marks (no stale bits survive a rebuild).
	void outputsEdited(EditedOutputs edited) { edited_ = edited; }
	/// Bounded per-frame poll for non-param sound-editor setting edits (from PerformView::graphicsRoutine()).
	void pollSettings(int32_t focusedPart);

	// For the Perform view.
	[[nodiscard]] bool playing() const { return driver_.running(); }
	/// Generator ticks since step 0's grid line, while playing.
	[[nodiscard]] int32_t clock() const { return driver_.clock(); }
	[[nodiscard]] const OutputSink& output() const { return sink_; }
	/// The pieces played since Perform was entered (spec §17.2, §17.3): empty once it is left.
	[[nodiscard]] const SteeringLog& steeringLog() const { return log_; }
	/// Capture (spec §17.7): the log a leave that keeps pieces left alive past the teardown, until freeLog().
	[[nodiscard]] SteeringLog& keptLog() { return log_; }
	[[nodiscard]] bool logKept() const { return keepLog_; }
	/// Capture is done with the log: its buffer goes.
	void freeLog();
	/// The phrases heard in the piece playing, for the SONG page's played columns (spec §2.8).
	[[nodiscard]] const perform::PhraseHistory& history() const { return driver_.history(); }

	// ---- For a transition (transitions.cpp, spec §12.9) ----

	/// The Perform driver: it plays the piece, and a transition's two instances (spec §12.9). The steering's too.
	[[nodiscard]] perform::PerformDriver& driver() { return driver_; }
	/// Where the driver's notes, tempo and transition callbacks go: the rosters' Outputs. The steering's too.
	[[nodiscard]] perform::NoteSink& noteSink() { return sink_; }
	/// Starts playback from stop, the next piece in Groove with `groove`, as the panel's PLAY does.
	void startPlayback(bool groove);
	/// The Generator block not playing: a transition's incoming instance starts in it (spec §12.9).
	[[nodiscard]] Generator& idleGenerator() { return *idleBlock(); }
	/// A transition's start step, in the tick: the roster playing becomes the outgoing one, and `incoming` (emptied)
	/// plays, from the instance started in the idle block. `pending` is handed over to the Current Recipe
	/// (PerformSteering::handOver()), then the instance starts as at a start: a FILL still held reaches it (spec §8.7).
	void incomingStarts(Roster& incoming, const perform::PendingRecipe& pending);
	/// A stop commits a transition: the roster that played retires, `capSamples` at most, `incoming` (emptied) takes
	/// its place, and `pending` is handed over with the song's tempo, swing, swing interval and key
	/// (PerformSteering::takeOverStopped()). Can run in the tick (Transitions::commitStopped()).
	void incomingCommits(Roster& incoming, const perform::PendingRecipe& pending, uint32_t capSamples);
	/// Perform is being left with a pending Recipe rolled: it is handed over (PerformSteering::handOver()), so Compose
	/// sees it. Nothing plays it; its roster goes with Perform's song (Transitions::preloadEnded()).
	void pendingCommitsOnLeave(const perform::PendingRecipe& pending);
	/// The outgoing roster has drained: it retires, `capSamples` at most.
	void retireOutgoing(uint32_t capSamples);

private:
	friend class EntryJob;
	friend class FreeJob;
	friend class LeaveJob;
	friend class SoundJob;
	friend class PresetPreview;
	friend class PresetPreviewJob;
	friend class SoundSwaps;
	friend class RestartBegan;
	friend class BeganJob;
	friend class TransitionJob;
	friend class OutputSink;

	/// Whether the next piece starts in Groove, with no Intro: the panel's SHIFT+PLAY sets it just before playback
	/// starts, and clears it if nothing started. A start takes it up and clears it.
	void setStartInGroove(bool groove) { startInGroove_ = groove; }
	/// pressPlay() without the restart shortcut.
	void playOrStop(bool groove);
	void startPiece(int32_t swungTick, int32_t magnitude);
	/// What every new piece reads once its Generator has started: the controls' homes, the Section shown.
	void pieceBegins();
	/// A restart's line, from the sink (spec §13.2): every voice is released, the first run's sounds go home and its
	/// waiting swaps are dropped, then `generator` starts again from the Current Recipe (AS IT IS).
	void restartPiece(Generator& generator);
	/// Once per bar under an external clock: the Recipe tempo tracks it, rounded to a whole BPM (spec §13.7).
	void sampleExternalTempo();
	void stopPiece();
#if ENABLE_SYSEX_TEST
	/// gen_log: the steering log's use, at a phrase line or a stop.
	void reportLog(bool stopped) const;
#else
	void reportLog(bool /*stopped*/) const {}
#endif
	/// A Generator instance plays from its step 0, at a start or a transition's start step: the steering sends again
	/// what the new one has cleared (a FILL or a KEYBOARD fader still held), and the step counters start again.
	void instanceStarts();
	/// The steps counted from the playing instance's step 0 start again: a transition's new roster counts its own.
	void restartStepCounters();
	/// A transition's `incoming` roster plays (for `genre`), and is emptied.
	void takeRoster(Roster& incoming, const Genre* genre);
	/// The Generator block not playing: a transition's incoming instance starts in it (spec §12.9).
	[[nodiscard]] Generator* idleBlock() const { return blocks_[0] == generator_ ? blocks_[1] : blocks_[0]; }
	Error allocateBlocks();
	void freeBlocks();
	/// Swaps Perform's built song in, stopped (spec §14.3).
	void swapIn(Song* song, const Roster& roster);
	/// Bitmask of stock MIDI channels (0..15) routed in the playing and outgoing rosters; when `ccOnly`, only parts
	/// that send sound-control CCs (pitched + Drums).
	[[nodiscard]] uint16_t routedMidiChannels(bool ccOnly = false) const;
	/// Forgets Perform's song, roster and Generator, as the teardown starts.
	void dropSong();
	/// The teardown's task couldn't start: Perform's song is still whole and current, and Perform carries on.
	void undoLeave() {
		keepLog_ = false;
		leaveMidiChannels_ = 0;
		leaveMidiCcChannels_ = 0;
		steering_.undoLeave();
	}

	/// Perform allocates two blocks on entry, because a transition overlaps two instances (spec §2.1, §12.9). They
	/// alternate: each transition's new roster starts in the one not playing.
	Generator* blocks_[2] = {};
	Generator* generator_ = nullptr;
	/// Perform's song, from the swap to the leave: the tick plays only while it is current.
	Song* song_ = nullptr;
	/// Whether an external Start's magnitude matching was running at the last tick.
	bool matchingBefore_ = false;
	bool startInGroove_ = false;
	/// The piece ended at its Outro's end and stopped the transport; nothing starts until playback ends.
	bool pieceEnded_ = false;
	/// A mid-play song position pointer waiting for the next tick, and where the master went.
	bool positionPending_ = false;
	/// The steering queue (its first member), and every press and edit. Offset 20 is baked into
	/// Generator::decideNextStep()'s code, which addresses the queue from a constant: an offset that needs a longer
	/// instruction grows the step's code (see implementation-notes/core.md).
	Steering steering_;
	perform::PerformDriver driver_;
	OutputSink sink_;
	/// After sink_, where sink_.roster stays an odd 4 bytes from Transitions' incoming one (the static_assert in
	/// incomingStarts()): the driver's size moves that (PhraseHistory grew by 20 B when kMaxParts rose to 7).
	int32_t lastSwungTick_ = 0;
	/// The song's tick magnitude at the last tick: an external clock can change it (spec §12.3).
	int32_t magnitude_ = 0;
	int32_t positionTick_ = 0;
	/// The next step whose decision samples the external clock's tempo: each bar line.
	int32_t nextTempoSample_ = 0;
	/// The steering log, over its 16 KB SDRAM buffer from entry to the teardown, its pieces on the card (spec §17.2).
	uint8_t* logBuffer_ = nullptr;
	/// Each block's copy of its genre with a Recipe's variants applied (spec §3.6), allocated beside it on entry:
	/// outside the block, so it doesn't count against H18 (spec §20). Here, past steering_ and sink_, whose offsets
	/// the step's code bakes in.
	ResolvedGenre* resolved_[2] = {};
	SteeringLog log_;
	uint32_t restarts_ = 0;
	/// A leave kept pieces: freeBlocks() leaves the log for Capture (spec §17.7).
	bool keepLog_ = false;
	/// Which Outputs' params were edited since they loaded (spec §17.2's header snapshot).
	EditedOutputs edited_;
	/// Routed MIDI channels (bitmask 0..15) snapshotted at leave() before playback stop may commit a queued
	/// transition, so dropSong() sends All Notes Off (CC 123) once per routed channel (spec §10.8).
	uint16_t leaveMidiChannels_ = 0;
	/// Routed MIDI channels with sound controls (pitched + Drums) snapshotted at leave(), so dropSong() resets each
	/// mapped CC to 64 once before CC 123 (spec §10.8).
	uint16_t leaveMidiCcChannels_ = 0;
#if ENABLE_SYSEX_TEST
	/// H2 (spec §20): the next step at which the live ramps' cost is reported.
	int32_t nextH2Report_ = 0;
	/// The next phrase line the gen_phrase test event reports, once the Generator has decided past it.
	int32_t nextPhraseReport_ = 0;
	/// The last step whose decision "hold stress" ramped every param on.
	int32_t stressStep_ = -1;
	/// The held fill entry the last tick saw the Generator play, for the gen_fill test event.
	int32_t fillShown_ = -1;
	/// The macros the last tick saw the Generator play, for the gen_macro_landed test event.
	Macros macrosShown_;
	/// The Part biases the last tick saw the Generator play, for the gen_bias_landed test event.
	PartBiases biasShown_;
	/// The punch-ins the last tick saw the Generator play, for the gen_punch_landed test event.
	PunchIns punchesShown_;
#endif
};

extern PerformAdapter performAdapter;

inline perform::PerformDriver& Steering::driver() const {
	return performAdapter.driver();
}
inline perform::NoteSink& Steering::sink() const {
	return performAdapter.noteSink();
}
inline bool Steering::changePending() const {
	return transitions.pending();
}

} // namespace deluge::generative::firmware
