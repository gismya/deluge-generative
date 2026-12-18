#pragma once

#include <cstdint>

class AudioFileHolder;
class ModControllableAudio;
class Sample;
class SampleControls;

namespace deluge::gui {

bool isSampleModeSample(ModControllableAudio* modControllable, int32_t whichThing);
SampleControls& getCurrentSampleControls(int32_t whichThing);

/// The Sample a holder plays, or nullptr if it has none (or it's a wavetable)
Sample* sampleIn(AudioFileHolder const* holder);

/// Whether the sound editor's sound's oscillator has several zones
bool hasSeveralZones(int32_t sourceId);

} // namespace deluge::gui

using deluge::gui::getCurrentSampleControls;
using deluge::gui::isSampleModeSample;
