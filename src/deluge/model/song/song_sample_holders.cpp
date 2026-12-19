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
#include "definitions.h"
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

/// Points the holders it's given that hold `from` (or, not loaded, name its file) at `to`
class Repointer {
public:
	Repointer(Sample& from, Sample& to) : from_(from), to_(to) {}

	/// A holder, whether its sample plays reversed there, and the synth or kit it's in (nullptr for an audio clip's)
	PLACE_SDRAM_TEXT void repoint(SampleHolder& holder, bool reversed, Instrument* instrument) {
		bool holdsFrom = holder.audioFile == &from_
		                 || (holder.audioFile == nullptr && holder.filePath.equalsCaseIrrespective(&from_.filePath));
		if (!holdsFrom) {
			return;
		}
		if (holder.audioFile != nullptr) {
			// Not manually selected, so the markers stay: they're in frames, and both files have as many
			holder.setAudioFile(&to_, reversed, false);
		}
		// After Replace file the path stays, and the preset on the card already plays the mono file
		if (holder.filePath.equalsCaseIrrespective(&to_.filePath)) {
			return;
		}
		holder.filePath.set(&to_.filePath);
		if (instrument != nullptr) {
			// Not beenEdited(), which also takes the clip's arp settings as the instrument's: only the file changed
			instrument->editedByUser = true;
		}
	}

private:
	Sample& from_;
	Sample& to_;
};

PLACE_SDRAM_TEXT void repointInSound(Sound& sound, Instrument& instrument, Repointer& repointer) {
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
					repointer.repoint(*holder, reversed, &instrument);
				}
			}
		}
	}
}

PLACE_SDRAM_TEXT void repointInOutputs(Output* first, Repointer& repointer) {
	for (Output* output = first; output != nullptr; output = output->next) {
		if (output->type == OutputType::SYNTH) {
			auto* synth = static_cast<SoundInstrument*>(output);
			repointInSound(*synth, *synth, repointer);
		}
		else if (output->type == OutputType::KIT) {
			auto* kit = static_cast<Kit*>(output);
			for (Drum* drum = kit->firstDrum; drum != nullptr; drum = drum->next) {
				if (drum->type == DrumType::SOUND) {
					repointInSound(*static_cast<SoundDrum*>(drum), *kit, repointer);
				}
			}
		}
	}
}

/// Gives the Repointer every SampleHolder the song holds (see repoint()), holders with no file included
PLACE_SDRAM_TEXT void repointInSong(Song& song, Repointer& repointer) {
	for (Clip* clip : AllClips::everywhere(&song)) {
		if (clip->type == ClipType::AUDIO) {
			auto* audioClip = static_cast<AudioClip*>(clip);
			repointer.repoint(audioClip->sampleHolder, audioClip->sampleControls.isCurrentlyReversed(), nullptr);
		}
	}
	repointInOutputs(song.firstOutput, repointer);
	repointInOutputs(song.firstHibernatingInstrument, repointer);
}

} // namespace

PLACE_SDRAM_TEXT void repoint(Song& song, Sample& from, Sample& to) {
	// Our own reason, for the whole walk: once its last holder lets go, `from` could be stolen (freed) by the very
	// cluster allocation that setAudioFile() makes for `to`, and the holders after it are still compared with it
	from.addReason();
	Repointer repointer(from, to);
	repointInSong(song, repointer);
	for (AudioClip* clip : AudioClips::everywhere(&song)) {
		if (clip->sampleHolder.audioFile == &to) {
			clip->renderData.xScroll = -1; // Its waveform was drawn from the old Sample
		}
	}
	from.removeReason("E474"); // With no holder left, it's stealable from now on: don't use `from` after this
}

} // namespace deluge::song_sample_holders
