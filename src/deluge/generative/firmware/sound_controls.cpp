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

#include "generative/firmware/sound_controls.h"
#include "definitions.h"
#include "generative/firmware/midi_routing.h"
#include "generative/firmware/perform_song.h"
#include "generative/perform/riser_timing.h"
#include "gui/l10n/l10n.h"
#include "io/midi/midi_engine.h"
#include "io/midi/test_port.h"
#include "model/clip/instrument_clip.h"
#include "model/instrument/kit.h"
#include "model/model_stack.h"
#include "model/note/note_row.h"
#include "model/song/song.h"
#include "modulation/automation/auto_param.h"
#include "modulation/params/param_collection_summary.h"
#include "modulation/params/param_descriptor.h"
#include "modulation/params/param_manager.h"
#include "modulation/params/param_set.h"
#include "modulation/patch/patch_cable_set.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <iterator>

namespace deluge::generative::firmware {

PLACE_SDRAM_BSS SoundControls soundControls{};

namespace params = deluge::modulation::params;
using perform::Engine;
using perform::Needs;
using perform::Target;
using perform::TargetRange;

namespace {

/// The column of the spec §11.2 table a Sound plays from.
Engine engineOf(const Sound& sound, bool drum) {
	if (sound.synthMode == SynthMode::FM) {
		return Engine::Fm;
	}
	if (sound.synthMode == SynthMode::RINGMOD) {
		return Engine::Ringmod;
	}
	if (sound.sources[0].oscType == OscType::DX7) {
		return Engine::Dx7;
	}
	if (drum && sound.sources[0].oscType == OscType::SAMPLE) {
		return Engine::KitRow;
	}
	return Engine::Subtractive;
}

bool isLfo(PatchSource source) {
	return source == PatchSource::LFO_GLOBAL_1 || source == PatchSource::LFO_GLOBAL_2
	       || source == PatchSource::LFO_LOCAL_1 || source == PatchSource::LFO_LOCAL_2;
}

/// Level and pan, which the Generator never moves (spec §11.8), so Wobble leaves an LFO's cables to them alone.
bool isLevelOrPan(int32_t param) {
	return param == params::LOCAL_OSC_A_VOLUME || param == params::LOCAL_OSC_B_VOLUME || param == params::LOCAL_VOLUME
	       || param == params::LOCAL_NOISE_VOLUME || param == params::LOCAL_PAN
	       || param == params::GLOBAL_VOLUME_POST_FX || param == params::GLOBAL_VOLUME_POST_REVERB_SEND;
}

ParamDescriptor justParam(int32_t param) {
	ParamDescriptor descriptor;
	descriptor.setToHaveParamOnly(param);
	return descriptor;
}

constexpr int32_t kMenuZero = INT32_MIN; ///< A standard param at menu value 0.
constexpr int32_t kMenuFull = INT32_MAX; ///< A standard param at menu value 50.

#if ENABLE_SYSEX_TEST
/// A control's name in capitals, for test events.
struct UpperName {
	char text[16] = {};
	explicit UpperName(SoundControl control) { upperControlName(control, text); }
};
#endif

} // namespace

void upperControlName(SoundControl control, std::span<char> out) {
	const char* name = l10n::get(controlName(control));
	size_t i = 0;
	for (; i + 1 < out.size() && name[i] != '\0'; i++) {
		out[i] = static_cast<char>(toupper(static_cast<unsigned char>(name[i])));
	}
	out[i] = '\0';
}

l10n::String controlName(SoundControl control) {
	// Indexed by SoundControl.
	constexpr l10n::String kNames[] = {
	    l10n::String::STRING_FOR_BRIGHTNESS, l10n::String::STRING_FOR_DECAY,  l10n::String::STRING_FOR_DRIVE,
	    l10n::String::STRING_FOR_SPACE,      l10n::String::STRING_FOR_WOBBLE, l10n::String::STRING_FOR_THIN,
	};
	static_assert(std::size(kNames) == kNumSoundControls);
	return kNames[static_cast<int32_t>(control)];
}

bool SoundControls::makeSet(const Roster& roster, const Genre& genre, int32_t p, int32_t l, Set& set) {
	const PartSpec& spec = genre.parts[p];
	const PartOutput& part = roster.parts[p];
	if (part.output == nullptr || part.clip == nullptr || part.isMidi()) {
		return false;
	}
	set = Set{};
	set.part = static_cast<uint8_t>(p);
	set.clip = part.clip;
	set.lane = controlSetLane(spec, l);
	if (set.lane != Lane::None) {
		// A Drums or FX lane's row controls.
		Drum* drum = part.drums[laneRow(set.lane)];
		int32_t row = -1;
		NoteRow* noteRow = drum != nullptr ? part.clip->getNoteRowForDrum(drum, &row) : nullptr;
		if (noteRow == nullptr || drum->type != DrumType::SOUND) {
			return false; // a lane with nothing loaded has no params to move
		}
		auto* sound = static_cast<SoundDrum*>(drum);
		set.engine = engineOf(*sound, true);
		set.row = row;
		set.noteRow = noteRow;
		set.audio = sound;
		set.sound = sound;
		set.paramManager = &noteRow->paramManager;
	}
	else if (part.output->type == OutputType::KIT) {
		set.engine = Engine::KitLevel;
		set.audio = static_cast<Kit*>(part.output);
		set.paramManager = &part.clip->paramManager;
	}
	else {
		auto* synth = static_cast<SoundInstrument*>(part.output);
		set.engine = engineOf(*synth, false);
		set.audio = synth;
		set.sound = synth;
		set.paramManager = &part.clip->paramManager;
	}
	return true;
}

void SoundControls::begin(const Roster& roster, const Genre& genre) {
	setCount_ = 0;
	boundCount_ = 0;
	midiSetCount_ = 0;
	midiDirty_ &= ~kMidiDirtyActive;
	mirror_ = Mirror{};
	// The sets in the order the core lays them out (spec §11.1): a part's own, kit-wide then each lane on Drums, or
	// each FX lane.
	for (int32_t p = 0; p < partCount(genre); p++) {
		bindPart(roster, genre, p);
	}
	TEST_EVENT("gen_controls sets=%ld params=%ld", static_cast<long>(setCount_), static_cast<long>(boundCount_));
}

void SoundControls::bindMidiPart(const Roster& roster, int32_t part) {
	const PartOutput& out = roster.parts[part];
	if (!out.midiSendsCcs) {
		return;
	}
	MidiSet* slot = nullptr;
	for (int32_t i = 0; i < midiSetCount_; i++) {
		if (midiSets_[i].part == part) {
			slot = &midiSets_[i];
			break;
		}
	}
	if (slot == nullptr) {
		if (midiSetCount_ >= kMaxParts) {
			return;
		}
		slot = &midiSets_[midiSetCount_++];
	}
	MidiSet set{};
	set.part = static_cast<uint8_t>(part);
	set.channel = static_cast<int8_t>(out.midiRoute.stockChannel());
	std::fill_n(set.lastSentCc, kNumSoundControls, MidiCc::kOff);
	// Every owned mapped CC sends once at step 0 with its initial value (spec §10.8).
	set.dirtyMask = static_cast<uint8_t>((1U << kNumSoundControls) - 1U);
	*slot = set;
	midiDirty_ |= kMidiDirtyActive;
}

void SoundControls::bindPart(const Roster& roster, const Genre& genre, int32_t part) {
	if (roster.parts[part].isMidi()) {
		bindMidiPart(roster, part);
		return;
	}
	bindMirror(roster, part);
	for (int32_t l = 0; l < controlSetsOf(genre.parts[part]) && setCount_ < kMaxControlSets; l++) {
		Set set;
		if (!makeSet(roster, genre, part, l, set)) {
			continue;
		}
		const ControlRanges ranges = roster.parts[part].rangesOf(set.lane);
		for (int32_t c = 0; c < kNumSoundControls; c++) {
			set.first[c] = static_cast<uint16_t>(boundCount_);
			forEachTarget(set, ranges, static_cast<SoundControl>(c), [&](const TargetRange& range) {
				expand(set, range, [&](Collection collection, uint8_t param, PatchSource source) {
					bindParam(set, range, collection, param, source);
				});
				return true;
			});
			if (static_cast<SoundControl>(c) == SoundControl::Space) {
				bindThrowDelay(set, genre);
			}
		}
		set.first[kNumSoundControls] = static_cast<uint16_t>(boundCount_);
		sets_[setCount_++] = set;
#if ENABLE_SYSEX_TEST
		if (ranges != ControlRanges{}) {
			reportRanges(set);
		}
#endif
	}
}

int32_t SoundControls::delayFeedbackParam(bool kitLevel) {
	return kitLevel ? params::UNPATCHED_DELAY_AMOUNT : params::GLOBAL_DELAY_FEEDBACK;
}

int32_t SoundControls::delayFeedback(ParamManager& paramManager, bool kitLevel) {
	return kitLevel ? paramManager.getUnpatchedParamSet()->getValue(delayFeedbackParam(true))
	                : paramManager.getPatchedParamSet()->getValue(delayFeedbackParam(false));
}

void SoundControls::bindThrowDelay(Set& set, const Genre& genre) {
	const PartSpec& part = genre.parts[set.part];
	if (!throwsDelay(part, set.lane)) {
		return; // a Throw lifts no delay here: reverb only (spec §11.4)
	}
	set.throwDepth = part.throwDelayDepth;
	for (int32_t b = set.first[static_cast<int32_t>(SoundControl::Space)]; b < boundCount_; b++) {
		if (bound_[b].range.target == Target::DelayFeedback) {
			return; // Space's own ±4 binds it: the preset uses its delay
		}
	}
	const TargetRange range{Target::DelayFeedback, 0, 0};
	expand(set, range, [&](Collection collection, uint8_t param, PatchSource source) {
		bindParam(set, range, collection, param, source);
	});
}

template <typename Moved>
void SoundControls::forEachTarget(const Set& set, const ControlRanges& ranges, SoundControl control, Moved moved) {
	const int32_t percent = ranges.percent(control);
	if (percent == 0) {
		return; // the control moves nothing on this preset
	}
	for (const TargetRange& range : perform::controlTargets(control, set.engine)) {
		if (uses(set, range.needs) && !moved(perform::scaledRange(set.engine, range, percent))) {
			return;
		}
	}
}

void SoundControls::rebindPart(const Roster& roster, const Genre& genre, int32_t part) {
	// The part's old sets go, with their params: they point into the Output it no longer plays. The rest close up,
	// keeping their homes and offsets.
	struct Kept {
		Lane lane;
		int16_t offset[kNumSoundControls];
		uint8_t throwDelay;
		int8_t restSpace;
	};
	Kept old[1 + kMaxLanesPerPart]; // a Drums part's kit-wide set and each lane's
	int32_t oldCount = 0;
	int32_t sets = 0;
	int32_t bound = 0;
	for (int32_t i = 0; i < setCount_; i++) {
		Set set = sets_[i];
		const int32_t from = set.first[0];
		const int32_t to = set.first[kNumSoundControls];
		if (set.part == part) {
			if (oldCount < static_cast<int32_t>(std::size(old))) {
				old[oldCount].lane = set.lane;
				std::copy_n(set.offset, kNumSoundControls, old[oldCount].offset);
				old[oldCount].throwDelay = set.throwDelay;
				old[oldCount].restSpace = set.restSpace;
				oldCount++;
			}
			continue;
		}
		std::copy(bound_ + from, bound_ + to, bound_ + bound);
		for (uint16_t& first : set.first) {
			first = static_cast<uint16_t>(first - (from - bound));
		}
		bound += to - from;
		sets_[sets++] = set;
	}
	setCount_ = sets;
	boundCount_ = bound;
	int32_t midiSets = 0;
	for (int32_t i = 0; i < midiSetCount_; i++) {
		if (midiSets_[i].part != part) {
			midiSets_[midiSets++] = midiSets_[i];
		}
	}
	midiSetCount_ = midiSets;
	// The new sound's homes are its preset's, and each control plays the offset it had on the old one (spec §11.6).
	const int32_t firstNew = setCount_;
	bindPart(roster, genre, part);
	for (int32_t i = firstNew; i < setCount_; i++) {
		for (int32_t o = 0; o < oldCount; o++) {
			if (old[o].lane != sets_[i].lane) {
				continue;
			}
			for (int32_t c = 0; c < kNumSoundControls; c++) {
				const auto control = static_cast<SoundControl>(c);
				const int32_t offset = old[o].offset[c];
				const uint8_t extra = control == SoundControl::Space
				                          ? old[o].throwDelay
				                          : static_cast<uint8_t>(std::max<int32_t>(-kControlFull - offset, 0));
				const auto base = static_cast<int8_t>(std::max<int32_t>(offset, -kControlFull));
				if (offset != 0 || extra != 0) {
					apply(
					    Event::controlChange(0, static_cast<uint8_t>(part), sets_[i].lane, control, base, true, extra),
					    0);
				}
			}
			sets_[i].restSpace = old[o].restSpace; // after apply(), which sets it only at level 0
		}
	}
	TEST_EVENT("gen_controls rebind part=%ld sets=%ld params=%ld", static_cast<long>(part),
	           static_cast<long>(setCount_), static_cast<long>(boundCount_));
}

void SoundControls::moveToClip(int32_t part, InstrumentClip* clip) {
	if (mirror_.part == part && mirror_.row >= 0) { // the fallback Riser's row, in the new clip too
		mirror_.noteRow = clip->noteRows.getElement(mirror_.row);
		mirror_.paramManager = &mirror_.noteRow->paramManager;
	}
	for (int32_t i = 0; i < setCount_; i++) {
		Set& set = sets_[i];
		if (set.part != part) {
			continue;
		}
		set.clip = clip;
		if (set.row >= 0) {
			set.noteRow = clip->noteRows.getElement(set.row);
			set.paramManager = &set.noteRow->paramManager;
		}
		else {
			set.paramManager = &clip->paramManager;
		}
		const std::optional<Set> mirror = mirrored(set, mirror_);
		for (int32_t b = set.first[0]; b < set.first[kNumSoundControls]; b++) {
			const Set* onMirror = mirror ? &*mirror : nullptr;
			for (const Set* on : {static_cast<const Set*>(&set), onMirror}) {
				if (AutoParam* param = on != nullptr ? paramOf(*on, bound_[b]) : nullptr) {
					param->setCurrentValueBasicForSetup(bound_[b].home);
				}
			}
		}
	}
}

std::optional<int32_t> SoundControls::moveHome(uint8_t part, Lane lane, uint16_t key, int32_t home) {
	// A fallback Riser's row shares its lane set's params, homes and all (mirrored()).
	const Set* set = setOf(part, lane);
	if (set == nullptr) {
		return std::nullopt;
	}
	for (int32_t b = set->first[0]; b < set->first[kNumSoundControls]; b++) {
		if (paramKey(bound_[b]) == key) {
			const int32_t old = bound_[b].home;
			bound_[b].home = home;
			return old;
		}
	}
	return std::nullopt;
}

std::optional<SoundControls::Set> SoundControls::mirrored(const Set& set, const Mirror& mirror) {
	if (mirror.paramManager == nullptr || set.part != mirror.part || set.lane != Lane::Riser) {
		return std::nullopt;
	}
	Set on = set;
	on.row = mirror.row;
	on.noteRow = mirror.noteRow;
	on.audio = mirror.sound;
	on.sound = mirror.sound;
	on.paramManager = mirror.paramManager;
	return on;
}

void SoundControls::bindMirror(const Roster& roster, int32_t part) {
	if (mirror_.part == part) {
		mirror_ = Mirror{};
	}
	const PartOutput& out = roster.parts[part];
	Drum* drum = out.output != nullptr ? out.drums[perform::kRiserFallbackRow] : nullptr;
	int32_t row = -1;
	NoteRow* noteRow = drum != nullptr && out.clip != nullptr ? out.clip->getNoteRowForDrum(drum, &row) : nullptr;
	if (noteRow != nullptr && drum->type == DrumType::SOUND) {
		mirror_ = {static_cast<int8_t>(part), row, noteRow, static_cast<SoundDrum*>(drum), &noteRow->paramManager};
	}
}

bool SoundControls::uses(const Set& set, Needs needs) {
	ParamManager& manager = *set.paramManager;
	auto patched = [&](int32_t p) { return manager.getPatchedParamSet()->getValue(p); };
	const ModControllableAudio* audio = set.audio;
	switch (needs) {
	case Needs::Always:
		return true;
	case Needs::LpfInUse:
		return audio->lpfMode != FilterMode::OFF;
	case Needs::HpfInUse:
		return audio->hpfMode != FilterMode::OFF && patched(params::LOCAL_HPF_FREQ) > kMenuZero;
	case Needs::SustainBelowFull:
		return patched(params::LOCAL_ENV_0_SUSTAIN) < kMenuFull;
	case Needs::Env2InUse:
		return manager.getPatchCableSet()->isSourcePatchedToSomething(PatchSource::ENVELOPE_1);
	case Needs::DelayInUse:
		return delayFeedback(manager, false) > kMenuZero; // a Sound's: only the synth engines' Space needs it
	case Needs::ModFxInUse:
		return audio->modFXType_ != ModFXType::NONE;
	case Needs::Modulator1InUse:
		return patched(params::LOCAL_MODULATOR_0_VOLUME) > kMenuZero;
	case Needs::Modulator2InUse:
		return patched(params::LOCAL_MODULATOR_1_VOLUME) > kMenuZero;
	}
	return false;
}

template <typename Found>
void SoundControls::expand(const Set& set, const TargetRange& range, Found found) {
	const bool kitLevel = set.engine == Engine::KitLevel;
	const Sound* sound = set.sound;
	auto patched = [&](int32_t param) { found(Collection::Patched, static_cast<uint8_t>(param), PatchSource::NONE); };
	auto unpatched = [&](int32_t param) {
		found(Collection::Unpatched, static_cast<uint8_t>(param), PatchSource::NONE);
	};
	switch (range.target) {
	case Target::LpfFrequency:
		kitLevel ? unpatched(params::UNPATCHED_LPF_FREQ) : patched(params::LOCAL_LPF_FREQ);
		break;
	case Target::LpfMorph:
		patched(params::LOCAL_LPF_MORPH);
		break;
	case Target::HpfFrequency:
		kitLevel ? unpatched(params::UNPATCHED_HPF_FREQ) : patched(params::LOCAL_HPF_FREQ);
		break;
	case Target::WaveIndex:
		if (sound->sources[0].oscType == OscType::WAVETABLE) {
			patched(params::LOCAL_OSC_A_WAVE_INDEX);
		}
		if (sound->sources[1].oscType == OscType::WAVETABLE) {
			patched(params::LOCAL_OSC_B_WAVE_INDEX);
		}
		break;
	case Target::PulseWidth:
		patched(params::LOCAL_OSC_A_PHASE_WIDTH);
		patched(params::LOCAL_OSC_B_PHASE_WIDTH);
		break;
	case Target::Modulator1Level:
		patched(params::LOCAL_MODULATOR_0_VOLUME);
		break;
	case Target::Modulator2Level:
		patched(params::LOCAL_MODULATOR_1_VOLUME);
		break;
	case Target::Treble:
		unpatched(params::UNPATCHED_TREBLE);
		break;
	case Target::TrebleFreq:
		unpatched(params::UNPATCHED_TREBLE_FREQ);
		break;
	case Target::ModulatorFeedback:
		if (uses(set, Needs::Modulator1InUse)) {
			patched(params::LOCAL_MODULATOR_0_FEEDBACK);
		}
		if (uses(set, Needs::Modulator2InUse)) {
			patched(params::LOCAL_MODULATOR_1_FEEDBACK);
		}
		break;
	case Target::CarrierFeedback:
		patched(params::LOCAL_CARRIER_0_FEEDBACK);
		patched(params::LOCAL_CARRIER_1_FEEDBACK);
		break;
	case Target::Fold:
		patched(params::LOCAL_FOLD);
		break;
	case Target::Env1Release:
		patched(params::LOCAL_ENV_0_RELEASE);
		break;
	case Target::Env1Decay:
		patched(params::LOCAL_ENV_0_DECAY);
		break;
	case Target::Env1Sustain:
		patched(params::LOCAL_ENV_0_SUSTAIN);
		break;
	case Target::Env2Decay:
		patched(params::LOCAL_ENV_1_DECAY);
		break;
	case Target::ReverbSend:
		kitLevel ? unpatched(params::UNPATCHED_REVERB_SEND_AMOUNT) : patched(params::GLOBAL_REVERB_AMOUNT);
		break;
	case Target::DelayFeedback:
		kitLevel ? unpatched(delayFeedbackParam(true)) : patched(delayFeedbackParam(false));
		break;
	case Target::ModFxDepth:
		kitLevel ? unpatched(params::UNPATCHED_MOD_FX_DEPTH) : patched(params::GLOBAL_MOD_FX_DEPTH);
		break;
	case Target::LfoRate: {
		// Only LFOs patched to something: an unused LFO's rate is never heard.
		PatchCableSet* cables = set.paramManager->getPatchCableSet();
		constexpr struct {
			PatchSource source;
			int32_t param;
		} kLfos[] = {
		    {PatchSource::LFO_GLOBAL_1, params::GLOBAL_LFO_FREQ_1},
		    {PatchSource::LFO_GLOBAL_2, params::GLOBAL_LFO_FREQ_2},
		    {PatchSource::LFO_LOCAL_1, params::LOCAL_LFO_LOCAL_FREQ_1},
		    {PatchSource::LFO_LOCAL_2, params::LOCAL_LFO_LOCAL_FREQ_2},
		};
		for (const auto& lfo : kLfos) {
			if (cables->isSourcePatchedToSomething(lfo.source)) {
				patched(lfo.param);
			}
		}
		break;
	}
	case Target::LfoCables: {
		// Existing cables from an LFO to a param only: Wobble never adds one (spec §11.2), and never touches level or
		// pan (spec §11.8).
		PatchCableSet* cables = set.paramManager->getPatchCableSet();
		for (int32_t c = 0; c < cables->numPatchCables; c++) {
			const PatchCable& cable = cables->patchCables[c];
			if (isLfo(cable.from) && cable.destinationParamDescriptor.isJustAParam()
			    && !isLevelOrPan(cable.destinationParamDescriptor.getJustTheParam())) {
				found(Collection::Cables, static_cast<uint8_t>(cable.destinationParamDescriptor.getJustTheParam()),
				      cable.from);
			}
		}
		break;
	}
	}
}

void SoundControls::bindParam(const Set& set, const TargetRange& range, Collection collection, uint8_t param,
                              PatchSource source) {
	if (boundCount_ >= kMaxControlSets * kMaxParamsPerSet) {
		return; // never: kMaxParamsPerSet counts the most each table entry can expand into
	}
	Bound bound;
	bound.range = range;
	bound.collection = collection;
	bound.param = param;
	bound.source = source;
	AutoParam* autoParam = paramOf(set, bound);
	if (autoParam == nullptr || autoParam->isAutomated()) {
		return; // Perform's clips hold no automation (spec §11.7); a param that has some is left to it
	}
	bound.home = autoParam->getCurrentValue();
	bound_[boundCount_++] = bound;
}

int32_t SoundControls::slotOf(const Set& set, const Bound& bound) {
	if (bound.collection != Collection::Cables) {
		return bound.param;
	}
	const uint8_t c = set.paramManager->getPatchCableSet()->getPatchCableIndex(bound.source, justParam(bound.param));
	return c == 255 ? -1 : c;
}

AutoParam* SoundControls::paramOf(const Set& set, const Bound& bound) {
	return paramAt(set, bound, slotOf(set, bound));
}

AutoParam* SoundControls::paramAt(const Set& set, const Bound& bound, int32_t slot) {
	ParamManager& manager = *set.paramManager;
	if (slot < 0) {
		return nullptr; // a cable the player deleted
	}
	switch (bound.collection) {
	case Collection::Unpatched:
		return &manager.getUnpatchedParamSet()->params[slot];
	case Collection::Patched:
		return &manager.getPatchedParamSet()->params[slot];
	case Collection::Cables:
		return &manager.getPatchCableSet()->patchCables[slot].param;
	}
	return nullptr;
}

ModelStackWithThreeMainThings* SoundControls::modelStack(const Set& set, char* memory) {
	ModelStackWithTimelineCounter* withClip =
	    setupModelStackWithSong(memory, currentSong)->addTimelineCounter(set.clip);
	if (set.noteRow != nullptr) {
		return withClip->addNoteRow(set.row, set.noteRow)->addOtherTwoThings(set.audio, set.paramManager);
	}
	return withClip->addOtherTwoThingsButNoNoteRow(set.audio, set.paramManager);
}

int32_t SoundControls::idOf(const Bound& bound) {
	return bound.collection == Collection::Cables ? PatchCableSet::getParamId(justParam(bound.param), bound.source)
	                                              : bound.param;
}

ModelStackWithAutoParam* SoundControls::paramStack(const Set& set, const Bound& bound, AutoParam* param, char* memory) {
	ParamCollectionSummary* summary = &set.paramManager->summaries[static_cast<int32_t>(bound.collection)];
	return modelStack(set, memory)->addParam(summary->paramCollection, summary, idOf(bound), param);
}

void SoundControls::snap(const Set& set, const Bound& bound, int32_t value) {
	AutoParam* param = paramOf(set, bound);
	if (param == nullptr) {
		return; // a cable the player deleted
	}
	param->resetInterpolationIncrement();
	char memory[MODEL_STACK_MAX_SIZE];
	param->setCurrentValueWithNoReversionOrRecording(paramStack(set, bound, param, memory), value);
}

void SoundControls::armRamp(const Set& set, const Bound& bound, int32_t value, int32_t rampTicks) {
	const int32_t slot = slotOf(set, bound); // one cable lookup per ramp
	AutoParam* param = paramAt(set, bound, slot);
	if (param != nullptr && param->setLiveRamp(value, rampTicks)) {
		ParamCollectionSummary& summary = set.paramManager->summaries[static_cast<int32_t>(bound.collection)];
		summary.whichParamsAreInterpolating[slot >> 5] |= 1U << (slot & 31);
	}
}

void SoundControls::apply(const Event& event, int32_t rampTicks) {
	applyIn(sets_, setCount_, bound_, mirror_, event, rampTicks);
	if (event.lane == Lane::None) {
		for (int32_t i = 0; i < midiSetCount_; i++) {
			MidiSet& set = midiSets_[i];
			if (set.part != event.part) {
				continue;
			}
			const auto c = static_cast<int32_t>(event.control);
			set.offset[c] = static_cast<int16_t>(event.controlOffset());
			set.dirtyMask |= static_cast<uint8_t>(1U << c);
			midiDirty_ |= kMidiDirtyActive;
			return;
		}
	}
}

bool SoundControls::activeMidiOwnsChannel(int8_t channel) const {
	for (int32_t i = 0; i < midiSetCount_; i++) {
		if (midiSets_[i].channel == channel) {
			return true;
		}
	}
	return false;
}

void SoundControls::flushMidiSets(MidiSet* sets, int32_t count, bool skipOwned) {
	const MidiCcMap ccs = midiRouting.routing().ccs;
	for (int32_t i = 0; i < count; i++) {
		MidiSet& set = sets[i];
		const uint8_t mask = set.dirtyMask;
		if (mask == 0) {
			continue;
		}
		set.dirtyMask = 0;
		if (skipOwned && activeMidiOwnsChannel(set.channel)) {
			continue;
		}
		for (int32_t c = 0; c < kNumSoundControls; c++) {
			if ((mask & (1U << c)) == 0) {
				continue;
			}
			const auto control = static_cast<SoundControl>(c);
			if (!ccs.ownsControl(control)) {
				set.lastSentCc[c] = MidiCc::kOff;
				continue;
			}
			const uint8_t ccNum = ccs.cc(control).ccNumber();
			const uint8_t val = perform::midiCcValue(set.offset[c]);
			if (set.lastSentCc[c] == ccNum && set.lastSentVal[c] == val) {
				continue;
			}
			midiEngine.sendCC(MIDISource{}, set.channel, ccNum, val, kMIDIOutputFilterNoMPE);
			set.lastSentCc[c] = ccNum;
			set.lastSentVal[c] = val;
		}
	}
}

void SoundControls::midiCcMapChanged() {
	if (midiSetCount_ > 0) {
		constexpr auto kAll = static_cast<uint8_t>((1U << kNumSoundControls) - 1U);
		for (int32_t i = 0; i < midiSetCount_; i++) {
			midiSets_[i].dirtyMask = kAll;
		}
		midiDirty_ |= kMidiDirtyActive;
	}
	constexpr auto kSpace = static_cast<int32_t>(SoundControl::Space);
	constexpr auto kSpaceBit = static_cast<uint8_t>(1U << kSpace);
	for (int32_t i = 0; i < outgoingMidiSetCount_; i++) {
		if (outgoingMidiSets_[i].lastSentCc[kSpace] != MidiCc::kOff) {
			outgoingMidiSets_[i].dirtyMask |= kSpaceBit;
			midiDirty_ |= kMidiDirtyOutgoing;
		}
	}
}

void SoundControls::flushMidiCcs() {
	const uint8_t dirty = midiDirty_;
	if (dirty == 0) {
		return;
	}
	midiDirty_ = 0;
	if ((dirty & kMidiDirtyActive) != 0) {
		flushMidiSets(midiSets_, midiSetCount_, false);
	}
	if ((dirty & kMidiDirtyOutgoing) != 0) {
		flushMidiSets(outgoingMidiSets_, outgoingMidiSetCount_, true);
	}
}

uint8_t SoundControls::midiLiveValue(int32_t part, SoundControl control) const {
	const MidiCcMap& ccs = midiRouting.routing().ccs;
	if (!ccs.ownsControl(control)) {
		return perform::kMidiCcHome;
	}
	const uint8_t ccNum = ccs.cc(control).ccNumber();
	const auto c = static_cast<int32_t>(control);
	for (int32_t i = 0; i < midiSetCount_; i++) {
		if (midiSets_[i].part == part) {
			return midiSets_[i].lastSentCc[c] == ccNum ? midiSets_[i].lastSentVal[c] : perform::kMidiCcHome;
		}
	}
	return perform::kMidiCcHome;
}

void SoundControls::keepOutgoingSpace() {
	forgetOutgoing();
	outgoingMirror_ = mirror_; // the outgoing FX Kit's fallback Riser row, Throws and all
	constexpr auto kSpace = static_cast<int32_t>(SoundControl::Space);
	for (int32_t i = 0; i < setCount_; i++) {
		Set set = sets_[i];
		const int32_t from = set.first[kSpace];
		const int32_t count = std::min<int32_t>(set.first[kSpace + 1] - from, kMaxSpaceParams);
		const auto first = static_cast<uint16_t>(outgoingBoundCount_);
		std::copy_n(bound_ + from, count, outgoingBound_ + first);
		outgoingBoundCount_ += count;
		// Space's params only: every other control's range is empty.
		for (int32_t c = 0; c <= kNumSoundControls; c++) {
			set.first[c] = static_cast<uint16_t>(c <= kSpace ? first : first + count);
		}
		outgoingSets_[outgoingSetCount_++] = set;
	}
	for (int32_t i = 0; i < midiSetCount_; i++) {
		MidiSet set = midiSets_[i];
		set.dirtyMask = 0; // only sends if an outgoing Throw moves Space on an unowned channel
		outgoingMidiSets_[outgoingMidiSetCount_++] = set;
	}
}

void SoundControls::applyOutgoing(const Event& event, int32_t rampTicks) {
	if (event.control == SoundControl::Space) {
		applyIn(outgoingSets_, outgoingSetCount_, outgoingBound_, outgoingMirror_, event, rampTicks);
		if (event.lane == Lane::None) {
			constexpr auto kSpace = static_cast<int32_t>(SoundControl::Space);
			for (int32_t i = 0; i < outgoingMidiSetCount_; i++) {
				MidiSet& set = outgoingMidiSets_[i];
				if (set.part != event.part) {
					continue;
				}
				if (!activeMidiOwnsChannel(set.channel)) {
					set.offset[kSpace] = static_cast<int16_t>(event.controlOffset());
					set.dirtyMask |= static_cast<uint8_t>(1U << kSpace);
					midiDirty_ |= kMidiDirtyOutgoing;
				}
				return;
			}
		}
	}
}

int32_t SoundControls::valueOf(const Set& set, const Bound& bound, int32_t offset) {
	if (set.throwDepth > 0 && bound.range.target == Target::DelayFeedback) {
		// A delay setup's feedback, which the Throw lifts (spec §11.4).
		return perform::throwDelayValue(bound.range, bound.home, offset, set.throwDepth, set.throwDelay);
	}
	return perform::targetValue(bound.range, bound.home, offset);
}

SoundControls::Set* SoundControls::setOf(uint8_t part, Lane lane) {
	for (int32_t i = 0; i < setCount_; i++) {
		if (sets_[i].part == part && sets_[i].lane == lane) {
			return &sets_[i];
		}
	}
	return nullptr;
}

template <typename Found>
void SoundControls::forEachComposed(Set& set, SoundControl control, bool extra, int32_t offset, Found found) {
	const auto c = static_cast<int32_t>(control);
	for (int32_t b = set.first[c]; b < set.first[c + 1]; b++) {
		const Bound& bound = bound_[b];
		// Each param has one lane (perform::onExtraLane()). A delay setup's feedback follows the Throw's lift lane
		// alone: Space moves it ±4 at most, and only where the preset already uses its delay (spec §11.2), so its share
		// stays at home there. FM's treble shelf follows Brightness's close lane alone: the Brightness lane leaves it
		// at home above -kControlFull, so it would only write home nodes (spec §15.6).
		if (perform::onExtraLane(control, bound.range.target, set.throwDepth > 0) != extra) {
			continue;
		}
		const int32_t slot = slotOf(set, bound);
		AutoParam* param = paramAt(set, bound, slot);
		if (param == nullptr) {
			continue;
		}
		// An extra lane's offset is its percent: the Throw's lift, or how far a handover's close is past -kControlFull.
		const int32_t value = !extra ? perform::targetValue(bound.range, bound.home, offset)
		                      : control == SoundControl::Space
		                          ? perform::throwDelayValue(bound.range, bound.home, 0, set.throwDepth, offset)
		                          : perform::targetValue(bound.range, bound.home, -kControlFull - offset);
		if (!found(bound, *param, slot, value)) {
			return;
		}
	}
}

bool SoundControls::writeNode(uint8_t part, Lane lane, SoundControl control, bool extra, int32_t tick, int32_t offset,
                              bool interpolated) {
	Set* set = setOf(part, lane);
	if (set == nullptr) {
		return true; // nothing loaded there to move
	}
	// And the fallback Riser's row, which plays the lane's notes in some Builds (spec §9.5).
	std::optional<Set> mirror = mirrored(*set, mirror_);
	return writeNodeOn(*set, control, extra, tick, offset, interpolated)
	       && (!mirror || writeNodeOn(*mirror, control, extra, tick, offset, interpolated));
}

bool SoundControls::writeNodeOn(Set& set, SoundControl control, bool extra, int32_t tick, int32_t offset,
                                bool interpolated) {
	bool written = true;
	forEachComposed(
	    set, control, extra, offset, [&](const Bound& bound, AutoParam& param, int32_t slot, int32_t value) {
		    if (param.setNodeAtPos(tick, value, interpolated) < 0) {
			    written = false;
			    return false;
		    }
		    // The param's automated bit, as ParamSet::paramHasAutomationNow() and patch_cable_set.cpp's flagCable()
		    // set it (setNodeAtPos() doesn't).
		    ParamCollectionSummary& summary = set.paramManager->summaries[static_cast<int32_t>(bound.collection)];
		    summary.whichParamsAreAutomated[slot >> 5] |= 1U << (slot & 31);
		    return true;
	    });
	return written;
}

void SoundControls::mirrorEdit(const Set& edited, const Bound& bound, int32_t value) {
	if (const std::optional<Set> mirror = mirrored(edited, mirror_)) {
		snap(*mirror, bound, value); // the home is the bound's, which both rows share
	}
}

void SoundControls::writeBase(uint8_t part, Lane lane, SoundControl control, bool extra, int32_t offset) {
	Set* set = setOf(part, lane);
	if (set == nullptr) {
		return;
	}
	auto base = [](const Bound& /*bound*/, AutoParam& param, int32_t /*slot*/, int32_t value) {
		param.setCurrentValueBasicForSetup(value);
		return true;
	};
	forEachComposed(*set, control, extra, offset, base);
	if (std::optional<Set> mirror = mirrored(*set, mirror_)) { // the fallback Riser's row (spec §9.5)
		forEachComposed(*mirror, control, extra, offset, base);
	}
}

void SoundControls::repatch() {
	for (int32_t i = 0; i < setCount_; i++) {
		Set& set = sets_[i];
		if (set.sound != nullptr) {
			set.sound->patcher.performInitialPatching(*set.sound, *set.paramManager);
		}
	}
}

void SoundControls::applyIn(Set* sets, int32_t count, const Bound* params, const Mirror& mirror, const Event& event,
                            int32_t rampTicks) {
	for (int32_t i = 0; i < count; i++) {
		Set& set = sets[i];
		if (set.part != event.part || set.lane != event.lane) {
			continue;
		}
		const auto c = static_cast<int32_t>(event.control);
		const int32_t offset = event.controlOffset();
		set.offset[c] = static_cast<int16_t>(offset);
		// Where the set has a delay setup, a Throw lifts its delay feedback (spec §11.4).
		const bool space = event.control == SoundControl::Space;
#if ENABLE_SYSEX_TEST
		const bool throwMoved = space && set.throwDepth > 0 && event.throwDelay() != set.throwDelay;
#endif
		if (space) {
			set.throwDelay = event.throwDelay();
			if (set.throwDelay == 0) {
				set.restSpace = event.offset;
			}
		}
		for (int32_t b = set.first[c]; b < set.first[c + 1]; b++) {
			const Bound& bound = params[b];
			const int32_t value = valueOf(set, bound, offset);
#if ENABLE_SYSEX_TEST
			if (throwMoved && bound.range.target == Target::DelayFeedback) {
				// The feedback it lifts to, in menu units; rest= what the other layers alone give (where level 0 lands,
				// whatever the preset's delay), from Space's offset as of the last event with no Throw level (so Wash
				// or drift moving during the hold aren't in it), since the event's holds the spike until level 0;
				// over=1 if the Throw's lift puts it above both the cap and home, which it never may. At level 0 the
				// Throw has ended, and Space's own value may be above 23 (spec §11.4).
				const int32_t rest = perform::targetValue(bound.range, bound.home, set.restSpace);
				const bool over =
				    event.throwDelay() > 0 && value > bound.home && perform::menuUnits(value) > perform::kThrowDelayCap;
				TEST_EVENT("gen_throw_delay part=%u lane=%d level=%u feedback=%ld home=%ld rest=%ld over=%d",
				           static_cast<unsigned>(set.part), set.lane == Lane::None ? -1 : static_cast<int>(set.lane),
				           static_cast<unsigned>(event.throwDelay()), static_cast<long>(perform::menuUnits(value)),
				           static_cast<long>(perform::menuUnits(bound.home)),
				           static_cast<long>(perform::menuUnits(rest)), over ? 1 : 0);
			}
			paramsMoved_++;
#endif
			if (event.snap) {
				snap(set, bound, value);
			}
			else {
				armRamp(set, bound, value, rampTicks);
			}
		}
		if (const std::optional<Set> on = mirrored(set, mirror)) {
			// The fallback Riser's row moves as its lane's (spec §9.5).
			for (int32_t b = set.first[c]; b < set.first[c + 1]; b++) {
				const int32_t value = valueOf(set, params[b], offset);
				if (event.snap) {
					snap(*on, params[b], value);
				}
				else {
					armRamp(*on, params[b], value, rampTicks);
				}
			}
		}
		return;
	}
}

std::optional<SoundControls::Match> SoundControls::find(const ModelStackWithAutoParam& stack) {
	for (int32_t i = 0; i < setCount_; i++) {
		Set& s = sets_[i];
		if (s.paramManager != stack.paramManager) {
			continue;
		}
		// By collection and id, never by AutoParam: an edit that sets a cable to 0 deletes it before F3 runs, and the
		// delete moves another cable into its slot.
		for (int32_t c = 0; c < kNumSoundControls; c++) {
			for (int32_t b = s.first[c]; b < s.first[c + 1]; b++) {
				const Bound& at = bound_[b];
				if (stack.paramCollection
				        == s.paramManager->summaries[static_cast<int32_t>(at.collection)].paramCollection
				    && stack.paramId == idOf(at)) {
					return Match{s, bound_[b], c};
				}
			}
		}
	}
	return std::nullopt;
}

std::optional<SoundControls::HomeEdit> SoundControls::playerEdited(const ModelStackWithAutoParam& stack,
                                                                   int32_t value) {
	const std::optional<Match> match = find(stack);
	if (!match) {
		TEST_EVENT("gen_edit control=none");
		return std::nullopt;
	}
	Set& set = match->set;
	Bound& bound = match->bound;
	const int32_t c = match->control;
	if (paramOf(set, bound) == nullptr) {
		// The edit set the cable to 0 and stock deleted it: no home to move, and nothing to restore at the stop.
		TEST_EVENT("gen_edit part=%u control=%s gone", static_cast<unsigned>(set.part),
		           UpperName(static_cast<SoundControl>(c)).text);
		return std::nullopt;
	}
	if (!settingHome_) {
		// The edit stopped any ramp, so the param stays where it was turned until the control's next change.
		bound.home = set.throwDepth > 0 && bound.range.target == Target::DelayFeedback
		                 ? perform::throwDelayHomeFor(bound.range, value, set.offset[c], set.restSpace, set.throwDelay)
		                 : perform::homeFor(bound.range, value, set.offset[c]);
	}
	mirrorEdit(set, bound, value); // a fallback Riser's row plays as the player set its lane (spec §9.5)
	TEST_EVENT("gen_edit part=%u lane=%d control=%s", static_cast<unsigned>(set.part),
	           set.lane == Lane::None ? -1 : static_cast<int>(set.lane), UpperName(static_cast<SoundControl>(c)).text);
	return HomeEdit{set.part, set.lane, paramKey(bound), bound.home};
}

uint16_t SoundControls::paramKey(int32_t collection, PatchSource source, int32_t param) {
	static_assert(static_cast<int32_t>(PatchSource::NONE) < 32, "a source fits the key's 5 bits");
	return static_cast<uint16_t>(collection << 13 | static_cast<int32_t>(source) << 8 | (param & 0xFF));
}

uint16_t SoundControls::paramKey(const Bound& bound) {
	return paramKey(static_cast<int32_t>(bound.collection), bound.source, bound.param);
}

void SoundControls::setHome(const ModelStackWithAutoParam& stack, int32_t home) {
	int32_t value = home;
	if (const std::optional<Match> match = find(stack)) {
		match->bound.home = home;
		value = valueOf(match->set, match->bound, match->set.offset[match->control]);
		mirrorEdit(match->set, match->bound, value);
	}
	settingHome_ = true;
	stack.autoParam->setCurrentValueInResponseToUserInput(value, &stack);
	settingHome_ = false;
}

ModelStackWithAutoParam* SoundControls::leadParam(const Roster& roster, const Genre& genre, int32_t part,
                                                  SoundControl control, char* memory) const {
	Set set;
	if (part < 0 || part >= partCount(genre) || genre.parts[part].role == Role::FX
	    || !makeSet(roster, genre, part, 0, set)) {
		return nullptr;
	}
	std::optional<Bound> lead;
	forEachTarget(set, roster.parts[part].rangesOf(set.lane), control, [&](const TargetRange& range) {
		if (perform::isDeepCloseOnly(range.target)) {
			return true; // it moves only at a handover's close: the fader shows what Brightness moves (spec §11.1)
		}
		expand(set, range, [&](Collection collection, uint8_t param, PatchSource source) {
			Bound bound;
			bound.collection = collection;
			bound.param = param;
			bound.source = source;
			AutoParam* autoParam = lead ? nullptr : paramOf(set, bound);
			if (autoParam != nullptr && !autoParam->isAutomated()) {
				lead = bound;
			}
		});
		return !lead; // the first target with a param to show is the lead's
	});
	return lead ? paramStack(set, *lead, paramOf(set, *lead), memory) : nullptr;
}

int32_t SoundControls::homeOf(const ModelStackWithAutoParam& stack) {
	const std::optional<Match> match = find(stack);
	return match ? match->bound.home : stack.autoParam->getCurrentValue();
}

#if ENABLE_SYSEX_TEST
void SoundControls::reportRanges(const Set& set) const {
	// Per control, the range of its first param that moves, as "BRI=-16..16", or 0 if it binds none that does (a delay
	// setup's feedback is bound 0..0 on Space, for the Throw). Short, so that six of them at their widest still fit an
	// event line (120 bytes with its timestamp).
	char text[80] = {};
	size_t used = 0;
	for (int32_t c = 0; c < kNumSoundControls && used < sizeof(text); c++) {
		const UpperName name(static_cast<SoundControl>(c));
		char shortName[4] = {};
		std::copy_n(name.text, 3, shortName);
		const perform::TargetRange* first = nullptr;
		for (int32_t b = set.first[c]; b < set.first[c + 1] && first == nullptr; b++) {
			first = bound_[b].range.low != 0 || bound_[b].range.high != 0 ? &bound_[b].range : nullptr;
		}
		const int written = first == nullptr ? snprintf(text + used, sizeof(text) - used, " %s=0", shortName)
		                                     : snprintf(text + used, sizeof(text) - used, " %s=%d..%d", shortName,
		                                                static_cast<int>(first->low), static_cast<int>(first->high));
		used += written > 0 ? static_cast<size_t>(written) : 0;
	}
	TEST_EVENT("gen_controls ranges part=%u lane=%d%s", static_cast<unsigned>(set.part),
	           set.lane == Lane::None ? -1 : static_cast<int>(set.lane), text);
}

void SoundControls::stress(bool up, int32_t rampTicks) {
	for (int32_t i = 0; i < setCount_; i++) {
		const Set& set = sets_[i];
		for (int32_t b = set.first[0]; b < set.first[kNumSoundControls]; b++) {
			paramsMoved_++;
			armRamp(set, bound_[b], perform::targetValue(bound_[b].range, bound_[b].home, up ? 50 : -50), rampTicks);
		}
	}
}
#endif

#if ENABLE_SYSEX_TEST
bool SoundControls::boundTo(const InstrumentClip* clip) const {
	const auto on = [clip](const Set& set) { return set.clip == clip; };
	return std::any_of(sets_, sets_ + setCount_, on)
	       || std::any_of(outgoingSets_, outgoingSets_ + outgoingSetCount_, on);
}
#endif

void SoundControls::restoreHomes() {
	restoreIn(sets_, setCount_, bound_, mirror_);
	setCount_ = 0;
	boundCount_ = 0;
	midiSetCount_ = 0;
	midiDirty_ &= ~kMidiDirtyActive;
	mirror_ = Mirror{};
}

void SoundControls::restoreOutgoingHomes() {
	restoreIn(outgoingSets_, outgoingSetCount_, outgoingBound_, outgoingMirror_);
	forgetOutgoing();
}

void SoundControls::restoreIn(const Set* sets, int32_t count, const Bound* params, const Mirror& mirror) {
	auto restore = [&](const Set& set) {
		for (int32_t b = set.first[0]; b < set.first[kNumSoundControls]; b++) {
			const Bound& bound = params[b];
			AutoParam* param = paramOf(set, bound);
			if (param == nullptr) {
				continue; // a cable the player deleted
			}
			param->resetInterpolationIncrement(); // a ramp still running mustn't carry on
			if (param->getCurrentValue() != bound.home) {
				snap(set, bound, bound.home);
			}
		}
	};
	for (int32_t i = 0; i < count; i++) {
		restore(sets[i]);
		if (const std::optional<Set> on = mirrored(sets[i], mirror)) {
			restore(*on); // the fallback Riser's row (spec §9.5)
		}
	}
}

} // namespace deluge::generative::firmware
