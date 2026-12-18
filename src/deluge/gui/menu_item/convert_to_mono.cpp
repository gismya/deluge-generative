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

#include "gui/menu_item/convert_to_mono.h"
#include "gui/context_menu/confirm_convert_to_mono.h"
#include "gui/l10n/l10n.h"
#include "gui/menu_item/horizontal_menu.h"
#include "gui/menu_item/multi_range.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "hid/display/display.h"
#include "model/sample/sample.h"
#include "storage/audio/mono_converter.h"
#include <algorithm>
#include <array>

namespace deluge::gui::menu_item {

namespace {

/// A mode as it's offered: its name, and the shorter one a horizontal menu's column shows
struct ModeOption {
	MonoMode mode;
	l10n::String name;
	l10n::String shortName;
};

/// The modes in the order they're offered, the first being the default
constexpr std::array kModeOptions{
    ModeOption{MonoMode::AUTO, l10n::String::STRING_FOR_AUTO, l10n::String::STRING_FOR_AUTO},
    ModeOption{MonoMode::MIX, l10n::String::STRING_FOR_MIX_LEFT_AND_RIGHT,
               l10n::String::STRING_FOR_MIX_LEFT_AND_RIGHT_SHORT},
    ModeOption{MonoMode::LEFT, l10n::String::STRING_FOR_LEFT_CHANNEL, l10n::String::STRING_FOR_LEFT_CHANNEL},
    ModeOption{MonoMode::RIGHT, l10n::String::STRING_FOR_RIGHT_CHANNEL, l10n::String::STRING_FOR_RIGHT_CHANNEL},
};

} // namespace

bool ConvertToMono::isRelevant(ModControllableAudio* /*modControllable*/, int32_t /*whichThing*/) const {
	return MonoConverter::isConvertible(getSample());
}

void ConvertToMono::beginSession(MenuItem* navigatedBackwardFrom) {
	chosen_ = 0;
	Selection::beginSession(navigatedBackwardFrom);
}

bool ConvertToMono::usedInPlace() const {
	return parent != nullptr && parent->renderingStyle() == Submenu::HORIZONTAL;
}

bool ConvertToMono::explainIfUnconvertible() const {
	Sample const* sample = getSample();
	if (MonoConverter::isConvertible(sample)) {
		return true;
	}
	bool isMono = sample != nullptr && sample->numChannels == 1;
	display->displayPopup(
	    l10n::get(isMono ? l10n::String::STRING_FOR_ALREADY_MONO : l10n::String::STRING_FOR_NO_SAMPLE));
	return false;
}

MenuPermission ConvertToMono::checkPermissionToBeginSession(ModControllableAudio* modControllable, int32_t whichThing,
                                                            ::MultiRange** currentRange) {
	if (!isRelevant(modControllable, whichThing)) {
		return MenuPermission::NO;
	}
	// A horizontal menu asks this when its column is merely highlighted, so there it's refused when SELECT is pressed
	bool inPlace = usedInPlace();
	if (!inPlace && context_menu::ConfirmConvertToMono::refuseIfBusy()) {
		return MenuPermission::NO;
	}
	MenuPermission permission = rangePermission(modControllable, whichThing, currentRange);
	if (permission == MenuPermission::YES && !inPlace && !explainIfUnconvertible()) {
		return MenuPermission::NO;
	}
	return permission;
}

deluge::vector<std::string_view> ConvertToMono::getOptions(OptType optType) {
	deluge::vector<std::string_view> options;
	for (ModeOption const& option : kModeOptions) {
		options.push_back(l10n::getView(optType == OptType::SHORT ? option.shortName : option.name));
	}
	return options;
}

void ConvertToMono::getColumnLabel(StringBuf& label) {
	label.append(l10n::get(l10n::String::STRING_FOR_MONO));
}

MenuItem* ConvertToMono::selectButtonPress() {
	if (usedInPlace()) {
		// Not entered, so the checks entering makes are made here
		if (context_menu::ConfirmConvertToMono::refuseIfBusy()) {
			return NO_NAVIGATION; // NOLINT(cppcoreguidelines-pro-type-cstyle-cast): the cast is in the macro
		}
		switch (checkPermissionToBeginSession(soundEditor.currentModControllable, soundEditor.currentSourceIndex,
		                                      &soundEditor.currentMultiRange)) {
		case MenuPermission::YES:
			if (!explainIfUnconvertible()) {
				return NO_NAVIGATION; // NOLINT(cppcoreguidelines-pro-type-cstyle-cast): the cast is in the macro
			}
			break;
		case MenuPermission::MUST_SELECT_RANGE:
			// Highlighted with no zone picked (a page switch lands on it): pick one first, as a column press does
			soundEditor.currentMultiRange = nullptr;
			multiRangeMenu.menuItemHeadingTo = this;
			return &multiRangeMenu;
		case MenuPermission::NO:
			return NO_NAVIGATION; // NOLINT(cppcoreguidelines-pro-type-cstyle-cast): the cast is in the macro
		}
	}
	auto& confirmation = context_menu::getConfirmConvertToMono();
	confirmation.item = this;
	confirmation.mode = kModeOptions[std::clamp<int32_t>(getValue(), 0, kModeOptions.size() - 1)].mode;
	if (confirmation.setupAndCheckAvailability()) {
		openUI(&confirmation);
	}
	return NO_NAVIGATION; // NOLINT(cppcoreguidelines-pro-type-cstyle-cast): the cast is in the macro
}

} // namespace deluge::gui::menu_item
