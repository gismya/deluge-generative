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

#include "gui/l10n/strings.h"
#include "gui/menu_item/selection.h"
#include "storage/audio/mono_wav.h"

class Sample;

namespace deluge::gui::menu_item {

/// Converts a stereo sample to mono. It offers how (AUTO, MIX L+R, LEFT, RIGHT, AUTO each time); SELECT on one asks
/// for confirmation (context_menu::ConfirmConvertToMono), which converts. Hidden unless the sample is one
/// mono_converter can convert. Refused with a popup while playback runs or anything records.
///
/// In a vertical menu it's entered, as a picker of its own. On a horizontal menu's page (the oscillator's, a variant
/// slot's) it's used in place, as the page's other selections are: SELECT turns through the modes in its column, and a
/// press asks for confirmation.
///
/// Subclasses say which sample: getSample(), and which zone of a multisample oscillator it's in: rangePermission().
class ConvertToMono : public Selection {
public:
	using Selection::Selection;

	/// The sample this item converts, or nullptr if there's none
	[[nodiscard]] virtual Sample* getSample() const = 0;

	/// Whether the sample is in one zone of several, which the confirmation then names
	[[nodiscard]] virtual bool isOneOfSeveralZones() const { return false; }

	bool isRelevant(ModControllableAudio* modControllable, int32_t whichThing) const override;
	MenuPermission checkPermissionToBeginSession(ModControllableAudio* modControllable, int32_t whichThing,
	                                             ::MultiRange** currentRange) override;
	deluge::vector<std::string_view> getOptions(OptType optType) override;
	// AUTO each time it's entered, its horizontal menu is opened, or it has converted. Kept between, as a horizontal
	// menu reads every item's value each time it's drawn
	void beginSession(MenuItem* navigatedBackwardFrom) override;
	void parentMenuClosed() override;
	void readCurrentValue() override { setValue(chosen_); }
	void writeCurrentValue() override { chosen_ = getValue(); }
	MenuItem* selectButtonPress() override;

	/// Choosing a mode changes nothing until it's confirmed
	bool selectEncoderActionEditsInstrument() override { return false; }

	void getColumnLabel(StringBuf& label) override;
	/// In place, the shorter title, which the horizontal menu's notification has room for
	[[nodiscard]] std::string_view getName() const override;
	/// Not over the popup a press shows to say why it can't convert, nor over the confirmation it opens
	[[nodiscard]] bool showNotification() const override;

	/// Called by the confirmation once the sample is converted. The mode goes back to AUTO; if the item is hidden now,
	/// the menu it's in (its page, or the list the sound editor goes back to) highlights the item before it rather
	/// than its first.
	void converted();

	/// The mode goes back to AUTO, as after converting: called by the confirmation when a conversion failed, all but a
	/// Replace file refused before anything was written (which goes back to the choice)
	void resetMode();

	/// The name a mode is offered under ("Left")
	static l10n::String nameOf(MonoMode mode);

protected:
	/// Whether the sample is known, for an item whose sample is in one zone of an oscillator: YES once the sound
	/// editor holds the zone (and getSample() returns its sample), MUST_SELECT_RANGE if one must be picked first, as
	/// checkPermissionToBeginSession() returns them. By default, YES.
	virtual MenuPermission rangePermission(ModControllableAudio* modControllable, int32_t whichThing,
	                                       ::MultiRange** currentRange) {
		return MenuPermission::YES;
	}

	/// Whether the item is a column of a horizontal menu's page (when horizontal menus are on). By default, no.
	[[nodiscard]] virtual bool isOnHorizontalMenuPage() const { return false; }

	/// Whether the zone picker heads to this item with no zone held: when its page closes, it's for the picker
	[[nodiscard]] bool zonePickerIsNext() const;

private:
	/// The index of the mode chosen
	int32_t chosen_ = 0;

	/// Whether it's used in place on a horizontal menu's page, rather than entered
	[[nodiscard]] bool usedInPlace() const;

	/// Whether getSample() can be converted. If not, says why in a popup.
	[[nodiscard]] bool explainIfUnconvertible() const;

	/// Once the item is hidden, takes the zone pickers it was reached through out of the sound editor's way back, where
	/// every zone would be mono: each picker right below the item or a menu holding it, with the same page under it
	/// if that's what it was opened from. Forgets what the picker was heading to once none is left on the way back.
	void leaveZonePickerOutOfTheWayBack();

	/// Whether a level of the sound editor's navigation record is the item or a menu holding it (a list, a page, or
	/// a group of pages)
	bool isShownBy(MenuItem* level);

	/// Used in place, the checks entering it would make, when SELECT is pressed: YES to ask for confirmation,
	/// MUST_SELECT_RANGE to pick a zone first, NO having said why not
	MenuPermission permissionToConfirm();
};

} // namespace deluge::gui::menu_item
