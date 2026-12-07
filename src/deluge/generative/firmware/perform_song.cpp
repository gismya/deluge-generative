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

#include "generative/firmware/perform_song.h"
#include "generative/core/genre.h"
#include "generative/core/lane_names.h"
#include "generative/core/palette.h"
#include "generative/core/sound_settings.h"
#include "generative/firmware/card_sounds.h"
#include "generative/firmware/retirements.h"
#include "generative/firmware/sound_controls.h"
#include "generative/perform/one_shot.h"
#include "generative/perform/riser_timing.h"
#include "gui/views/view.h"
#include "io/midi/midi_follow.h"
#include "io/midi/test_port.h"
#include "io/midi/test_port_render.h"
#include "memory/general_memory_allocator.h"
#include "model/clip/instrument_clip.h"
#include "model/drum/midi_drum.h"
#include "model/drum/non_audio_drum.h"
#include "model/fx/stutterer.h"
#include "model/global_effectable/global_effectable.h"
#include "model/instrument/kit.h"
#include "model/instrument/midi_instrument.h"
#include "model/model_stack.h"
#include "model/sample/sample.h"
#include "model/sample/sample_holder.h"
#include "model/song/song.h"
#include "modulation/params/param_manager.h"
#include "playback/mode/session.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "storage/audio/audio_file_holder.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/multi_range/multi_range.h"
#include "storage/storage_manager.h"
#include "util/d_string.h"
#include <algorithm>
#include <cstring>
#include <new>

namespace deluge::generative::firmware {

namespace {

/// A private song's Kits are built while another song is current, so their constructors took sync defaults from
/// that song. Set them as they would be for `song` (spec §10.4).
void applySyncDefaults(ModControllableAudio* modControllable, Song* song) {
	int32_t magnitude = song->insideWorldTickMagnitude + song->insideWorldTickMagnitudeOffsetFromBPM;
	modControllable->delay.syncLevel = static_cast<SyncLevel>(8 - magnitude);
	modControllable->sidechain.syncLevel = static_cast<SyncLevel>(7 - magnitude);
}

/// Splits "SYNTHS/165 Acid Arp.XML" into folder and name, as the preset browser keeps them.
void splitPresetPath(const char* path, String* folder, String* name) {
	const char* slash = std::strrchr(path, '/');
	const char* base = slash ? slash + 1 : path;
	if (slash != nullptr) {
		folder->set(path, static_cast<int32_t>(slash - path));
	}
	const char* dot = std::strrchr(base, '.');
	name->set(base, dot ? static_cast<int32_t>(dot - base) : static_cast<int32_t>(std::strlen(base)));
}

/// Deletes an Output that was never linked into `song`'s Output list.
void deleteUnlinked(Song* song, Instrument* instrument) {
	instrument->prepareForHibernationOrDeletion();
	song->deleteOutput(instrument);
}

/// Gives `instrument` a name unique among `song`'s Outputs of its type and folder (spec §9.7, §17.6):
/// Song::readFromFile() matches each clip to its Output by (type, name, dirPath), so two Kits named "DRUMS" (a lane
/// swap or re-roll in Capture) or two Synths from the same preset would both claim the first Output and drop the
/// second's arranger clip instance on reload.
Error ensureUniqueInstrumentName(Song* song, Instrument* instrument) {
	if (song->getInstrumentFromPresetSlot(instrument->type, 0, 0, instrument->name.get(), instrument->dirPath.get(),
	                                      true)
	    == nullptr) {
		return Error::NONE;
	}
	String base;
	base.set(&instrument->name);
	for (int32_t n = 2;; n++) {
		String candidate;
		candidate.set(&base);
		Error error = candidate.concatenate(" ");
		if (error == Error::NONE) {
			error = candidate.concatenateInt(n);
		}
		if (error != Error::NONE) {
			return error;
		}
		if (song->getInstrumentFromPresetSlot(instrument->type, 0, 0, candidate.get(), instrument->dirPath.get(), true)
		    == nullptr) {
			instrument->name.set(&candidate);
			return Error::NONE;
		}
	}
}

/// Gives `instrument` its empty, always-active, looping 1-bar session clip and links both into `song` (spec §12.8).
/// On failure the instrument is deleted.
Error link(Song* song, Instrument* instrument, InstrumentClip** clipOut) {
	// MIDIInstrument::matchesPreset() compares only channel and suffix (never name), so ensureUniqueInstrumentName()
	// would loop forever on a MIDI_OUT track (spec §10.8); channel suffixes keep tracks on one channel distinct.
	if (instrument->type != OutputType::MIDI_OUT) {
		Error nameError = ensureUniqueInstrumentName(song, instrument);
		if (nameError != Error::NONE) {
			deleteUnlinked(song, instrument);
			return nameError;
		}
	}
	void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(InstrumentClip));
	if (memory == nullptr) {
		deleteUnlinked(song, instrument);
		return Error::INSUFFICIENT_RAM;
	}
	auto* clip = new (memory) InstrumentClip(song);
	clip->loopLength = song->getBarLength(); // before setAudioInstrument(), which trims the ParamManager to it
	clip->activeIfNoSolo = true;
	Error error = instrument->type == OutputType::MIDI_OUT ? clip->setNonAudioInstrument(instrument, song, nullptr)
	                                                       : clip->setAudioInstrument(instrument, song, true, nullptr);
	if (error != Error::NONE) {
		clip->~InstrumentClip();
		delugeDealloc(memory);
		deleteUnlinked(song, instrument);
		return error;
	}

	char modelStackMemory[MODEL_STACK_MAX_SIZE];
	ModelStackWithTimelineCounter* modelStack =
	    setupModelStackWithSong(modelStackMemory, song)->addTimelineCounter(clip);
	if (instrument->type == OutputType::KIT) {
		clip->setupAsNewKitClipIfNecessary(modelStack); // one NoteRow per drum, in drum order
	}
	// The Generator owns the notes: a preset's saved arp goes off (spec §10.6).
	clip->arpSettings.preset = ArpPreset::OFF;
	clip->arpSettings.mode = ArpMode::OFF;

	error = song->sessionClips.insertClipAtIndex(clip, song->sessionClips.getNumElements());
	if (error != Error::NONE) {
		song->deleteClipObject(clip, false, InstrumentRemoval::NONE);
		deleteUnlinked(song, instrument);
		return error;
	}
	song->addOutput(instrument, false);
	instrument->setActiveClip(modelStack, PgmChangeSend::NEVER);
	if (song == currentSong && playbackHandler.isEitherClockActive()) {
		// A sound re-roll links into the song playing: the clip joins the session where playback is now.
		session.reSyncClip(modelStack, true);
	}
	*clipOut = clip;
	return Error::NONE;
}

const char* sourceName(SoundSource source) {
	switch (source) {
	case SoundSource::Pick:
		return "pick";
	case SoundSource::Fallback:
		return "fallback";
	case SoundSource::DefaultSynth:
		return "default";
	case SoundSource::Silent:
		return "silent";
	case SoundSource::CardError:
		break;
	}
	return "card_error";
}

/// What every build step reads, and the count of sounds that fell back to nothing.
struct Build {
	Song* song;
	const SoundPicks& sounds;
	const Palette& palette;
	CardFolders& folders;
	/// The runner job's chunks: the build yields and checks for cancel after each Kit row and each Output.
	Chunks& chunks;
	/// Parts on the default synth and played lanes left silent: one warning covers them all (spec §10.1).
	int32_t missing = 0;
};

/// Frees a drum that never joined a Kit, with any ParamManager backed up for it.
void deleteLooseDrum(Song* song, SoundDrum* drum) {
	song->deleteBackedUpParamManagersForModControllable(drum);
	void* memory = dynamic_cast<void*>(drum);
	drum->~SoundDrum();
	delugeDealloc(memory);
}

/// What the firmware's loaders share: the last path tried, owned so it outlives the core's fallback chain, and the
/// error that stopped loading.
class CardLoader : public SoundLoader {
public:
	/// The error that stopped loading, for a CardError outcome.
	[[nodiscard]] Error stopError() const { return stopError_ != Error::NONE ? stopError_ : Error::SD_CARD; }
	[[nodiscard]] const char* lastPath() const { return path_.c_str(); }

protected:
	/// Starts a load of `path`. False if the path can't be held, which counts as a missing file.
	bool begin(const char* path) { return path_.set(path); }

	LoadOutcome fail(Error error) {
		LoadOutcome outcome = loadOutcome(error);
		if (outcome == LoadOutcome::CardError) {
			stopError_ = error;
		}
		return outcome;
	}

	/// Finds a preset on the card. Missing unless it is there; a card error if the card isn't.
	LoadOutcome findPreset(FilePointer* filePointer, String* folder, String* name) {
		if (cardErrorInjected()) {
			return fail(Error::SD_CARD);
		}
		if (!StorageManager::fileExists(path_.c_str(), filePointer)) {
			return fail(StorageManager::initSD() == Error::NONE ? Error::FILE_NOT_FOUND : Error::SD_CARD);
		}
		splitPresetPath(path_.c_str(), folder, name);
		return LoadOutcome::Loaded;
	}

private:
	SoundPath path_;
	Error stopError_ = Error::NONE;
};

/// Loads a Kit row's sound for the core's fallback chain (spec §10.2, §10.5): samples into the row's own sample
/// drum, and an FX lane's synth preset into a new drum that replaces it. Nothing is added to the Kit here.
class RowLoader final : public CardLoader {
public:
	RowLoader(Song* song, SoundDrum* sampleDrum) : song_(song), sampleDrum_(sampleDrum) {}

	LoadOutcome loadSample(const char* path) override {
		if (!begin(path)) {
			return LoadOutcome::Missing;
		}
		if (cardErrorInjected()) {
			return fail(Error::SD_CARD);
		}
		MultiRange* range = sampleDrum_->sources[0].getOrCreateFirstRange();
		if (range == nullptr) {
			return fail(Error::INSUFFICIENT_RAM);
		}
		// Not Source::setOscType(): it writes soundEditor state, and setupAsSample() already set the type.
		AudioFileHolder* holder = range->getAudioFileHolder();
		holder->setAudioFile(nullptr);
		Error error = holder->filePath.set(path);
		if (error != Error::NONE) {
			return fail(error);
		}
		// manuallySelected = false leaves the sample browser's last-path state alone (spec §10.4).
		error = holder->loadFile(false, false, true, CLUSTER_ENQUEUE);
		if (error == Error::NONE && holder->audioFile == nullptr) {
			error = Error::FILE_NOT_FOUND;
		}
		if (error != Error::NONE) {
			holder->filePath.clear(); // a silent row names no file
			return fail(error);
		}
		auto* sample = static_cast<Sample*>(holder->audioFile);
		sampleDrum_->sources[0].repeatMode =
		    perform::playsOut(sample->getLengthInMSec()) ? SampleRepeatMode::ONCE : SampleRepeatMode::CUT;
		return LoadOutcome::Loaded;
	}

	LoadOutcome loadPreset(const char* path) override {
		if (!begin(path)) {
			return LoadOutcome::Missing;
		}
		FilePointer filePointer;
		String folder;
		String name;
		LoadOutcome found = findPreset(&filePointer, &folder, &name);
		if (found != LoadOutcome::Loaded) {
			return found;
		}
		SoundDrum* drum = nullptr;
		Error error = StorageManager::loadSynthToDrum(song_, nullptr, true, &drum, &filePointer, &name, &folder);
		if (error == Error::NONE && drum == nullptr) {
			error = Error::FILE_CORRUPTED; // a close failure can report success with no drum
		}
		if (error != Error::NONE) {
			return fail(error);
		}
		// Loading backed up the drum's ParamManager in the song; the Kit clip takes it from there when it links.
		if (song_->getBackedUpParamManagerPreferablyWithClip(drum, nullptr) == nullptr) {
			deleteLooseDrum(song_, drum);
			return fail(Error::FILE_CORRUPTED);
		}
		drum->loadAllSamples(true);
		drum->path.set(&folder);
		drum->arpSettings.preset = ArpPreset::OFF; // the Generator owns the notes (spec §10.6)
		drum->arpSettings.mode = ArpMode::OFF;
		synthDrum_ = drum;
		return LoadOutcome::Loaded;
	}

	/// The synth drum an FX lane loaded, if any. The caller owns it.
	[[nodiscard]] SoundDrum* synthDrum() const { return synthDrum_; }

private:
	Song* song_;
	SoundDrum* sampleDrum_;
	SoundDrum* synthDrum_ = nullptr;
};

/// Whether `part` plays `lane`. Lanes it doesn't play keep their silent row and load nothing.
bool plays(const PartSpec& part, Lane lane) {
	return laneIndexOf(part, lane) >= 0;
}

/// A new sample drum with its params set up in `paramManager`, for a Kit row to load into.
Error newSampleDrum(ParamManagerForTimeline& paramManager, SoundDrum** out) {
	const Error error = paramManager.setupWithPatching();
	if (error != Error::NONE) {
		return error;
	}
	auto* drum = static_cast<SoundDrum*>(StorageManager::createNewDrum(DrumType::SOUND));
	if (drum == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	Sound::initParams(&paramManager);
	drum->setupAsSample(&paramManager);
	*out = drum;
	return Error::NONE;
}

/// Builds one Kit row: a sample drum, or for an FX lane with no sample a synth drum from a pack preset. The drum is
/// added to the Kit with its ParamManager backed up in the song. An FX lane's synth drum's control ranges go to
/// `rangesOut`.
Error buildRow(Build& build, Kit* kit, const PartSpec& part, Lane lane, Drum** rowOut, ControlRanges* rangesOut) {
	Song* song = build.song;
	ParamManagerForTimeline paramManager;
	SoundDrum* drum = nullptr;
	Error error = newSampleDrum(paramManager, &drum);
	if (error != Error::NONE) {
		return error;
	}

	RowLoader loader(song, drum);
	bool played = plays(part, lane);
	SoundLoad load;
	if (played) {
		load = loadLaneSound(build.palette, lane, build.sounds.lane[static_cast<int32_t>(lane)].c_str(), build.folders,
		                     loader);
		if (load.source == SoundSource::CardError) {
			deleteLooseDrum(song, drum);
			// A folder scan stops at a cancel too (spec §12.10).
			return build.folders.cancelled() ? Error::ABORTED_BY_USER : loader.stopError();
		}
		build.missing += load.warns() ? 1 : 0;
	}

	if (load.synth) {
		deleteLooseDrum(song, drum); // the preset's drum takes the row, with its own sync and settings as saved
		drum = loader.synthDrum();
		if (rangesOut != nullptr) { // only FX lanes load a synth (spec §10.5)
			*rangesOut = load.ranges;
		}
		// Loading backed up the preset drum's ParamManager already (RowLoader checked it is there).
#if ENABLE_SYSEX_TEST
		const int32_t savedTranspose = drum->transpose;
#endif
		applySoundSettings(*drum, *song->getBackedUpParamManagerPreferablyWithClip(drum, nullptr),
		                   laneSoundSettings(part, lane), *song);
		// An FX lane's synth keeps its saved transpose (spec §10.6).
		if (!previewBuild()) {
			TEST_EVENT("gen_sound_transpose %s %s saved=%ld played=%ld", part.name, laneName(lane),
			           static_cast<long>(savedTranspose), static_cast<long>(drum->transpose));
		}
	}
	else {
		applySyncDefaults(drum, song); // a sample row was built while another song was current (spec §10.4)
		applySoundSettings(*drum, paramManager, laneSoundSettings(part, lane), *song); // its delay setup after them
		song->backUpParamManager(drum, nullptr, &paramManager, true);
	}
#if ENABLE_SYSEX_TEST
	if (part.volume != 100) { // a Kit part's volume scales each row's knob (spec §10.6)
		if (!previewBuild()) {
			TEST_EVENT("gen_row_level %s %s volume=%d played=%ld", part.name, laneName(lane),
			           static_cast<int>(part.volume),
			           static_cast<long>(drum->paramFinalValues[params::GLOBAL_VOLUME_POST_FX - params::FIRST_GLOBAL]));
		}
	}
#endif
	kit->addDrum(drum); // the Kit owns it from here
	drum->drumName = laneName(lane);
	if (lane == Lane::Kick) {
		drum->sideChainSendLevel = INT32_MAX; // as the sample browser does for kicks (spec §10.4)
	}
#if ENABLE_SYSEX_TEST
	if (played && delaySetupOf(part, lane).on) {
		ParamManager* rowParams = song->getBackedUpParamManagerPreferablyWithClip(drum, nullptr);
		reportDelay(drum->delay, SoundControls::delayFeedback(*rowParams, false), part.name, laneName(lane));
	}
#endif
	if (played) {
		if (!previewBuild()) {
			TEST_EVENT("gen_sound %s %s %s mode=%d prio=%d %s", part.name, laneName(lane), sourceName(load.source),
			           static_cast<int>(drum->polyphonic), static_cast<int>(drum->voicePriority),
			           load.source == SoundSource::Silent ? "-" : loader.lastPath());
		}
	}
	*rowOut = drum;
	return Error::NONE;
}

/// Adds the FX Kit's fallback Riser row (spec §9.5, §10.5) when its Riser row plays a sample: the longest pack short
/// Riser shorter than it that the card has, which the driver plays in a Build the drawn one is longer than. With none
/// on the card it adds no row: the driver then plays no Riser in such a Build.
Error buildFallbackRiser(Build& build, Kit* kit, const PartSpec& part, PartOutput* out) {
	const int32_t drawn = sampleRowMicros(out->drums[laneRow(Lane::Riser)]);
	const perform::PackRiser* fallback = perform::fallbackFor(drawn);
	if (fallback == nullptr || !plays(part, Lane::Riser) || previewBuild()) {
		return Error::NONE;
	}
	Song* song = build.song;
	ParamManagerForTimeline paramManager;
	SoundDrum* drum = nullptr;
	Error error = newSampleDrum(paramManager, &drum);
	if (error != Error::NONE) {
		return error;
	}
	// The longest shorter one the card has: kPackRisers is longest first.
	RowLoader loader(song, drum);
	const perform::PackRiser* end = std::end(perform::kPackRisers);
	while (fallback != end && loader.loadSample(fallback->path) != LoadOutcome::Loaded) {
		fallback++;
	}
	if (fallback == end) {
		deleteLooseDrum(song, drum);
		TEST_EVENT("gen_riser_fallback none part=%s", part.name);
		return Error::NONE; // no fallback: a card without the pack
	}
	applySyncDefaults(drum, song);
	applySoundSettings(*drum, paramManager, laneSoundSettings(part, Lane::Riser), *song);
	song->backUpParamManager(drum, nullptr, &paramManager, true);
	kit->addDrum(drum); // the Kit owns it from here
	drum->drumName = "RISER FALLBACK";
	out->drums[perform::kRiserFallbackRow] = drum;
	TEST_EVENT("gen_riser_fallback loaded part=%s path=%s", part.name, fallback->path);
	return Error::NONE;
}

/// Assembles a Kit with one sound per lane (spec §10.2, §10.4): a row for every lane of its kind in the fixed order,
/// so laneRow() holds. Lanes the genre doesn't play, or with nothing loadable, are silent sample rows.
Error buildKit(Build& build, const PartSpec& part, PartOutput* out) {
	Song* song = build.song;
	ParamManagerForTimeline kitParamManager;
	Kit* kit = static_cast<Kit*>(StorageManager::createNewInstrument(OutputType::KIT, &kitParamManager));
	if (kit == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	kit->name.set(part.name);
	kit->dirPath.set("KITS");
	applySyncDefaults(kit, song);
	applyDelaySetup(kit->delay, part.delay, *song); // the kit's own, at kit level (spec §10.6)
#if ENABLE_SYSEX_TEST
	if (part.delay.on) {
		reportDelay(kit->delay, SoundControls::delayFeedback(kitParamManager, true), part.name, "-");
	}
#endif
	song->backUpParamManager(kit, nullptr, &kitParamManager, true);

	const bool fx = part.role == Role::FX;
	Error error = Error::NONE;
	for (int32_t row = 0; row < kitRows(fx) && error == Error::NONE; row++) {
		error = buildRow(build, kit, part, laneAtRow(fx, row), &out->drums[row], fx ? &out->ranges[row] : nullptr);
		// A row's loads (its fallback chain included) are one chunk; then the runner job yields (spec §12.10).
		if (error == Error::NONE && build.chunks.boundary()) {
			error = Error::ABORTED_BY_USER;
		}
	}
	if (fx && error == Error::NONE) {
		error = buildFallbackRiser(build, kit, part, out);
		if (error == Error::NONE && build.chunks.boundary()) {
			error = Error::ABORTED_BY_USER;
		}
	}
	if (error != Error::NONE) {
		deleteUnlinked(song, kit); // with every ParamManager backed up for it and its drums
		*out = PartOutput{};
		return error;
	}
	out->output = kit;
	return link(song, kit, &out->clip);
}

/// Loads a synth part's preset for the core's fallback chain (spec §10.1).
class SynthLoader final : public CardLoader {
public:
	explicit SynthLoader(Song* song) : song_(song) {}

	LoadOutcome loadPreset(const char* path) override {
		if (!begin(path)) {
			return LoadOutcome::Missing;
		}
		FilePointer filePointer;
		String folder;
		String name;
		LoadOutcome found = findPreset(&filePointer, &folder, &name);
		if (found != LoadOutcome::Loaded) {
			return found;
		}
		Instrument* instrument = nullptr;
		Error error = StorageManager::loadInstrumentFromFile(song_, nullptr, OutputType::SYNTH, true, &instrument,
		                                                     &filePointer, &name, &folder);
		if (error == Error::NONE && instrument == nullptr) {
			error = Error::FILE_CORRUPTED;
		}
		if (error != Error::NONE) {
			return fail(error);
		}
		synth_ = static_cast<SoundInstrument*>(instrument);
		return LoadOutcome::Loaded;
	}
	LoadOutcome loadSample(const char*) override { return LoadOutcome::Missing; }

	[[nodiscard]] SoundInstrument* synth() const { return synth_; }

private:
	Song* song_;
	SoundInstrument* synth_ = nullptr;
};

/// The Deluge default synth patch, for a part whose palette loads nothing (spec §10.1).
SoundInstrument* defaultSynth(Song* song) {
	ParamManagerForTimeline paramManager;
	auto* synth = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &paramManager));
	if (synth == nullptr) {
		return nullptr;
	}
	synth->dirPath.set("SYNTHS");
	synth->name.set("0");
	synth->setupAsDefaultSynth(&paramManager);
	applySyncDefaults(synth, song); // built while another song is current; a loaded preset keeps its own (spec §10.4)
	song->backUpParamManager(synth, nullptr, &paramManager, true);
	return synth;
}

/// Loads a synth part's sound: its pick, the rest of its palette, then the default synth with a warning
/// (spec §10.1), with the part's load-time settings (spec §10.6).
Error loadSynth(Build& build, int32_t partIndex, const PartSpec& part, PartOutput* out) {
	Song* song = build.song;
	SynthLoader loader(song);
	SoundLoad load = loadPartSound(build.palette, part, build.sounds.part[partIndex].c_str(), loader);
	if (load.source == SoundSource::CardError) {
		return loader.stopError();
	}
	SoundInstrument* synth = loader.synth();
	if (load.source == SoundSource::DefaultSynth) {
		synth = defaultSynth(song);
		if (synth == nullptr) {
			return Error::INSUFFICIENT_RAM;
		}
	}
	build.missing += load.warns() ? 1 : 0;
	synth->defaultArpSettings.preset = ArpPreset::OFF; // link() clears the clip's copy (spec §10.6)
	synth->defaultArpSettings.mode = ArpMode::OFF;
	out->output = synth;
	out->ranges[0] = load.ranges;
	Error error = link(song, synth, &out->clip);
	if (error != Error::NONE) {
		return error;
	}
#if ENABLE_SYSEX_TEST
	// The level the Sound plays at is the patcher's final volume, not the knob: a settings write the patcher wasn't
	// told about moves only the knob (#218, #228). gen_sound_level compares it with the preset's.
	constexpr int32_t kPostFxVolume = params::GLOBAL_VOLUME_POST_FX - params::FIRST_GLOBAL;
	const int32_t presetLevel = synth->paramFinalValues[kPostFxVolume];
	const int32_t savedTranspose = synth->transpose;
#endif
	const SoundSettings settings = partSoundSettings(part, load.volume);
	applySoundSettings(*synth, out->clip->paramManager, settings, *song);
#if ENABLE_SYSEX_TEST
	if (part.delay.on) {
		reportDelay(synth->delay, SoundControls::delayFeedback(out->clip->paramManager, false), part.name, "-");
	}
	// A pitched part plays at whole-sound transpose 0 whatever its preset saved (spec §10.6, ADR 0007).
	if (!previewBuild()) {
		TEST_EVENT("gen_sound_transpose %s - saved=%ld played=%ld", part.name, static_cast<long>(savedTranspose),
		           static_cast<long>(synth->transpose));
	}
	const int32_t playedLevel = synth->paramFinalValues[kPostFxVolume];
	if (!previewBuild()) {
		TEST_EVENT("gen_sound_level %s volume=%d %s played=%ld preset=%ld", part.name,
		           static_cast<int>(settings.volume),
		           playedLevel < presetLevel   ? "lower"
		           : playedLevel > presetLevel ? "higher"
		                                       : "same",
		           static_cast<long>(playedLevel), static_cast<long>(presetLevel));
	}
#endif
	if (!previewBuild()) {
		TEST_EVENT("gen_sound %s - %s mode=%d prio=%d arp=%d %s porta=%ld vol=%ld", part.name, sourceName(load.source),
		           static_cast<int>(synth->polyphonic), static_cast<int>(synth->voicePriority),
		           static_cast<int>(out->clip->arpSettings.mode),
		           load.source == SoundSource::DefaultSynth ? "-" : loader.lastPath(),
		           static_cast<long>(out->clip->paramManager.getUnpatchedParamSet()
		                                 ->params[deluge::modulation::params::UNPATCHED_PORTAMENTO]
		                                 .getCurrentValue()),
		           static_cast<long>(postFxVolume(out->clip->paramManager).getCurrentValue()));
	}
	return Error::NONE;
}

/// First channel suffix (-1, 0, 1, ..., 25) not used on 0-based `channel` in `song` (spec §10.8), as stock picks
/// suffixes in Song::changeInstrumentType() so two MIDI tracks on one channel stay distinct on save/load.
int32_t freeMidiChannelSuffix(Song* song, int32_t channel) {
	for (int32_t suffix = -1; suffix < 26; suffix++) {
		if (song->getInstrumentFromPresetSlot(OutputType::MIDI_OUT, channel, suffix, nullptr, nullptr, false)
		    == nullptr) {
			return suffix;
		}
	}
	return -1;
}

/// Builds a pitched MIDI part as a stock MIDIInstrument on `route`'s channel, with no card loads (spec §10.8).
Error buildMidiTrack(Song* song, const PartSpec& part, MidiRoute route, PartOutput* out) {
	const int32_t channel = route.stockChannel();
	const int32_t suffix = freeMidiChannelSuffix(song, channel);
	auto* midi = static_cast<MIDIInstrument*>(
	    StorageManager::createNewNonAudioInstrument(OutputType::MIDI_OUT, channel, suffix));
	if (midi == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	out->output = midi;
	out->midiRoute = route;
	out->midiSendsCcs = perform::midiSetSendsCc(part.role, Lane::None);
	Error error = link(song, midi, &out->clip);
	if (error != Error::NONE) {
		*out = PartOutput{};
	}
	return error;
}

/// Builds a Drums or FX MIDI part as a Kit of stock MIDIDrum rows in the fixed lane order, all on `route`'s channel
/// and each on §10.8's fixed note (no card loads, no delay setup, no fallback Riser row).
Error buildMidiKit(Song* song, const PartSpec& part, MidiRoute route, PartOutput* out) {
	ParamManagerForTimeline kitParamManager;
	Kit* kit = static_cast<Kit*>(StorageManager::createNewInstrument(OutputType::KIT, &kitParamManager));
	if (kit == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	kit->name.set(part.name);
	kit->dirPath.set("KITS");
	applySyncDefaults(kit, song);
	song->backUpParamManager(kit, nullptr, &kitParamManager, true);

	const bool fx = part.role == Role::FX;
	const auto channel = static_cast<uint8_t>(route.stockChannel());
	for (int32_t row = 0; row < kitRows(fx); row++) {
		const Lane lane = laneAtRow(fx, row);
		auto* drum = static_cast<MIDIDrum*>(StorageManager::createNewDrum(DrumType::MIDI));
		if (drum == nullptr) {
			deleteUnlinked(song, kit);
			*out = PartOutput{};
			return Error::INSUFFICIENT_RAM;
		}
		drum->channel = channel;
		drum->note = static_cast<uint8_t>(midiLaneNote(lane));
		drum->arpSettings.preset = ArpPreset::OFF;
		drum->arpSettings.mode = ArpMode::OFF;
		kit->addDrum(drum);
		out->drums[row] = drum;
	}
	out->output = kit;
	out->midiRoute = route;
	out->midiSendsCcs = perform::midiSetSendsCc(part.role, Lane::None);
	Error error = link(song, kit, &out->clip);
	if (error != Error::NONE) {
		*out = PartOutput{};
	}
	return error;
}

} // namespace

int32_t sampleRowMicros(Drum* drum) {
	if (drum == nullptr || drum->type != DrumType::SOUND) {
		return 0;
	}
	// RowLoader::loadSample() sets ONCE or CUT on a sample row; anything else is no sample row of ours.
	Source& source = static_cast<SoundDrum*>(drum)->sources[0];
	if (source.oscType != OscType::SAMPLE || source.ranges.getNumElements() == 0
	    || (source.repeatMode != SampleRepeatMode::ONCE && source.repeatMode != SampleRepeatMode::CUT)) {
		return 0;
	}
	auto* holder = static_cast<SampleHolder*>(source.ranges.getElement(0)->getAudioFileHolder());
	if (holder->audioFile == nullptr) {
		return 0;
	}
	const int64_t frames = holder->getLengthInSamplesAtSystemSampleRate();
	return static_cast<int32_t>(std::min<int64_t>(frames * 1000000 / kSampleRate, INT32_MAX));
}

Error buildPerformSong(const Recipe& recipe, const SoundPicks& sounds, const Palette& palette,
                       const PartMidiRoutes& routes, Song** songOut, Roster* roster, Chunks& chunks,
                       int32_t* soundsMissing) {
	*roster = Roster{};
	if (soundsMissing != nullptr) {
		*soundsMissing = 0;
	}
	void* memory = GeneralMemoryAllocator::get().allocMaxSpeed(sizeof(Song));
	if (memory == nullptr) {
		return Error::INSUFFICIENT_RAM;
	}
	Song* song = new (memory) Song();
	Error error = song->paramManager.setupUnpatched();
	if (error != Error::NONE) {
		deletePrivateSong(song);
		return error;
	}
	GlobalEffectable::initParams(&song->paramManager);
	song->setupDefault();
	// Song() takes the player's Resolution default. Perform's song runs at the Generator's own 24 ticks per 16th, so
	// every event lands on its exact tick (spec §12.3).
	song->insideWorldTickMagnitude = kGeneratorTickMagnitude;
	song->insideWorldTickMagnitudeOffsetFromBPM = 0;
	applySyncDefaults(&song->globalEffectable, song);
	song->setBPM(static_cast<float>(recipe.tempo) / 100.f, false);
	song->swingAmount = recipe.swing;
	song->swingInterval = static_cast<uint8_t>(swingSyncLevel(recipe.swingInterval));
	writeSongKey(song, {recipe.keyRoot, recipe.scale});
	song->inClipMinderViewOnLoad = false;
	song->lastClipInstanceEnteredStartPos = -1; // session playback, never arrangement (spec §12.1)

	const Genre& genre = *recipe.genre;
	for (int32_t p = 0; p < static_cast<int32_t>(genre.parts.size()) && p < kMaxParts; p++) {
		int32_t missing = 0;
		error = buildPartOutput(song, genre, p, sounds, palette, &roster->parts[p], chunks, &missing, routes[p]);
		if (soundsMissing != nullptr) {
			*soundsMissing += missing;
		}
		// Each Output is built and linked in one go; the job yields and checks for cancel between them.
		if (error == Error::NONE && chunks.boundary()) {
			error = Error::ABORTED_BY_USER;
		}
		if (error != Error::NONE) {
			*roster = Roster{};
			deletePrivateSong(song);
			return error;
		}
	}
	*songOut = song;
	return Error::NONE;
}

Error buildPartOutput(Song* song, const Genre& genre, int32_t part, const SoundPicks& sounds, const Palette& palette,
                      PartOutput* out, Chunks& chunks, int32_t* soundsMissing, MidiRoute route) {
	*out = PartOutput{};
	const PartSpec& spec = genre.parts[part];
	if (route.routed()) {
		if (soundsMissing != nullptr) {
			*soundsMissing = 0;
		}
		const Error error =
		    spec.synth() ? buildMidiTrack(song, spec, route, out) : buildMidiKit(song, spec, route, out);
		if (error == Error::NONE) {
			TEST_EVENT("gen_midi_part part=%ld ch=%u kit=%d", static_cast<long>(part),
			           static_cast<unsigned>(route.uiChannel()), spec.synth() ? 0 : 1);
		}
		return error;
	}
	CardFolders folders(&chunks);
	Build build{.song = song, .sounds = sounds, .palette = palette, .folders = folders, .chunks = chunks};
	const Error error = spec.synth() ? loadSynth(build, part, spec, out) : buildKit(build, spec, out);
	if (soundsMissing != nullptr) {
		*soundsMissing = build.missing;
	}
	return error;
}

ControlRanges PartOutput::rangesOf(Lane lane) const {
	if (lane == Lane::None) {
		return output != nullptr && output->type == OutputType::KIT ? ControlRanges{} : ranges[0];
	}
	return isFxLane(lane) ? ranges[laneRow(lane)] : ControlRanges{};
}

bool partSilent(const PartOutput& part) {
	if (part.output == nullptr) {
		return true;
	}
	if (part.output->type == OutputType::MIDI_OUT) {
		return !static_cast<MIDIInstrument*>(part.output)->arpeggiator.hasAnyInputNotesActive();
	}
	if (part.output->type != OutputType::KIT) {
		// Stock skips rendering a Sound only once its voices (release included), delay repeats, stutter, arp and mod
		// FX tail are done. Its reverb is the song's send, which rings on without it.
		return static_cast<SoundInstrument*>(part.output)->skippingRendering;
	}
	// A Kit runs its own FX chain every buffer, so it is silent only once no drum renders, its own delay has no
	// repeats left, it isn't stuttering, its arp holds no notes, and no non-audio drum has a voice (spec §12.9).
	auto* kit = static_cast<Kit*>(part.output);
	if (kit->drumsWithRenderingActive.getNumElements() != 0 || kit->delay.repeatsUntilAbandon != 0
	    || stutterer.isStuttering(static_cast<ModControllableAudio*>(kit))) {
		return false;
	}
	ArpeggiatorSettings* arp = part.clip != nullptr ? &part.clip->arpSettings : nullptr; // the Kit's, as stock reads it
	if (arp != nullptr && arp->mode != ArpMode::OFF
	    && (kit->arpeggiator.hasAnyInputNotesActive() || kit->arpeggiator.hasPendingNotes(arp))) {
		return false;
	}
	for (Drum* drum = kit->firstDrum; drum != nullptr; drum = drum->next) {
		if (drum->type != DrumType::SOUND && static_cast<NonAudioDrum*>(drum)->hasActiveVoices()) {
			return false;
		}
	}
	return true;
}

void fadeOutPart(const PartOutput& part, int32_t ticks) {
	if (part.output == nullptr || part.clip == nullptr || part.isMidi()) {
		return;
	}
	ParamManagerForTimeline& manager = part.clip->paramManager;
	const bool kit = part.output->type == OutputType::KIT;
	namespace params = deluge::modulation::params;
	// Two unrelated enums: each arm cast, so the ?: compares no enums (-Wenum-compare)
	const int32_t slot =
	    kit ? static_cast<int32_t>(params::UNPATCHED_VOLUME) : static_cast<int32_t>(params::GLOBAL_VOLUME_POST_FX);
	ParamCollectionSummary* summary = kit ? manager.getUnpatchedParamSetSummary() : manager.getPatchedParamSetSummary();
	AutoParam* param =
	    kit ? &manager.getUnpatchedParamSet()->params[slot] : &manager.getPatchedParamSet()->params[slot];
	if (param->setLiveRamp(INT32_MIN, ticks)) {
		summary->whichParamsAreInterpolating[slot >> 5] |= 1U << (slot & 31);
	}
}

bool knobsOn(const PartOutput& part) {
	if (part.clip == nullptr) {
		return false;
	}
	// AllowNull: the knobs may be on nothing (freePartOutput()'s fallback leaves them so), and the plain getter freezes
	if (view.activeModControllableModelStack.getTimelineCounterAllowNull() == part.clip) {
		return true;
	}
	ModControllable* onKnobs = view.activeModControllableModelStack.modControllable;
	if (onKnobs == nullptr) {
		return false;
	}
	bool onIt = onKnobs == static_cast<Instrument*>(part.output)->toModControllable();
	for (Drum* drum : part.drums) {
		onIt = onIt || (drum != nullptr && onKnobs == drum->toModControllable());
	}
	return onIt;
}

#if ENABLE_SYSEX_TEST
namespace {
/// What still points at `part`'s Output, checked by identity just before it is freed: the gold knobs' binding, the
/// song's current Clip (a sound editor open on it), or a sound-control set. nullptr if nothing does. Runner jobs hold
/// only Outputs they are building, and a job that frees runs alone.
const char* referenceOn(Song* song, const PartOutput& part) {
	if (knobsOn(part)) {
		return "knobs";
	}
	if (song->getCurrentClip() == part.clip) {
		return "current_clip";
	}
	if (soundControls.boundTo(part.clip)) {
		return "sound_controls";
	}
	return nullptr;
}
} // namespace

bool PartSounds::contains(const Sound* sound) const {
	return sound != nullptr && std::ranges::find(sounds, sound) != sounds.end();
}

PartSounds soundsOf(const PartOutput& part) {
	PartSounds out;
	if (part.output == nullptr) {
		return out;
	}
	if (part.output->type == OutputType::SYNTH) {
		out.sounds[0] = static_cast<const SoundInstrument*>(part.output);
		return out;
	}
	for (int32_t row = 0; row < kMaxLanesPerPart; row++) {
		const Drum* drum = part.drums[row];
		if (drum != nullptr && drum->type == DrumType::SOUND) {
			out.sounds[row] = static_cast<const SoundDrum*>(drum);
		}
	}
	return out;
}
#endif

void freePartOutput(Song* song, PartOutput& part) {
	InstrumentClip* clip = part.clip;
	if (clip == nullptr) {
		part = PartOutput{};
		return;
	}
#if ENABLE_SYSEX_TEST
	if (const char* reference = referenceOn(song, part)) {
		// Whoever frees it (the free job, a transition's unwind) should have had the references off it by now: a test
		// build says so and doesn't free it, so a script fails loudly. It stays linked, and goes with Perform's song.
		TEST_EVENT("gen_retire_referenced by=%s", reference);
		retirements.stopAtReference();
		return;
	}
	// H16 (spec §20): the report names a freed part "freed", not whatever is built next at its address. Checked after
	// the free, against the Sounds taken here: the teardown yields to the audio routine, which may cull a voice of
	// this part's tail on the way.
	const PartSounds sounds = soundsOf(part);
#endif
	// Nothing may point at the Output once it's gone (spec §12.9). Perform keeps the undo log empty, and the pump has
	// the UI let go of an Output before it comes here (pump.h); if the gold knobs are still on it, they let go here.
	auto* instrument = static_cast<Instrument*>(part.output);
	if (knobsOn(part)) {
		// Release builds only: a test build stopped at the check above. The knobs stay on nothing until the view
		// binds them again, at the next focus change.
		view.setActiveModControllableTimelineCounter(nullptr);
	}
	if (view.instrumentPressedForMIDILearn == instrument) {
		view.instrumentPressedForMIDILearn = nullptr;
	}
	if (view.kitPressedForMIDILearn == instrument) {
		view.kitPressedForMIDILearn = nullptr;
	}
	for (Drum* drum : part.drums) {
		if (drum != nullptr && view.drumPressedForMIDILearn == drum) {
			view.drumPressedForMIDILearn = nullptr;
		}
	}
	{
		char modelStackMemory[MODEL_STACK_MAX_SIZE];
		clip->stopAllNotesPlaying(setupModelStackWithSong(modelStackMemory, song)->addTimelineCounter(clip));
	}
	midiFollow.removeClip(clip);
	if (song->getCurrentClip() == clip) {
		song->setCurrentClip(nullptr); // as Song::removeSessionClip() does
	}
	if (song->getSyncScalingClip() == clip) {
		song->setInputTickScaleClip(nullptr);
	}
	// The stock order, as SessionView::removeClip(): the clip detaches from its Output (yielding once per Kit row
	// while it unassigns its drums), and only then is the Output unlinked and deleted. Never hibernated: DELETE.
	const int32_t index = song->sessionClips.getIndexForClip(clip);
	if (index >= 0) {
		song->removeSessionClipLowLevel(clip, index);
	}
	song->deleteClipObject(clip, false, InstrumentRemoval::DELETE);
#if ENABLE_SYSEX_TEST
	if (sounds.contains(TestPort::renderTiming.lastCulled)) {
		TestPort::renderTiming.lastCulled = nullptr;
	}
#endif
	AudioEngine::mustUpdateReverbParamsBeforeNextRender = true;
	part = PartOutput{};
}

void deleteUnusedAudioFiles() {
	AudioFileVector& files = audioFileManager.audioFiles;
	for (int32_t i = files.getNumElements() - 1; i >= 0; i--) {
		auto* audioFile = static_cast<AudioFile*>(files.getElement(i));
		bool tempRecording = audioFile->type == AudioFileType::SAMPLE
		                     && !static_cast<Sample*>(audioFile)->tempFilePathForRecording.isEmpty();
		if (audioFile->numReasonsToBeLoaded == 0 && !tempRecording) {
			audioFileManager.deleteUnusedAudioFileFromMemory(*audioFile, i);
		}
	}
}

void writeSongKey(Song* song, Key key) {
	song->key.rootNote = key.root;
	song->key.modeNotes = NoteSet(scaleNotes(key.scale));
}

void deletePrivateSong(Song* song) {
	void* memory = dynamic_cast<void*>(song);
	song->~Song();
	delugeDealloc(memory);
}

} // namespace deluge::generative::firmware
