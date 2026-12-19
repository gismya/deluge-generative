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

/// Converts the sample of one slot of the zone the sound editor holds on an oscillator: slot 0 is the zone's own
/// sample, 1 to 3 its variants. On the oscillator's page or the slot's.
class ZoneConvertToMono : public menu_item::ConvertToMono {
public:
	ZoneConvertToMono(l10n::String newName, l10n::String newTitle, uint8_t sourceId, uint8_t slotIndex)
	    : menu_item::ConvertToMono(newName, newTitle), sourceId_(sourceId), slotIndex_(slotIndex) {}

	[[nodiscard]] Sample* getSample() const override {
		MultisampleRange* zone = getRoundRobinRange(sourceId_);
		return (zone != nullptr) ? sampleIn(zone->getVariantHolder(slotIndex_)) : nullptr;
	}

	[[nodiscard]] bool isOneOfSeveralZones() const override { return hasSeveralZones(sourceId_); }

	// The zone picked stays picked while it's highlighted, as for the oscillator's TRANSPOSE (see RoundRobinSlot for a
	// slot's page, which edits one zone)
	bool isRangeDependent() override { return true; }
	[[nodiscard]] int32_t getSourceIndexForRangeSelection() const override { return sourceId_; }

protected:
	/// The oscillator's page or the slot's
	[[nodiscard]] bool isOnHorizontalMenuPage() const override { return true; }

	uint8_t sourceId_;
	uint8_t slotIndex_;
};

/// Converts the sample of the zone the oscillator's file browser loads into: its only zone (a kit row's), or on a
/// multisample oscillator the zone picked for it. There while any zone's sample is stereo. Like the file browser, it
/// steps aside on an oscillator using variants: each slot has its own (VariantConvertToMono).
class ConvertToMono final : public ZoneConvertToMono {
public:
	ConvertToMono(l10n::String newName, l10n::String newTitle, uint8_t sourceId)
	    : ZoneConvertToMono(newName, newTitle, sourceId, 0) {}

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
			if (mono_converter::isConvertible(sampleIn(zone->getVariantHolder(0)))) {
				return true;
			}
		}
		return false;
	}

protected:
	MenuPermission rangePermission(ModControllableAudio* modControllable, int32_t /*whichThing*/,
	                               ::MultiRange** currentRange) override {
		MenuPermission permission = soundEditor.checkPermissionToBeginSessionForRangeSpecificParam(
		    static_cast<Sound*>(modControllable), sourceId_, currentRange);
		if (permission == MenuPermission::YES) {
			soundEditor.setCurrentSource(sourceId_); // So getSample() finds the zone
		}
		// MUST_SELECT_RANGE changes nothing: a page asks this when the column is only highlighted (switching to the
		// page), and the zone held, another oscillator's, stays held until the picker is entered (parentMenuClosed())
		return permission;
	}

public:
	void parentMenuClosed() override {
		menu_item::ConvertToMono::parentMenuClosed();
		if (zonePickerIsNext()) {
			// The page closes for the zone picker. A column press enters it without asking the item's source (SELECT
			// and the lists do: getSourceIndexForRangeSelection()), and it shows the sound editor's: this
			// oscillator's, with none held.
			soundEditor.setCurrentSource(sourceId_);
			soundEditor.currentMultiRange = nullptr;
		}
	}
};

/// Converts one variant slot's sample, in the zone the slot's page is for
class VariantConvertToMono final : public ZoneConvertToMono {
public:
	using ZoneConvertToMono::ZoneConvertToMono;

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override {
		return isSampleModeSample(modControllable, sourceId_)
		       && menu_item::ConvertToMono::isRelevant(modControllable, whichThing);
	}

protected:
	MenuPermission rangePermission(ModControllableAudio* modControllable, int32_t /*whichThing*/,
	                               ::MultiRange** currentRange) override {
		return checkVariantHolderPermission(modControllable, sourceId_, slotIndex_, currentRange);
	}
};

} // namespace deluge::gui::menu_item::sample
