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
#include "storage/audio/mono_wav.h"
#include <array>
#include <optional>

namespace deluge::gui::menu_item {
class ConvertToMono;
}

namespace deluge::gui::context_menu {

/// Asks for confirmation before converting a sample to mono, offering where the mono copy goes: New file (the
/// default) or Replace original, which asks once more (ConfirmReplaceOriginal). An unsaved recording only gets OK: its
/// copy is always a new recording. Above the options, a line names the sample's file (without the extension) when the
/// sample is in one zone of several. Converting points every holder in the song at the mono copy, and goes back to the
/// menu the item was in.
class ConfirmConvertToMono final : public ContextMenu {
public:
	ConfirmConvertToMono() = default;

	/// Shows why no conversion can start now (playback running, or a recording going on) in a popup, and returns true,
	/// if one can't.
	static bool refuseIfBusy();

	char const* getTitle() override;
	std::span<char const*> getOptions() override;
	bool setupAndCheckAvailability() override;
	void selectEncoderAction(int8_t offset) override;
	bool acceptCurrentOption() override;

	/// Converts the item's sample to target, then closes, with whatever it opened above it. False, having said why, if
	/// it didn't: the caller closes it then.
	bool convert(mono_converter::Target target);

	/// The item it was opened from, which knows the sample
	menu_item::ConvertToMono* item = nullptr;
	MonoMode mode = MonoMode::AUTO;

private:
	/// Why no conversion can start now, or nothing if one can.
	static std::optional<l10n::String> refusal();

	/// The index of the first option that can be chosen: 1 below a line of text, else 0
	int32_t firstChoice_ = 0;
	/// Whether Replace original is offered
	bool offersReplace_ = false;
	std::array<char const*, 3> options_{};
	size_t numOptions_ = 0;
	/// The line naming the file
	std::array<char, 64> fileName_{};
};

ConfirmConvertToMono& getConfirmConvertToMono();

/// Asks once more before the mono copy replaces the original file, as saving over a file does (OverwriteFile):
/// "Overwrite?" and OK. BACK goes back to the first confirmation.
class ConfirmReplaceOriginal final : public ContextMenu {
public:
	ConfirmReplaceOriginal() = default;

	char const* getTitle() override;
	std::span<char const*> getOptions() override;
	bool acceptCurrentOption() override;
};

ConfirmReplaceOriginal& getConfirmReplaceOriginal();

} // namespace deluge::gui::context_menu
