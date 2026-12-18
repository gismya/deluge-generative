/*
 * Copyright (c) 2026 Synthstrom Audible Limited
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

#include "model/song/song_sample_holders.h"
#include "model/clip/audio_clip.h"
#include "model/drum/drum.h"
#include "model/instrument/kit.h"
#include "model/sample/sample.h"
#include "model/sample/sample_holder.h"
#include "model/song/clip_iterators.h"
#include "model/song/song.h"
#include "processing/sound/sound.h"
#include "processing/sound/sound_drum.h"
#include "processing/sound/sound_instrument.h"
#include "processing/source.h"
#include "storage/multi_range/multisample_range.h"

namespace deluge::song_sample_holders {

namespace {

/// Gets each SampleHolder forEach() finds, whether its sample plays reversed there, and the synth or kit it's in
/// (nullptr for an audio clip's).
class Visitor {
public:
	virtual ~Visitor() = default;
	virtual void visit(SampleHolder& holder, bool reversed, Instrument* instrument) = 0;
};

void visitSound(Sound& sound, Instrument& instrument, Visitor& visitor) {
	for (Source& source : sound.sources) {
		// Not by oscType: switching to SAW, DX7, ... keeps the ranges and their loaded Samples, which come back
		// when it's switched to SAMPLE again. Only WAVETABLE replaces them (hasMultisampleRanges() is false then).
		if (!source.hasMultisampleRanges()) {
			continue;
		}
		bool reversed = source.sampleControls.isCurrentlyReversed();
		for (int32_t r = 0; r < source.ranges.getNumElements(); r++) {
			auto* range = static_cast<MultisampleRange*>(source.ranges.getElement(r));
			for (uint8_t slot = 0; slot < kMaxRoundRobinSlots; slot++) {
				SampleHolderForVoice* holder = range->getVariantHolder(slot);
				if (holder != nullptr) {
					visitor.visit(*holder, reversed, &instrument);
				}
			}
		}
	}
}

void visitOutputs(Output* first, Visitor& visitor) {
	for (Output* output = first; output != nullptr; output = output->next) {
		if (output->type == OutputType::SYNTH) {
			auto* synth = static_cast<SoundInstrument*>(output);
			visitSound(*synth, *synth, visitor);
		}
		else if (output->type == OutputType::KIT) {
			auto* kit = static_cast<Kit*>(output);
			for (Drum* drum = kit->firstDrum; drum != nullptr; drum = drum->next) {
				if (drum->type == DrumType::SOUND) {
					visitSound(*static_cast<SoundDrum*>(drum), *kit, visitor);
				}
			}
		}
	}
}

class Repointer final : public Visitor {
public:
	Repointer(Sample& from, Sample& to) : from_(from), to_(to) {}

	void visit(SampleHolder& holder, bool reversed, Instrument* instrument) override {
		bool holdsFrom = holder.audioFile == &from_
		                 || (holder.audioFile == nullptr && holder.filePath.equalsCaseIrrespective(&from_.filePath));
		if (!holdsFrom) {
			return;
		}
		holder.filePath.set(&to_.filePath);
		if (holder.audioFile != nullptr) {
			// Not manually selected, so the markers stay: they're in frames, and both files have as many
			holder.setAudioFile(&to_, reversed, false);
		}
		if (instrument != nullptr) {
			// Not beenEdited(), which also takes the clip's arp settings as the instrument's: only the file changed
			instrument->editedByUser = true;
		}
	}

private:
	Sample& from_;
	Sample& to_;
};

/// Calls the visitor for every SampleHolder the song holds (see repoint()), holders with no file included
void forEach(Song& song, Visitor& visitor) {
	for (Clip* clip : AllClips::everywhere(&song)) {
		if (clip->type == ClipType::AUDIO) {
			auto* audioClip = static_cast<AudioClip*>(clip);
			visitor.visit(audioClip->sampleHolder, audioClip->sampleControls.isCurrentlyReversed(), nullptr);
		}
	}
	visitOutputs(song.firstOutput, visitor);
	visitOutputs(song.firstHibernatingInstrument, visitor);
}

} // namespace

void repoint(Song& song, Sample& from, Sample& to) {
	// Our own reason, for the whole walk: once its last holder lets go, `from` could be stolen (freed) by the very
	// cluster allocation that setAudioFile() makes for `to`, and the holders after it are still compared with it
	from.addReason();
	Repointer repointer(from, to);
	forEach(song, repointer);
	for (AudioClip* clip : AudioClips::everywhere(&song)) {
		if (clip->sampleHolder.audioFile == &to) {
			clip->renderData.xScroll = -1; // Its waveform was drawn from the old Sample
		}
	}
	from.removeReason("E474"); // With no holder left, it's stealable from now on: don't use `from` after this
}

} // namespace deluge::song_sample_holders
