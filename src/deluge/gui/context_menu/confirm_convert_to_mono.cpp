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
#include "storage/flash_storage.h"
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

/// Copies the name of the file at path into out, without its extension if keepExtension is false. Cut if longer than
/// out, which the line shows less of anyway.
void copyFileName(std::array<char, 64>& out, char const* path, bool keepExtension) {
	std::string_view name = mono_wav::fileNameWithoutExtension(path);
	if (keepExtension) {
		name = std::string_view(name.data());
	}
	size_t length = std::min(name.size(), out.size() - 1);
	std::memcpy(out.data(), name.data(), length);
	out[length] = '\0';
}

/// Draws a context menu as ContextMenu::renderOLED() does, in a window a little taller, with a line of small text
/// under the title: not an option, and always in view above them.
void renderWithLine(hid::display::oled_canvas::Canvas& canvas, char const* title, char const* line,
                    std::span<char const*> options, int32_t currentOption) {
	constexpr int32_t kWindowWidth = 100;
	constexpr int32_t kWindowHeight = 44;
	constexpr int32_t kMinX = (OLED_MAIN_WIDTH_PIXELS - kWindowWidth) >> 1;
	constexpr int32_t kMaxX = OLED_MAIN_WIDTH_PIXELS - kMinX;
	constexpr int32_t kMinY = (OLED_MAIN_HEIGHT_PIXELS - kWindowHeight) >> 1;
	constexpr int32_t kMaxY = OLED_MAIN_HEIGHT_PIXELS - kMinY;
	constexpr int32_t kTextStartX = 22;
	constexpr int32_t kTextEndX = OLED_MAIN_WIDTH_PIXELS - 27;

	canvas.clearAreaExact(kMinX + 1, kMinY + 1, kMaxX - 1, kMaxY - 1);
	canvas.drawRectangle(kMinX, kMinY, kMaxX, kMaxY);
	canvas.drawString(title, kTextStartX, kMinY + 5, kTextSpacingX, kTextSpacingY);
	canvas.drawHorizontalLine(kMinY + 14, kTextStartX, OLED_MAIN_WIDTH_PIXELS - 30);
	canvas.drawString(line, kTextStartX + 1, kMinY + 17, kTextSmallSpacingX, kTextSmallSizeY, 0, kTextEndX);

	int32_t textPixelY = kMinY + 24;
	for (int32_t i = 0; i < static_cast<int32_t>(options.size()) && i < 2; i++) {
		int32_t textPixelX = kTextStartX + 1;
		if (FlashStorage::accessibilityMenuHighlighting == MenuHighlighting::NO_INVERSION) {
			textPixelX += kTextSpacingX;
		}
		canvas.drawString(options[i], textPixelX, textPixelY, kTextSpacingX, kTextSpacingY, 0, kTextEndX);
		if (i == currentOption) {
			canvas.invertLeftEdgeForMenuHighlighting(kTextStartX, OLED_MAIN_WIDTH_PIXELS - 44, textPixelY,
			                                         textPixelY + 8);
			hid::display::OLED::setupSideScroller(0, options[i], textPixelX, kTextEndX, textPixelY, textPixelY + 8,
			                                      kTextSpacingX, kTextSpacingY, true);
		}
		textPixelY += kTextSpacingY;
	}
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

	// The file is named when the sample is one zone's of several, as the zone picked for another column stays held
	fileName_[0] = '\0';
	if (display->haveOLED() && sample != nullptr && item->isOneOfSeveralZones()) {
		copyFileName(fileName_, sample->filePath.get(), false);
	}

	if (offersReplace_) {
		options_[numOptions_++] = l10n::get(STRING_FOR_NEW_FILE);
		options_[numOptions_++] = l10n::get(STRING_FOR_REPLACE_ORIGINAL);
	}
	else {
		options_[numOptions_++] = l10n::get(display->haveOLED() ? STRING_FOR_OK : STRING_FOR_SURE);
	}

	currentOption = 0; // New file, the default
	scrollPos = 0;
	return true;
}

void ConfirmConvertToMono::renderOLED(hid::display::oled_canvas::Canvas& canvas) {
	if (fileName_[0] == '\0') {
		ContextMenu::renderOLED(canvas);
		return;
	}
	renderWithLine(canvas, getTitle(), fileName_.data(), getOptions(), currentOption);
}

void ConfirmConvertToMono::backToNewFile() {
	currentOption = 0;
	scrollPos = 0;
}

bool ConfirmConvertToMono::acceptCurrentOption() {
	bool replaceChosen = offersReplace_ && currentOption == 1;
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
	MonoMode modeUsed = mode;
	Error error = mono_converter::convert(*source, mode, target, converted, modeUsed, showProgress, redraw);
	display->removeLoadingAnimation();
	if (error != Error::NONE) {
		if (target == mono_converter::Target::NEW_FILE) {
			item->resetMode(); // Replace file goes back to the choice, the mode kept
		}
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
	showDone(target, modeUsed);
	return true;
}

void ConfirmConvertToMono::showDone(mono_converter::Target target, MonoMode modeUsed) const {
	using enum l10n::String;
	bool replaced = target == mono_converter::Target::REPLACE_ORIGINAL;
	if (mode != MonoMode::AUTO || display->have7SEG()) {
		display->displayPopup(l10n::get(replaced ? STRING_FOR_REPLACED_WITH_MONO : STRING_FOR_CONVERTED_TO_MONO));
		return;
	}
	// What AUTO picked: "Converted: Left"
	DEF_STACK_STRING_BUF(text, 40);
	text.append(l10n::get(replaced ? STRING_FOR_REPLACED_AS : STRING_FOR_CONVERTED_AS));
	text.append(" ");
	text.append(l10n::get(menu_item::ConvertToMono::nameOf(modeUsed)));
	display->displayPopup(text.c_str());
}

ConfirmReplaceOriginal& getConfirmReplaceOriginal() {
	static ConfirmReplaceOriginal confirm_replace_original;
	return confirm_replace_original;
}

char const* ConfirmReplaceOriginal::getTitle() {
	return l10n::get(l10n::String::STRING_FOR_OVERWRITE_QMARK);
}

bool ConfirmReplaceOriginal::setupAndCheckAvailability() {
	fileName_[0] = '\0';
	Sample* sample =
	    (getConfirmConvertToMono().item != nullptr) ? getConfirmConvertToMono().item->getSample() : nullptr;
	if (sample != nullptr) {
		// The file it was read from, which is replaced (see mono_converter::Target)
		String const& path =
		    sample->loadedFromAlternatePath.isEmpty() ? sample->filePath : sample->loadedFromAlternatePath;
		copyFileName(fileName_, path.get(), true);
	}
	currentOption = 0;
	scrollPos = 0;
	return true;
}

void ConfirmReplaceOriginal::renderOLED(hid::display::oled_canvas::Canvas& canvas) {
	if (fileName_[0] == '\0') {
		ContextMenu::renderOLED(canvas);
		return;
	}
	renderWithLine(canvas, getTitle(), fileName_.data(), getOptions(), currentOption);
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
		// Back on the choice, where New file is still open to the user, having seen why not
		confirmation.backToNewFile();
		close();
	}
	return true;
}

} // namespace deluge::gui::context_menu
