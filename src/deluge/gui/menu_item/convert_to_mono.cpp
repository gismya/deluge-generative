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
#include "gui/context_menu/convert_to_mono.h"
#include "gui/l10n/l10n.h"
#include "gui/ui/ui.h"
#include "hid/display/display.h"
#include "storage/audio/mono_converter.h"
#include <algorithm>
#include <array>

namespace deluge::gui::menu_item {

namespace {

/// The modes in the order they're offered, the first being the default
constexpr std::array kModes{MonoMode::AUTO, MonoMode::MIX, MonoMode::LEFT, MonoMode::RIGHT};

} // namespace

bool ConvertToMono::isRelevant(ModControllableAudio* /*modControllable*/, int32_t /*whichThing*/) const {
	return MonoConverter::isConvertible(getSample());
}

MenuPermission ConvertToMono::checkPermissionToBeginSession(ModControllableAudio* modControllable, int32_t whichThing,
                                                            MultiRange** /*currentRange*/) {
	if (!isRelevant(modControllable, whichThing)) {
		return MenuPermission::NO;
	}
	if (auto why = context_menu::ConvertToMono::refusal()) {
		display->displayPopup(l10n::get(*why));
		return MenuPermission::NO;
	}
	return MenuPermission::YES;
}

deluge::vector<std::string_view> ConvertToMono::getOptions(OptType /*optType*/) {
	using enum l10n::String;
	return {l10n::getView(STRING_FOR_AUTO), l10n::getView(STRING_FOR_MIX_LEFT_AND_RIGHT),
	        l10n::getView(STRING_FOR_LEFT_CHANNEL), l10n::getView(STRING_FOR_RIGHT_CHANNEL)};
}

MenuItem* ConvertToMono::selectButtonPress() {
	auto& confirmation = context_menu::getConvertToMono();
	confirmation.item = this;
	confirmation.mode = kModes[std::clamp<int32_t>(getValue(), 0, kModes.size() - 1)];
	if (confirmation.setupAndCheckAvailability()) {
		openUI(&confirmation);
	}
	return NO_NAVIGATION; // NOLINT(cppcoreguidelines-pro-type-cstyle-cast): the cast is in the macro
}

} // namespace deluge::gui::menu_item
