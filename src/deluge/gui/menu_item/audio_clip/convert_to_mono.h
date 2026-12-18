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

#pragma once

#include "gui/menu_item/convert_to_mono.h"
#include "gui/menu_item/sample/convert_to_mono.h"
#include "model/clip/audio_clip.h"
#include "model/sample/sample.h"
#include "model/song/song.h"

namespace deluge::gui::menu_item::audio_clip {

/// Converts the audio clip's sample to mono
class ConvertToMono final : public menu_item::ConvertToMono {
public:
	using menu_item::ConvertToMono::ConvertToMono;

	[[nodiscard]] Sample* getSample() const override {
		Clip* clip = getCurrentClip();
		if (clip == nullptr || clip->type != ClipType::AUDIO) {
			return nullptr;
		}
		return sample::sampleIn(&static_cast<AudioClip*>(clip)->sampleHolder);
	}
};

} // namespace deluge::gui::menu_item::audio_clip
