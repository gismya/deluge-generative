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

/// A context menu of the conversion's, which on the OLED can name a file on a line of small text under its title,
/// above its options
class ContextMenuNamingFile : public ContextMenu {
public:
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override;

protected:
	/// Whether the line names the file with its extension
	enum class Extension : bool { DROPPED, KEPT };

	/// Names the file at path on the line (cut if long, the line showing less anyway). On the 7SEG, nothing.
	void nameFile(char const* path, Extension extension);
	/// No line
	void nameNoFile() { fileName_[0] = '\0'; }

private:
	std::array<char, 64> fileName_{};
};

/// Asks for confirmation before converting a sample to mono, offering where the mono copy goes: New file (the
/// default) or Replace file, which asks once more (ConfirmReplaceOriginal). An unsaved recording only gets OK: its copy
/// is always a new recording. On the OLED, when the sample is in one zone of several, a line under the title names its
/// file (without the extension), above both options. Converting points every holder in the song at the mono copy, and
/// goes back to the menu the item was in.
class ConfirmConvertToMono final : public ContextMenuNamingFile {
public:
	ConfirmConvertToMono() = default;

	/// Shows why no conversion can start now (playback running, or a recording going on) in a popup, and returns true,
	/// if one can't.
	static bool refuseIfBusy();

	char const* getTitle() override;
	std::span<char const*> getOptions() override;
	bool setupAndCheckAvailability() override;
	bool acceptCurrentOption() override;

	/// How convert() went
	enum class Result : uint8_t {
		/// Converted: it closed, with whatever it opened above it
		CONVERTED,
		/// Refused before anything was written, having said why: the card is as it was, so the choice is still open
		REFUSED,
		/// Failed once it had started writing, having said why, and reset the mode: the caller closes the menus
		FAILED,
	};

	/// Converts the item's sample to target
	Result convert(mono_converter::Target target);

	/// Selects New file, for going back to the choice after a Replace file that was refused (the mode is kept)
	void backToNewFile();

	/// The item it was opened from, which knows the sample
	menu_item::ConvertToMono* item = nullptr;
	MonoMode mode = MonoMode::AUTO;

private:
	/// Why no conversion can start now, or nothing if one can.
	static std::optional<l10n::String> refusal();

	/// The popup saying it's done, which on the OLED names what AUTO picked
	void showDone(mono_converter::Target target, MonoMode modeUsed) const;

	/// Replace file chosen: asks Overwrite?, or says at once why the file can't be replaced and selects New file
	void askToReplace();

	/// Whether Replace file is offered
	bool offersReplace_ = false;
	std::array<char const*, 2> options_{};
	size_t numOptions_ = 0;
};

ConfirmConvertToMono& getConfirmConvertToMono();

/// Asks once more before the mono copy replaces the original file, as saving over a file does (OverwriteFile):
/// "Overwrite?" and OK, with the file's name on a line of its own on the OLED. BACK goes back to the first
/// confirmation, and so does a Replace file that's refused before anything is written; one that fails after closes
/// both.
class ConfirmReplaceOriginal final : public ContextMenuNamingFile {
public:
	ConfirmReplaceOriginal() = default;

	/// Sets it up to replace the file at path, which it names
	void setupFor(char const* path);

	char const* getTitle() override;
	std::span<char const*> getOptions() override;
	bool acceptCurrentOption() override;
};

ConfirmReplaceOriginal& getConfirmReplaceOriginal();

} // namespace deluge::gui::context_menu
