#include "gui/menu_item/sample/utils.h"

#include "model/sample/sample.h"
#include "processing/sound/sound.h"
#include "processing/source.h"

#include "processing/sound/synth_mode_traits.h"
#include "storage/audio/audio_file_holder.h"
#include <model/clip/audio_clip.h>
#include <model/song/song.h>

namespace deluge::gui {

bool isSampleModeSample(ModControllableAudio* modControllable, int32_t whichThing) {
	const auto sound = static_cast<Sound*>(modControllable);
	Source& source = sound->sources[whichThing];

	return synth_mode::allowsSampleOscillators(sound->synthMode) && source.oscType == OscType::SAMPLE
	       && source.hasAtLeastOneAudioFileLoaded();
}

SampleControls& getCurrentSampleControls(int32_t whichThing) {
	if (AudioClip* audioClip = getCurrentAudioClip(); audioClip != nullptr) {
		return audioClip->sampleControls;
	}

	Source& source = soundEditor.currentSound->sources[whichThing];
	return source.sampleControls;
}

Sample* sampleIn(AudioFileHolder const* holder) {
	if (holder == nullptr || holder->audioFile == nullptr || holder->audioFile->type != AudioFileType::SAMPLE) {
		return nullptr;
	}
	return static_cast<Sample*>(holder->audioFile);
}

bool hasSeveralZones(int32_t sourceId) {
	Sound* sound = soundEditor.currentSound;
	return sound != nullptr && sound->sources[sourceId].ranges.getNumElements() > 1;
}

} // namespace deluge::gui
