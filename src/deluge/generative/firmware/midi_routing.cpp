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

#include "generative/firmware/midi_routing.h"
#include "OSLikeStuff/scheduler_api.h"
#include "definitions.h"
#include "extern.h"
#include "fatfs/ff.h"
#include "generative/firmware/card_text.h"
#include "generative/firmware/recipe_files.h"
#include "generative/firmware/runner.h"
#include "generative/firmware/sound_controls.h"
#include "gui/menu_item/generative/midi_out_menu.h"
#include "hid/display/display.h"
#include "io/midi/test_port.h"
#include "storage/storage_manager.h"
#include "util/functions.h"

namespace deluge::generative::firmware {

PLACE_SDRAM_BSS MidiRoutingStore midiRouting{};

namespace {

/// Same low priority as the Capture card log so runner jobs go first.
constexpr uint8_t kSaveTaskPriority = 30;

/// Stock XMLSerializer backed as MidiRoutingWriter.
class MidiSerializerWriter final : public MidiRoutingWriter {
public:
	explicit MidiSerializerWriter(Serializer& serializer) : serializer_(serializer) {}
	void openTag(const char* tag) override { serializer_.writeOpeningTagBeginning(tag); }
	void attribute(const char* name, const char* value) override { serializer_.writeAttribute(name, value); }
	void endAttributes() override { serializer_.writeOpeningTagEnd(); }
	void closeEmptyTag() override { serializer_.closeTag(); }
	void closeTag(const char* tag) override { serializer_.writeClosingTag(tag); }

private:
	Serializer& serializer_;
};

bool canRunSaveTask() {
	return !runner.busy();
}

void saveTaskEntry() {
	midiRouting.runSaveTask();
}

Error writeMidiRoutingFile(const MidiRouting& snapshot) {
	Error error = StorageManager::initSD();
	if (error != Error::NONE) {
		return error;
	}
	const FRESULT made = f_mkdir(kGenerativeFolder);
	if (made != FR_OK && made != FR_EXIST) {
		return fresultToDelugeErrorCode(made);
	}
	error = StorageManager::createXMLFile(kMidiRoutingPath, smSerializer, true, false);
	if (error != Error::NONE) {
		return error;
	}
	MidiSerializerWriter writer(smSerializer);
	writeMidiRouting(writer, snapshot);
	return smSerializer.closeFileAfterWriting(kMidiRoutingPath, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n",
	                                          kMidiRoutingFileEnd);
}

} // namespace

void MidiRoutingStore::loadFromCard() {
	struct Parse final : CardTextReader {
		void read(std::string_view text) override { ok = parseMidiRouting(text, parsed); }
		MidiRouting parsed{};
		bool ok = false;
	} parse;

	Error error = Error::NONE;
	const CardText read = readCardText(kMidiRoutingPath, MidiRouting::kMaxFileBytes, parse, error);
	if (read == CardText::Read && parse.ok) {
		routing_ = parse.parsed;
		TEST_EVENT("gen_midi_out_load %s", "ok");
	}
	else {
		routing_.clear();
		const char* reason = read == CardText::Missing ? "missing"
		                     : read == CardText::Read  ? "parse_error"
		                                               : "unreadable";
		TEST_EVENT("gen_midi_out_load %s", reason);
	}
	loaded_ = true;
}

bool MidiRoutingStore::ensureLoaded() {
	if (!loaded_ && recipeCardAccessAllowed(sdRoutineLock)) {
		loadFromCard();
	}
	return loaded_;
}

void MidiRoutingStore::ensureLoadedInJob() {
	if (loaded_ || dirty_) {
		return; // an edit in memory is never replaced by the file
	}
	loadFromCard();
}

bool MidiRoutingStore::setRow(int32_t row, MidiRoute route) {
	if (row < 0 || row >= MidiRouting::kRows) {
		return false;
	}
	const MidiRoute normalized = route.routed() ? route : MidiRoute::off();
	if (routing_.row(row) == normalized) {
		return false;
	}
	routing_.setRow(row, normalized);
	dirty_ = true;
	return true;
}

bool MidiRoutingStore::setCc(SoundControl control, MidiCc cc) {
	const auto idx = static_cast<int32_t>(control);
	if (idx < 0 || idx >= kNumSoundControls) {
		return false;
	}
	const MidiCc normalized = cc.mapped() ? cc : MidiCc::off();
	if (routing_.ccs.cc(control) == normalized) {
		return false;
	}
	routing_.ccs.set(control, normalized);
	dirty_ = true;
	soundControls.midiCcMapChanged();
	return true;
}

void MidiRoutingStore::scheduleSaveIfDirty() {
	if (!dirty_ || saveScheduled_) {
		return;
	}
	saveScheduled_ = addConditionalTask(saveTaskEntry, kSaveTaskPriority, canRunSaveTask, "midi out save",
	                                    RESOURCE_SD | RESOURCE_SD_ROUTINE)
	                 >= 0;
}

void MidiRoutingStore::runSaveTask() {
	saveScheduled_ = false;
	if (!dirty_ || deluge::gui::menu_item::generative::isMidiOutMenuOpen()) {
		return;
	}
	if (!recipeCardAccessAllowed(sdRoutineLock)) {
		scheduleSaveIfDirty();
		return;
	}
	const MidiRouting snapshot = routing_;
	dirty_ = false;
	const Error error = writeMidiRoutingFile(snapshot);
	if (error != Error::NONE) {
		TEST_EVENT("gen_midi_out_save error=%d", static_cast<int>(error));
		display->displayError(error);
	}
	else {
		TEST_EVENT("gen_midi_out_save ok");
	}
	if (dirty_ && !deluge::gui::menu_item::generative::isMidiOutMenuOpen()) {
		scheduleSaveIfDirty();
	}
}

#if ENABLE_SYSEX_TEST
void MidiRoutingStore::setRowForTest(int32_t row, MidiRoute route) {
	ensureLoaded();
	loaded_ = true; // a test route set while the card was busy isn't replaced by a later read of the file
	routing_.setRow(row, route);
}

void MidiRoutingStore::setCcForTest(SoundControl control, MidiCc cc) {
	ensureLoaded();
	loaded_ = true;
	routing_.ccs.set(control, cc);
	soundControls.midiCcMapChanged();
}

void MidiRoutingStore::resetCcsForTest() {
	ensureLoaded();
	loaded_ = true;
	routing_.ccs.resetDefaults();
	soundControls.midiCcMapChanged();
}

void MidiRoutingStore::clearForTest() {
	routing_.clear();
	loaded_ = true;
	dirty_ = false;
	soundControls.midiCcMapChanged();
}

void MidiRoutingStore::resetForTest() {
	if (!saveScheduled_) {
		clearForTest(); // loaded: a routing saved on the card must not reach the next script (#599)
	}
}
#endif

} // namespace deluge::generative::firmware
