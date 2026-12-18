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
#include "gui/menu_item/sample/round_robin.h"
#include "gui/menu_item/sample/utils.h"
#include "gui/ui/sound_editor.h"
#include "model/sample/sample.h"
#include "model/sample/sample_holder_for_voice.h"
#include "processing/sound/sound.h"
#include "storage/audio/mono_converter.h"
#include "storage/multi_range/multisample_range.h"

namespace deluge::gui::menu_item::sample {

/// The Sample a holder plays, or nullptr if it has none
inline Sample* sampleIn(AudioFileHolder const* holder) {
	if (holder == nullptr || holder->audioFile == nullptr || holder->audioFile->type != AudioFileType::SAMPLE) {
		return nullptr;
	}
	return static_cast<Sample*>(holder->audioFile);
}

/// Whether the oscillator has several zones
inline bool hasSeveralZones(uint8_t sourceId) {
	Sound* sound = soundEditor.currentSound;
	return sound != nullptr && sound->sources[sourceId].ranges.getNumElements() > 1;
}

/// Converts the sample of the zone the oscillator's file browser loads into: its only zone (a kit row's), or on a
/// multisample oscillator the zone picked for it. There while any zone's sample is stereo. Like the file browser, it
/// steps aside on an oscillator using variants: each slot has its own (VariantConvertToMono).
class ConvertToMono final : public menu_item::ConvertToMono {
public:
	ConvertToMono(l10n::String newName, l10n::String newTitle, uint8_t sourceId)
	    : menu_item::ConvertToMono(newName, newTitle), sourceId_(sourceId) {}

	[[nodiscard]] Sample* getSample() const override {
		MultisampleRange* zone = getRoundRobinRange(sourceId_);
		return (zone != nullptr) ? sampleIn(zone->getVariantHolder(0)) : nullptr;
	}

	bool isRelevant(ModControllableAudio* modControllable, int32_t /*whichThing*/) const override {
		if (getCurrentClip()->type == ClipType::AUDIO || !isSampleModeSample(modControllable, sourceId_)) {
			return false;
		}
		Source& source = static_cast<Sound*>(modControllable)->sources[sourceId_];
		if (sourceUsesVariants(source)) {
			return false;
		}
		for (int32_t z = 0; z < source.ranges.getNumElements(); z++) {
			auto* zone = static_cast<MultisampleRange*>(source.ranges.getElement(z));
			if (MonoConverter::isConvertible(sampleIn(zone->getVariantHolder(0)))) {
				return true;
			}
		}
		return false;
	}

	[[nodiscard]] bool isOneOfSeveralZones() const override { return hasSeveralZones(sourceId_); }

	// The zone picked stays picked while it's highlighted, as for the oscillator's TRANSPOSE
	bool isRangeDependent() override { return true; }
	[[nodiscard]] int32_t getSourceIndexForRangeSelection() const override { return sourceId_; }

protected:
	MenuPermission rangePermission(ModControllableAudio* modControllable, int32_t /*whichThing*/,
	                               ::MultiRange** currentRange) override {
		MenuPermission permission = soundEditor.checkPermissionToBeginSessionForRangeSpecificParam(
		    static_cast<Sound*>(modControllable), sourceId_, currentRange);
		if (permission == MenuPermission::YES) {
			soundEditor.setCurrentSource(sourceId_); // So getSample() finds the zone
		}
		return permission;
	}

	/// The oscillator's page
	[[nodiscard]] bool isOnHorizontalMenuPage() const override { return true; }

private:
	uint8_t sourceId_;
};

/// Converts one variant slot's sample, in the zone the slot's page is for
class VariantConvertToMono final : public menu_item::ConvertToMono {
public:
	VariantConvertToMono(l10n::String newName, l10n::String newTitle, uint8_t sourceId, uint8_t slotIndex)
	    : menu_item::ConvertToMono(newName, newTitle), sourceId_(sourceId), slotIndex_(slotIndex) {}

	[[nodiscard]] Sample* getSample() const override {
		MultisampleRange* zone = getRoundRobinRange(sourceId_);
		return (zone != nullptr) ? sampleIn(zone->getVariantHolder(slotIndex_)) : nullptr;
	}

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		return isSampleModeSample(modControllable, sourceId_)
		       && menu_item::ConvertToMono::isRelevant(modControllable, whichThing);
	}

	[[nodiscard]] bool isOneOfSeveralZones() const override { return hasSeveralZones(sourceId_); }

	// See RoundRobinSlot: the slot's page edits one zone
	bool isRangeDependent() override { return true; }
	[[nodiscard]] int32_t getSourceIndexForRangeSelection() const override { return sourceId_; }

protected:
	MenuPermission rangePermission(ModControllableAudio* modControllable, int32_t /*whichThing*/,
	                               ::MultiRange** currentRange) override {
		return checkVariantHolderPermission(modControllable, sourceId_, slotIndex_, currentRange);
	}

	/// The slot's page
	[[nodiscard]] bool isOnHorizontalMenuPage() const override { return true; }

private:
	uint8_t sourceId_;
	uint8_t slotIndex_;
};

} // namespace deluge::gui::menu_item::sample
