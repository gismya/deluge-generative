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
#include "model/settings/runtime_feature_settings.h"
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
    ModeOption{MonoMode::LEFT, l10n::String::STRING_FOR_LEFT_CHANNEL, l10n::String::STRING_FOR_LEFT_CHANNEL_SHORT},
    ModeOption{MonoMode::RIGHT, l10n::String::STRING_FOR_RIGHT_CHANNEL, l10n::String::STRING_FOR_RIGHT_CHANNEL_SHORT},
};

} // namespace

bool ConvertToMono::isRelevant(ModControllableAudio* /*modControllable*/, int32_t /*whichThing*/) const {
	return mono_converter::isConvertible(getSample());
}

void ConvertToMono::beginSession(MenuItem* navigatedBackwardFrom) {
	chosen_ = 0;
	Selection::beginSession(navigatedBackwardFrom);
}

bool ConvertToMono::zonePickerIsNext() const {
	return multiRangeMenu.menuItemHeadingTo == this && soundEditor.currentMultiRange == nullptr;
}

void ConvertToMono::parentMenuClosed() {
	// Its page closes for the zone picker when a zone must be picked before converting: the mode was chosen first
	if (!zonePickerIsNext()) {
		chosen_ = 0;
	}
}

bool ConvertToMono::usedInPlace() const {
	// As HorizontalMenu::renderingStyle(). Not from `parent`, which the menu sets only after its beginSession() has
	// highlighted its current item, checking the item's permission.
	return isOnHorizontalMenuPage() && display->haveOLED()
	       && runtimeFeatureSettings.isOn(RuntimeFeatureSettingType::HorizontalMenus);
}

bool ConvertToMono::explainIfUnconvertible() const {
	Sample const* sample = getSample();
	if (mono_converter::isConvertible(sample)) {
		return true;
	}
	using enum l10n::String;
	l10n::String why = STRING_FOR_NO_SAMPLE;
	if (sample != nullptr) {
		why = (sample->numChannels == 1) ? STRING_FOR_ALREADY_MONO : STRING_FOR_CANT_CONVERT;
	}
	display->displayPopup(l10n::get(why));
	return false;
}

MenuPermission ConvertToMono::checkPermissionToBeginSession(ModControllableAudio* modControllable, int32_t whichThing,
                                                            ::MultiRange** currentRange) {
	// Highlighted again on its page after the zone picker was left without a zone: that trip is over, so leaving the
	// page now resets the mode (parentMenuClosed()). Whatever sends it to the picker again sets this after asking. Not
	// while a picker is still in the way back (a zone picked earlier on the way here): BACK goes through it.
	bool inZonePicker = soundEditor.getCurrentMenuItem() == &multiRangeMenu;
	if (zonePickerIsNext()) {
		auto* record = soundEditor.menuItemNavigationRecord;
		auto* recordEnd = record + soundEditor.navigationDepth + 1;
		if (std::find(record, recordEnd, &multiRangeMenu) == recordEnd) {
			multiRangeMenu.menuItemHeadingTo = nullptr;
		}
	}
	if (!isRelevant(modControllable, whichThing)) {
		return MenuPermission::NO;
	}
	// A horizontal menu asks this when its column is merely highlighted, so there it shows no popups:
	// permissionToConfirm() makes the checks when SELECT is pressed
	bool inPlace = usedInPlace();
	if (!inPlace && context_menu::ConfirmConvertToMono::refuseIfBusy()) {
		return MenuPermission::NO;
	}
	MenuPermission permission = rangePermission(modControllable, whichThing, currentRange);
	if (permission != MenuPermission::YES) {
		return permission;
	}
	if (inPlace) {
		// The item is there while any zone can be converted. If the zone held (picked for another column) can't
		// be, another zone is picked, as when none is held.
		bool pickAnother = isOneOfSeveralZones() && !mono_converter::isConvertible(getSample());
		if (!pickAnother) {
			return MenuPermission::YES;
		}
		if (!inZonePicker || multiRangeMenu.menuItemHeadingTo != this) {
			return MenuPermission::MUST_SELECT_RANGE;
		}
		// Just picked in the zone picker: say why below, and stay there for another pick rather than opening it again
	}
	return explainIfUnconvertible() ? MenuPermission::YES : MenuPermission::NO;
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

std::string_view ConvertToMono::getName() const {
	return usedInPlace() ? getTitle() : Selection::getName();
}

bool ConvertToMono::showNotification() const {
	// After a column press, which may have shown why it can't convert or opened the confirmation. A notification
	// already showing (from the column highlighted before) doesn't count.
	return getCurrentUI() == &soundEditor && !display->hasPopupOfType(PopupType::GENERAL);
}

MenuPermission ConvertToMono::permissionToConfirm() {
	if (context_menu::ConfirmConvertToMono::refuseIfBusy()) {
		return MenuPermission::NO;
	}
	MenuPermission permission = checkPermissionToBeginSession(
	    soundEditor.currentModControllable, soundEditor.currentSourceIndex, &soundEditor.currentMultiRange);
	if (permission == MenuPermission::YES && !explainIfUnconvertible()) {
		return MenuPermission::NO;
	}
	return permission;
}

MenuItem* ConvertToMono::selectButtonPress() {
	MenuPermission permission = MenuPermission::YES;
	if (usedInPlace()) {
		permission = permissionToConfirm();
	}
	// Entered, the checks were made on entering, but playback may have started since
	else if (context_menu::ConfirmConvertToMono::refuseIfBusy() || !explainIfUnconvertible()) {
		permission = MenuPermission::NO;
	}
	MenuItem* destination = NO_NAVIGATION; // NOLINT(cppcoreguidelines-pro-type-cstyle-cast): the cast is in the macro
	if (permission == MenuPermission::MUST_SELECT_RANGE) {
		// Highlighted with no zone it can convert held (a page switch lands on it): pick one first, as a column press
		// does, in this item's oscillator
		if (int32_t source = getSourceIndexForRangeSelection(); source >= 0) {
			soundEditor.setCurrentSource(source);
		}
		soundEditor.currentMultiRange = nullptr;
		multiRangeMenu.menuItemHeadingTo = this;
		destination = &multiRangeMenu;
	}
	else if (permission == MenuPermission::YES) {
		auto& confirmation = context_menu::getConfirmConvertToMono();
		confirmation.item = this;
		confirmation.mode = kModeOptions[std::clamp<int32_t>(getValue(), 0, kModeOptions.size() - 1)].mode;
		if (confirmation.setupAndCheckAvailability()) {
			// The notification of the column's last turn would stay over the confirmation's title
			if (display->hasPopupOfType(PopupType::NOTIFICATION)) {
				display->cancelPopup();
			}
			openUI(&confirmation);
		}
	}
	return destination;
}

void ConvertToMono::resetMode() {
	chosen_ = 0;
	setValue(0);
}

l10n::String ConvertToMono::nameOf(MonoMode mode) {
	auto option = std::ranges::find(kModeOptions, mode, &ModeOption::mode);
	return (option != kModeOptions.end()) ? option->name : l10n::String::STRING_FOR_AUTO;
}

bool ConvertToMono::isShownBy(MenuItem* level) {
	if (level == this) {
		return true;
	}
	if (level == nullptr || !level->isSubmenu()) {
		return false;
	}
	auto* menu = static_cast<Submenu*>(level);
	// A group of pages (the oscillators') has none of its pages' items in its own list
	if (menu->renderingStyle() == Submenu::RenderingStyle::HORIZONTAL) {
		return static_cast<HorizontalMenu*>(menu)->hasItem(this);
	}
	return std::ranges::contains(menu->getItems(), this);
}

void ConvertToMono::leaveZonePickerOutOfTheWayBack() {
	if (multiRangeMenu.menuItemHeadingTo != this) {
		return;
	}
	MenuItem** record = soundEditor.menuItemNavigationRecord;
	uint8_t& depth = soundEditor.navigationDepth;
	// From the top, each zone picker that led to what shows the item. Entered: [list, picker, item] becomes [list,
	// item]. In place: [page, picker, page] becomes [page]; [list, page, picker, group] (a zone picked on a page
	// entered from the SOUND list leads to the group of pages holding it) becomes [list, page, group]; and a picker
	// at the root (opened by a shortcut pad, maybe for another column) goes too: [picker, page] becomes [page].
	while (depth >= 1 && record[depth - 1] == &multiRangeMenu && isShownBy(record[depth])) {
		record[depth - 1] = record[depth];
		depth--;
		if (depth >= 1 && record[depth - 1] == record[depth]) {
			depth--;
		}
	}
	// A picker still on the way back keeps what it heads to, which BACK onto it looks up
	MenuItem** recordEnd = record + depth + 1;
	if (std::find(record, recordEnd, &multiRangeMenu) == recordEnd) {
		multiRangeMenu.menuItemHeadingTo = nullptr;
	}
}

void ConvertToMono::converted() {
	resetMode();
	if (isRelevant(soundEditor.currentModControllable, soundEditor.currentSourceIndex)) {
		return;
	}
	leaveZonePickerOutOfTheWayBack();
	// Hidden now (it converted the last stereo sample): the menu it's in highlights the item before it, rather than
	// its first. Used in place, that's the menu shown, which may be a group of pages (the oscillators') with `parent`
	// one of them. Entered, it's the list the sound editor goes back to, below the item in the navigation record (the
	// zone picker is out of the way now): its beginSession() keeps the focus set here, as the item it comes back from
	// isn't relevant any more.
	Submenu* menu = nullptr;
	if (usedInPlace()) {
		MenuItem* shown = soundEditor.getCurrentMenuItem();
		if (shown->isSubmenu()) {
			menu = static_cast<Submenu*>(shown);
		}
	}
	else {
		for (int32_t depth = soundEditor.navigationDepth - 1; depth >= 0 && menu == nullptr; depth--) {
			MenuItem* level = soundEditor.menuItemNavigationRecord[depth];
			if (level != nullptr && level->isSubmenu()) {
				menu = static_cast<Submenu*>(level);
			}
		}
	}
	if (menu == nullptr) {
		return;
	}
	auto& items = (parent != nullptr) ? parent->getItems() : menu->getItems();
	auto self = std::ranges::find(items, this);
	if (self == items.end()) {
		return;
	}
	auto before = std::find_if(std::make_reverse_iterator(self), items.rend(), isItemRelevant);
	if (before != items.rend()) {
		menu->focusChild(*before);
	}
}

} // namespace deluge::gui::menu_item
