/*
 * Copyright © 2026 Lars Johansson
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

#include "gui/menu_item/generative/midi_out_menu.h"
#include "definitions.h"
#include "generative/core/midi_routing.h"
#include "generative/firmware/midi_routing.h"
#include "gui/l10n/l10n.h"
#include "gui/menu_item/generative/genre_rows.h"
#include "gui/menu_item/generative/row_value.h"
#include "gui/menu_item/integer.h"
#include "gui/menu_item/selection.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "io/midi/test_port.h"
#include <array>

namespace deluge::gui::menu_item::generative {

using deluge::generative::formatMidiCcNumber;
using deluge::generative::kMidiRowLabelMaxChars;
using deluge::generative::kNumSoundControls;
using deluge::generative::MidiCc;
using deluge::generative::midiCcControlName;
using deluge::generative::MidiRoute;
using deluge::generative::MidiRouting;
using deluge::generative::midiRoutingRowName;
using deluge::generative::midiRowPartNames;
using deluge::generative::SoundControl;
using deluge::generative::firmware::midiRouting;

namespace {

constexpr const char* kChannelLabels[MidiRoute::kMaxChannel] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "16",
};

constexpr std::array<l10n::String, MidiRouting::kRows> kRowStrings = {
    l10n::String::STRING_FOR_MIDI_ROW_DRUMS,    l10n::String::STRING_FOR_MIDI_ROW_BASS,
    l10n::String::STRING_FOR_MIDI_ROW_CHORDS,   l10n::String::STRING_FOR_MIDI_ROW_PAD,
    l10n::String::STRING_FOR_MIDI_ROW_LEAD,     l10n::String::STRING_FOR_MIDI_ROW_FX,
    l10n::String::STRING_FOR_MIDI_ROW_DRUMS_2,  l10n::String::STRING_FOR_MIDI_ROW_BASS_2,
    l10n::String::STRING_FOR_MIDI_ROW_CHORDS_2, l10n::String::STRING_FOR_MIDI_ROW_PAD_2,
    l10n::String::STRING_FOR_MIDI_ROW_LEAD_2,   l10n::String::STRING_FOR_MIDI_ROW_FX_2,
};

constexpr std::array<l10n::String, kNumSoundControls> kCcStrings = {
    l10n::String::STRING_FOR_BRIGHTNESS, l10n::String::STRING_FOR_DECAY,  l10n::String::STRING_FOR_DRIVE,
    l10n::String::STRING_FOR_SPACE,      l10n::String::STRING_FOR_WOBBLE, l10n::String::STRING_FOR_THIN,
};

/// One row of MIDI OUT ▸: a stock Selection of OFF and channels 1 to 16. Its name adds the current genre's parts that
/// take the row, `BASS (ACID)`, so the player sees which row routes which part (spec §10.8, **Where it's set**).
class MidiRouteRow final : public Selection {
public:
	explicit MidiRouteRow(int32_t row) : Selection(kRowStrings[row]), row_(row) {}

	[[nodiscard]] std::string_view getName() const override { return label(); }
	[[nodiscard]] std::string_view getTitle() const override { return label(); }

	/// As MenuItem::renderOLED(), with the title side-scrolling when it's wider than the screen.
	void renderOLED() override {
		drawScrollingTitle(getTitle());
		drawPixelsForOled();
	}

	deluge::vector<std::string_view> getOptions(OptType /*optType*/) override {
		deluge::vector<std::string_view> options;
		options.reserve(MidiRoute::kMaxChannel + 1);
		options.push_back(l10n::getView(l10n::String::STRING_FOR_OFF));
		for (const char* label : kChannelLabels) {
			options.push_back(label);
		}
		return options;
	}

	void readCurrentValue() override { setValue(midiRouting.routing().row(row_).uiChannel()); }

	void writeCurrentValue() override {
		const MidiRoute route = MidiRoute::fromUiValue(getValue());
		if (midiRouting.setRow(row_, route)) {
			TEST_EVENT("gen_midi_out_row %s %d", midiRoutingRowName(row_), static_cast<int>(route.uiChannel()));
		}
	}

	void endSession() override {
		Selection::endSession();
		// If the player exits straight out of a row editor (pad press, BACK hold, SONG), MIDI OUT's own endSession()
		// doesn't run, so schedule the save check here too.
		midiRouting.scheduleSaveIfDirty();
	}

	int32_t getSubmenuItemTypeRenderLength() override { return valueRenderLength(shown()); }
	void renderSubmenuItemTypeForOled(int32_t yPixel) override { drawRowValue(shown(), yPixel); }

private:
	[[nodiscard]] const char* shown() const {
		const MidiRoute route = midiRouting.routing().row(row_);
		return route.routed() ? kChannelLabels[route.uiChannel() - 1] : l10n::get(l10n::String::STRING_FOR_OFF);
	}

	/// The row's name, then ` (NAMES)` when parts of the genre the menu would open on take it under other names.
	[[nodiscard]] std::string_view label() const {
		std::array<char, kMidiRowLabelMaxChars + 1> names{};
		midiRowPartNames(genreToOpenOn(), row_, names);
		const std::string_view rowName = l10n::getView(kRowStrings[row_]);
		size_t length = 0;
		auto append = [&](std::string_view text) {
			for (char c : text) {
				if (length + 1 < label_.size()) {
					label_[length++] = c;
				}
			}
		};
		append(rowName);
		if (names[0] != '\0') {
			append(" (");
			append(names.data());
			append(")");
		}
		label_[length] = '\0';
		return {label_.data(), length};
	}

	int32_t row_;
	mutable std::array<char, 2 * kMidiRowLabelMaxChars + 1> label_{};
};

/// One row of MIDI OUT ▸ CCS: OFF (-1) or CC number 0..119.
class MidiCcRow final : public Integer {
public:
	explicit MidiCcRow(SoundControl control) : Integer(kCcStrings[static_cast<int32_t>(control)]), control_(control) {}

	[[nodiscard]] int32_t getMinValue() const override { return -1; }
	[[nodiscard]] int32_t getMaxValue() const override { return MidiCc::kMaxNumber; }

	void readCurrentValue() override { setValue(midiRouting.routing().ccs.cc(control_).menuValue()); }

	void writeCurrentValue() override {
		const MidiCc cc = MidiCc::fromMenuValue(getValue());
		if (midiRouting.setCc(control_, cc)) {
			TEST_EVENT("gen_midi_out_cc_row %s %d", midiCcControlName(control_), static_cast<int>(cc.menuValue()));
		}
	}

	void drawValue() override {
		if (getValue() < 0) {
			display->setScrollingText(l10n::get(l10n::String::STRING_FOR_OFF));
		}
		else {
			Integer::drawValue();
		}
	}

	void drawInteger(int32_t textWidth, int32_t textHeight, int32_t yPixel) override {
		if (getValue() < 0) {
			hid::display::OLED::main.drawStringCentred(l10n::get(l10n::String::STRING_FOR_OFF),
			                                           yPixel + OLED_MAIN_TOPMOST_PIXEL, textWidth, textHeight);
		}
		else {
			Integer::drawInteger(textWidth, textHeight, yPixel);
		}
	}

	void endSession() override {
		Integer::endSession();
		midiRouting.scheduleSaveIfDirty();
	}

	int32_t getSubmenuItemTypeRenderLength() override {
		char buf[4];
		return valueRenderLength(shown(buf));
	}
	void renderSubmenuItemTypeForOled(int32_t yPixel) override {
		char buf[4];
		drawRowValue(shown(buf), yPixel);
	}

private:
	[[nodiscard]] const char* shown(char (&buf)[4]) const {
		const MidiCc cc = midiRouting.routing().ccs.cc(control_);
		if (!cc.mapped()) {
			return l10n::get(l10n::String::STRING_FOR_OFF);
		}
		formatMidiCcNumber(cc.ccNumber(), buf);
		return buf;
	}

	SoundControl control_;
};

class MidiCcSubmenu final : public Submenu {
public:
	using Submenu::Submenu;

	void beginSession(MenuItem* navigatedBackwardFrom) override {
		Submenu::beginSession(navigatedBackwardFrom);
		if (navigatedBackwardFrom == nullptr) {
			TEST_EVENT("gen_midi_out_ccs_menu opened");
		}
	}

	void endSession() override {
		Submenu::endSession();
		midiRouting.scheduleSaveIfDirty();
	}
};

class MidiOutSubmenu final : public Submenu {
public:
	using Submenu::Submenu;

	// Before the first read after boot the rows would show OFF for whatever the file holds, and an edit would save
	// over it: while the card is busy then, MIDI OUT doesn't open (BUSY, as the Recipe browser, spec §12.10).
	MenuPermission checkPermissionToBeginSession(ModControllableAudio* modControllable, int32_t whichThing,
	                                             MultiRange** currentRange) override {
		if (!midiRouting.ensureLoaded()) {
			display->displayPopup(l10n::get(l10n::String::STRING_FOR_GENERATIVE_BUSY));
			TEST_EVENT("gen_midi_out_menu busy");
			return MenuPermission::NO;
		}
		return Submenu::checkPermissionToBeginSession(modControllable, whichThing, currentRange);
	}

	void beginSession(MenuItem* navigatedBackwardFrom) override {
		Submenu::beginSession(navigatedBackwardFrom);
		if (navigatedBackwardFrom == nullptr) {
			TEST_EVENT("gen_midi_out_menu opened");
		}
	}

	void endSession() override {
		Submenu::endSession();
		midiRouting.scheduleSaveIfDirty();
	}
};

static_assert(kNumSoundControls == 6, "six sound controls listed below");
PLACE_SDRAM_BSS MidiCcRow midiCcRows[kNumSoundControls] = {
    MidiCcRow{SoundControl::Brightness}, MidiCcRow{SoundControl::Decay},  MidiCcRow{SoundControl::Drive},
    MidiCcRow{SoundControl::Space},      MidiCcRow{SoundControl::Wobble}, MidiCcRow{SoundControl::Thin},
};

PLACE_SDRAM_BSS MidiCcSubmenu midiCcsSubmenu{
    l10n::String::STRING_FOR_MIDI_OUT_CCS,
    {&midiCcRows[0], &midiCcRows[1], &midiCcRows[2], &midiCcRows[3], &midiCcRows[4], &midiCcRows[5]},
};

static_assert(MidiRouting::kRows == 12, "twelve rows listed below");
PLACE_SDRAM_BSS MidiRouteRow midiRows[MidiRouting::kRows] = {
    MidiRouteRow{0}, MidiRouteRow{1}, MidiRouteRow{2}, MidiRouteRow{3}, MidiRouteRow{4},  MidiRouteRow{5},
    MidiRouteRow{6}, MidiRouteRow{7}, MidiRouteRow{8}, MidiRouteRow{9}, MidiRouteRow{10}, MidiRouteRow{11},
};

PLACE_SDRAM_BSS MidiOutSubmenu midiOutSubmenu{
    l10n::String::STRING_FOR_MIDI_OUT,
    {&midiRows[0], &midiRows[1], &midiRows[2], &midiRows[3], &midiRows[4], &midiRows[5], &midiRows[6], &midiRows[7],
     &midiRows[8], &midiRows[9], &midiRows[10], &midiRows[11], &midiCcsSubmenu},
};

} // namespace

Submenu& midiOutMenu = midiOutSubmenu;

bool isMidiOutMenuOpen() {
	if (getCurrentUI() != &soundEditor) {
		return false;
	}
	const MenuItem* current = soundEditor.getCurrentMenuItem();
	if (current == &midiOutSubmenu || current == &midiCcsSubmenu) {
		return true;
	}
	for (const MidiRouteRow& row : midiRows) {
		if (current == &row) {
			return true;
		}
	}
	for (const MidiCcRow& row : midiCcRows) {
		if (current == &row) {
			return true;
		}
	}
	return false;
}

} // namespace deluge::gui::menu_item::generative
