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

#include "gui/context_menu/context_menu.h"
#include "gui/l10n/strings.h"
#include "storage/audio/mono_converter.h"
#include <array>
#include <optional>

namespace deluge::gui::menu_item {
class ConvertToMono;
}

namespace deluge::gui::context_menu {

/// Asks for confirmation before converting a sample to mono, offering where the mono copy goes: New file (the
/// default) or Replace file, which asks once more (ConfirmReplaceOriginal). An unsaved recording only gets OK: its copy
/// is always a new recording. On the OLED, when the sample is in one zone of several, a line under the title names its
/// file (without the extension), above both options. Converting points every holder in the song at the mono copy, and
/// goes back to the menu the item was in.
class ConfirmConvertToMono final : public ContextMenu {
public:
	ConfirmConvertToMono() = default;

	/// Shows why no conversion can start now (playback running, or a recording going on) in a popup, and returns true,
	/// if one can't.
	static bool refuseIfBusy();

	char const* getTitle() override;
	std::span<char const*> getOptions() override;
	bool setupAndCheckAvailability() override;
	bool acceptCurrentOption() override;
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override;

	/// Converts the item's sample to target, then closes, with whatever it opened above it. False, having said why, if
	/// it didn't: the caller then closes it (New file), or goes back to it (Replace file).
	bool convert(mono_converter::Target target);

	/// Selects New file, for going back to the choice after a Replace file that failed (the mode is kept)
	void backToNewFile();

	/// The item it was opened from, which knows the sample
	menu_item::ConvertToMono* item = nullptr;
	MonoMode mode = MonoMode::AUTO;

private:
	/// Why no conversion can start now, or nothing if one can.
	static std::optional<l10n::String> refusal();

	/// The popup saying it's done, which on the OLED names what AUTO picked
	void showDone(mono_converter::Target target, MonoMode modeUsed) const;

	/// Whether Replace file is offered
	bool offersReplace_ = false;
	std::array<char const*, 2> options_{};
	size_t numOptions_ = 0;
	/// The line naming the file, empty if none
	std::array<char, 64> fileName_{};
};

ConfirmConvertToMono& getConfirmConvertToMono();

/// Asks once more before the mono copy replaces the original file, as saving over a file does (OverwriteFile):
/// "Overwrite?" and OK, with the file's name on a line of its own on the OLED. BACK goes back to the first
/// confirmation, and so does a Replace file that fails.
class ConfirmReplaceOriginal final : public ContextMenu {
public:
	ConfirmReplaceOriginal() = default;

	char const* getTitle() override;
	std::span<char const*> getOptions() override;
	bool setupAndCheckAvailability() override;
	bool acceptCurrentOption() override;
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override;

private:
	/// The name of the file replaced
	std::array<char, 64> fileName_{};
};

ConfirmReplaceOriginal& getConfirmReplaceOriginal();

} // namespace deluge::gui::context_menu
