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
#include "model/instrument/instrument.h"
#include "model/sample/sample.h"
#include "model/song/song.h"
#include "model/song/song_sample_holders.h"
#include "playback/playback_handler.h"
#include "processing/engines/audio_engine.h"
#include "storage/audio/mono_converter.h"
#include "util/d_stringbuf.h"
#include <algorithm>
#include <array>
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

/// The name of the sample's file, without its folder or extension (the line has room for few characters), or nullptr
/// if it has none. Valid until the next call.
char const* fileNameOf(Sample const& sample) {
	char const* path = sample.filePath.get();
	if (path == nullptr || *path == '\0') {
		return nullptr;
	}
	char const* slash = std::strrchr(path, '/');
	char const* name = (slash != nullptr) ? slash + 1 : path;
	char const* dot = std::strrchr(name, '.');
	size_t length = (dot != nullptr && dot != name) ? dot - name : std::strlen(name);
	// Longer than the line shows anyway
	static std::array<char, 64> buffer;
	length = std::min(length, buffer.size() - 1);
	std::memcpy(buffer.data(), name, length);
	buffer[length] = '\0';
	return buffer.data();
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

// NOLINTNEXTLINE(readability-convert-member-functions-to-static): CI partial-parse false positive
std::span<char const*> ConfirmConvertToMono::getOptions() {
	using enum l10n::String;
	if (!display->haveOLED()) {
		static std::array<char const*, 1> options{l10n::get(STRING_FOR_SURE)};
		return options;
	}
	Sample* sample = (item != nullptr) ? item->getSample() : nullptr;
	// A line of text, then OK: only OK can be selected. The line names the file when the sample is one zone's of
	// several, as the zone picked for another column stays held. Otherwise it says the original is kept (an
	// unsaved recording isn't: nothing uses it after converting, and saving moves only the mono copy out of the
	// temp folder).
	char const* line = nullptr;
	if (sample != nullptr && item->isOneOfSeveralZones()) {
		line = fileNameOf(*sample);
	}
	else if (sample != nullptr && sample->tempFilePathForRecording.isEmpty()) {
		line = l10n::get(STRING_FOR_ORIGINAL_FILE_KEPT);
	}
	if (line == nullptr) {
		static std::array<char const*, 1> options{l10n::get(STRING_FOR_OK)};
		return options;
	}
	static std::array<char const*, 2> options{nullptr, l10n::get(STRING_FOR_OK)};
	options[0] = line;
	return options;
}

bool ConfirmConvertToMono::setupAndCheckAvailability() {
	scrollPos = 0;
	currentOption = static_cast<int32_t>(getOptions().size()) - 1; // OK
	return true;
}

bool ConfirmConvertToMono::acceptCurrentOption() {
	// Checked again, as playback can start while the menus are open
	if (refuseIfBusy()) {
		return false;
	}
	Sample* source = (item != nullptr) ? item->getSample() : nullptr;
	if (!MonoConverter::isConvertible(source) || AudioEngine::isSampleBeingRecorded(source)) {
		display->displayError(Error::BUG); // The item is hidden for such a sample
		return false;
	}

	display->displayLoadingAnimationText(l10n::get(l10n::String::STRING_FOR_CONVERTING));
	showProgress(0);
	MonoConverter::Result result;
	Error error = MonoConverter::convert(*source, mode, result, showProgress, redraw);
	display->removeLoadingAnimation();
	if (error != Error::NONE) {
		display->displayError(error);
		return false;
	}

	// Nothing may go on reading the old Sample's clusters through a holder that's about to point elsewhere
	AudioEngine::killAllVoices();
	song_sample_holders::repoint(*currentSong, *source, *result.sample);
	source = nullptr;                    // It may be freed by now
	result.sample->removeReason("MON3"); // The holders have theirs now
	// The undo history could bring back the old Sample, as picking a file in the browser could
	actionLogger.deleteAllLogs();

	// Back to the menu the item was in. Entered as a menu of its own (its picker), the sound editor goes up as it
	// regains focus, without redrawing the picker first; edited in place in a horizontal menu, it's still in that
	// menu. The item is hidden now if the sample was its only stereo one.
	soundEditor.shouldGoUpOneLevelOnBegin = soundEditor.getCurrentMenuItem() == item;
	item->converted();
	close();
	display->displayPopup(l10n::get(l10n::String::STRING_FOR_CONVERTED_TO_MONO));
	return true;
}

} // namespace deluge::gui::context_menu
