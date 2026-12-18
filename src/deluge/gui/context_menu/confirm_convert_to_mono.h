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
#include "storage/audio/mono_wav.h"
#include <optional>

namespace deluge::gui::menu_item {
class ConvertToMono;
}

namespace deluge::gui::context_menu {

/// Asks for confirmation before converting a sample to mono. Its line names the sample's file (without the extension)
/// when the sample is in one zone of several, and otherwise says the original file is kept (unless it's an unsaved
/// recording, which isn't). Accepting converts it, points every holder in the song at the mono copy, and goes back to
/// the menu the item was in.
class ConfirmConvertToMono final : public ContextMenu {
public:
	ConfirmConvertToMono() = default;

	/// Why no conversion can start now (playback running, or a recording going on), or nothing if one can.
	static std::optional<l10n::String> refusal();

	/// Shows why no conversion can start now in a popup, and returns true, if one can't (see refusal()).
	static bool refuseIfBusy();

	char const* getTitle() override;
	std::span<char const*> getOptions() override;
	bool setupAndCheckAvailability() override;
	void selectEncoderAction(int8_t offset) override {} // Nothing to choose: one option, under a line of text
	bool acceptCurrentOption() override;

	/// The item it was opened from, which knows the sample
	menu_item::ConvertToMono* item = nullptr;
	MonoMode mode = MonoMode::AUTO;
};

ConfirmConvertToMono& getConfirmConvertToMono();

} // namespace deluge::gui::context_menu
