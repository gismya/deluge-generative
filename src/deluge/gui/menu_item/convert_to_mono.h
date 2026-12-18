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

#include "gui/menu_item/selection.h"

class Sample;

namespace deluge::gui::menu_item {

/// Converts a stereo sample to mono. It offers how (AUTO, MIX L+R, LEFT, RIGHT, AUTO each time); SELECT on one asks
/// for confirmation (context_menu::ConfirmConvertToMono), which converts. Hidden unless the sample is one
/// MonoConverter can convert. Refused with a popup while playback runs or anything records.
///
/// In a vertical menu it's entered, as a picker of its own. In a horizontal menu (the oscillator's, a variant slot's)
/// it's used in place, as the menu's other selections are: SELECT turns through the modes in its column, and a press
/// asks for confirmation.
///
/// Subclasses say which sample: getSample(), and which zone of a multisample oscillator it's in: rangePermission().
class ConvertToMono : public Selection {
public:
	using Selection::Selection;

	/// The sample this item converts, or nullptr if there's none
	[[nodiscard]] virtual Sample* getSample() const = 0;

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override;
	MenuPermission checkPermissionToBeginSession(ModControllableAudio* modControllable, int32_t whichThing,
	                                             ::MultiRange** currentRange) override;
	deluge::vector<std::string_view> getOptions(OptType optType) override;
	// AUTO each time it's entered, or its horizontal menu is opened. Kept between, as a horizontal menu reads every
	// item's value each time it's drawn
	void beginSession(MenuItem* navigatedBackwardFrom) override;
	void parentMenuClosed() override { chosen_ = 0; }
	void readCurrentValue() override { setValue(chosen_); }
	void writeCurrentValue() override { chosen_ = getValue(); }
	MenuItem* selectButtonPress() override;

	/// Choosing a mode changes nothing until it's confirmed
	bool selectEncoderActionEditsInstrument() override { return false; }

	void getColumnLabel(StringBuf& label) override;

protected:
	/// Whether the sample is known, for an item whose sample is in one zone of an oscillator: YES once the sound
	/// editor holds the zone (and getSample() returns its sample), MUST_SELECT_RANGE if one must be picked first, as
	/// checkPermissionToBeginSession() returns them. By default, YES.
	virtual MenuPermission rangePermission(ModControllableAudio* modControllable, int32_t whichThing,
	                                       ::MultiRange** currentRange) {
		return MenuPermission::YES;
	}

private:
	/// The index of the mode chosen
	int32_t chosen_ = 0;

	/// Whether it's used in place in a horizontal menu, rather than entered
	[[nodiscard]] bool usedInPlace() const;

	/// Whether getSample() can be converted. If not, says why in a popup: on a multisample oscillator the item is
	/// there while any zone's sample is stereo, so the zone picked may be mono.
	[[nodiscard]] bool explainIfUnconvertible() const;
};

} // namespace deluge::gui::menu_item
