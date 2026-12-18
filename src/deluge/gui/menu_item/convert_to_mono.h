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

/// Converts a stereo sample to mono. Entering it shows how (AUTO, MIX L+R, LEFT, RIGHT, AUTO each time); SELECT on
/// one asks for confirmation (context_menu::ConvertToMono), which converts. Hidden unless the sample is one
/// MonoConverter can convert. Refused with a popup while playback runs or anything records.
///
/// Subclasses say which sample: getSample().
class ConvertToMono : public Selection {
public:
	using Selection::Selection;

	/// The sample this item converts, or nullptr if there's none
	[[nodiscard]] virtual Sample* getSample() const = 0;

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override;
	MenuPermission checkPermissionToBeginSession(ModControllableAudio* modControllable, int32_t whichThing,
	                                             MultiRange** currentRange) override;
	deluge::vector<std::string_view> getOptions(OptType optType) override;
	void readCurrentValue() override { setValue(0); } // AUTO, every time
	MenuItem* selectButtonPress() override;
};

} // namespace deluge::gui::menu_item
