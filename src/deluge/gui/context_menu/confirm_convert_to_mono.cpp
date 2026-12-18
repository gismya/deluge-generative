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

#include "gui/context_menu/confirm_convert_to_mono.h"
#include "gui/l10n/l10n.h"
#include "gui/menu_item/convert_to_mono.h"
#include "gui/ui/sound_editor.h"
#include "hid/display/display.h"
#include "hid/display/oled.h"
#include "model/action/action_logger.h"
#include "model/sample/sample.h"
#include "model/song/song.h"
#include "model/song/song_sample_holders.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "util/d_stringbuf.h"
#include <algorithm>
#include <cstring>

extern "C" {
#include "RZA1/oled/oled_low_level.h"
}

namespace deluge::gui::context_menu {

namespace {

/// Shows how far the conversion is, under the loading animation
void showProgress(int32_t percent) {
	if (!display->haveOLED()) {
		return; // The 7SEG shows the loading animation
	}
	DEF_STACK_STRING_BUF(text, 32);
	text.append(l10n::get(l10n::String::STRING_FOR_CONVERTING));
	text.append(" ");
	text.appendInt(percent);
	text.append("%");
	hid::display::OLED::clearMainImage();
	hid::display::OLED::drawPermanentPopupLookingText(text.c_str());
	hid::display::OLED::markChanged();
}

/// Sends the loading animation and the progress to the OLED while the conversion runs
void redraw() {
	if (!display->haveOLED()) {
		return;
	}
	hid::display::OLED::sendMainImage();
	oledRoutine();
}

} // namespace

ConfirmConvertToMono& getConfirmConvertToMono() {
	static ConfirmConvertToMono confirm_convert_to_mono;
	return confirm_convert_to_mono;
}

std::optional<l10n::String> ConfirmConvertToMono::refusal() {
	bool playing = playbackHandler.isEitherClockActive();
	// Before playback, which recording comes with. RECORD alone, stopped, only arms it. A recorder may still be
	// writing a recording after playback stopped.
	if (AudioEngine::firstRecorder != nullptr || (playing && playbackHandler.recording != RecordingMode::OFF)) {
		return l10n::String::STRING_FOR_RECORDING_IN_PROGRESS;
	}
	if (playing) {
		return l10n::String::STRING_FOR_STOP_PLAYBACK_FIRST;
	}
	return std::nullopt;
}

bool ConfirmConvertToMono::refuseIfBusy() {
	auto why = refusal();
	if (!why) {
		return false;
	}
	display->displayPopup(l10n::get(*why));
	return true;
}

char const* ConfirmConvertToMono::getTitle() {
	return l10n::get(l10n::String::STRING_FOR_MAKE_MONO_QMARK);
}

std::span<char const*> ConfirmConvertToMono::getOptions() {
	return {options_.data(), numOptions_};
}

bool ConfirmConvertToMono::setupAndCheckAvailability() {
	using enum l10n::String;
	Sample* sample = (item != nullptr) ? item->getSample() : nullptr;
	offersReplace_ = sample != nullptr && mono_converter::canReplaceOriginal(*sample);
	numOptions_ = 0;

	// On the OLED, a line of text above the options names the file when the sample is one zone's of several, as the
	// zone picked for another column stays held. It can't be chosen.
	if (display->haveOLED() && sample != nullptr && item->isOneOfSeveralZones()) {
		std::string_view name = mono_wav::fileNameWithoutExtension(sample->filePath.get());
		size_t length = std::min(name.size(), fileName_.size() - 1); // Longer than the line shows anyway
		std::memcpy(fileName_.data(), name.data(), length);
		fileName_[length] = '\0';
		if (length > 0) {
			options_[numOptions_++] = fileName_.data();
		}
	}
	firstChoice_ = static_cast<int32_t>(numOptions_);

	if (offersReplace_) {
		options_[numOptions_++] = l10n::get(STRING_FOR_NEW_FILE);
		options_[numOptions_++] = l10n::get(STRING_FOR_REPLACE_ORIGINAL);
	}
	else {
		options_[numOptions_++] = l10n::get(display->haveOLED() ? STRING_FOR_OK : STRING_FOR_SURE);
	}

	currentOption = firstChoice_; // New file, the default
	scrollPos = 0;
	return true;
}

void ConfirmConvertToMono::selectEncoderAction(int8_t offset) {
	if (!display->haveOLED()) {
		ContextMenu::selectEncoderAction(offset); // No line of text there
		return;
	}
	int32_t option = std::clamp<int32_t>(currentOption + offset, firstChoice_, static_cast<int32_t>(numOptions_) - 1);
	if (option == currentOption) {
		return;
	}
	currentOption = option;
	// Two rows show: on New file, the line above it stays in view
	scrollPos = std::max<int32_t>(0, currentOption - 1);
	renderUIsForOled();
}

bool ConfirmConvertToMono::acceptCurrentOption() {
	bool replaceChosen = offersReplace_ && currentOption == firstChoice_ + 1;
	if (!replaceChosen) {
		return convert(mono_converter::Target::NEW_FILE);
	}
	auto& overwrite = getConfirmReplaceOriginal();
	if (overwrite.setupAndCheckAvailability()) {
		openUI(&overwrite);
	}
	return true;
}

bool ConfirmConvertToMono::convert(mono_converter::Target target) {
	// Checked again, as playback can start while the menus are open
	if (refuseIfBusy()) {
		return false;
	}
	Sample* source = (item != nullptr) ? item->getSample() : nullptr;
	if (!mono_converter::isConvertible(source) || AudioEngine::isSampleBeingRecorded(source)) {
		display->displayError(Error::BUG); // The item is hidden for such a sample
		return false;
	}

	display->displayLoadingAnimationText(l10n::get(l10n::String::STRING_FOR_CONVERTING));
	showProgress(0);
	Sample* converted = nullptr;
	Error error = mono_converter::convert(*source, mode, target, converted, showProgress, redraw);
	display->removeLoadingAnimation();
	if (error != Error::NONE) {
		item->resetMode();
		display->displayError(error);
		return false;
	}

	// Nothing may go on reading the old Sample's clusters through a holder that's about to point elsewhere
	AudioEngine::killAllVoices();
	song_sample_holders::repoint(*currentSong, *source, *converted);
	source = nullptr;                // It may be freed by now
	converted->removeReason("E473"); // The holders have theirs now
	// The undo history could bring back the old Sample, as picking a file in the browser could
	actionLogger.deleteAllLogs();

	// Back to the menu the item was in. Entered as a menu of its own (its picker), the sound editor goes up as it
	// regains focus, without redrawing the picker first; edited in place in a horizontal menu, it's still in that
	// menu. The item is hidden now if the sample was its only stereo one.
	soundEditor.shouldGoUpOneLevelOnBegin = soundEditor.getCurrentMenuItem() == item;
	item->converted();
	close(); // And the Overwrite? confirmation above it, if any
	display->displayPopup(l10n::get((target == mono_converter::Target::REPLACE_ORIGINAL)
	                                    ? l10n::String::STRING_FOR_REPLACED_WITH_MONO
	                                    : l10n::String::STRING_FOR_CONVERTED_TO_MONO));
	return true;
}

ConfirmReplaceOriginal& getConfirmReplaceOriginal() {
	static ConfirmReplaceOriginal confirm_replace_original;
	return confirm_replace_original;
}

char const* ConfirmReplaceOriginal::getTitle() {
	return l10n::get(l10n::String::STRING_FOR_OVERWRITE_QMARK);
}

// NOLINTNEXTLINE(readability-convert-member-functions-to-static): CI partial-parse false positive
std::span<char const*> ConfirmReplaceOriginal::getOptions() {
	using enum l10n::String;
	if (display->haveOLED()) {
		static std::array<char const*, 1> options{l10n::get(STRING_FOR_OK)};
		return options;
	}
	static std::array<char const*, 1> options{l10n::get(STRING_FOR_OVERWRITE)};
	return options;
}

bool ConfirmReplaceOriginal::acceptCurrentOption() {
	auto& confirmation = getConfirmConvertToMono();
	if (!confirmation.convert(mono_converter::Target::REPLACE_ORIGINAL)) {
		confirmation.close(); // Both confirmations, back to the item, as when New file fails
	}
	return true;
}

} // namespace deluge::gui::context_menu
