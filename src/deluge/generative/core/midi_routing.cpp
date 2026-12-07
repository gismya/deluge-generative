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

#include "generative/core/midi_routing.h"
#include "generative/core/genre.h"
#include "generative/core/palette.h"
#include "generative/core/xml_tags.h"

namespace deluge::generative {

namespace {

constexpr const char* kRowNames[MidiRouting::kRows] = {
    "drums", "bass", "chords", "pad", "lead", "fx", "drums2", "bass2", "chords2", "pad2", "lead2", "fx2",
};

constexpr const char* kControlNames[kNumSoundControls] = {
    "brightness", "decay", "drive", "space", "wobble", "thin",
};

} // namespace

int32_t MidiRouting::rowFor(const Genre& genre, int32_t part) {
	if (part < 0 || part >= partCount(genre)) {
		return -1;
	}
	const Role role = genre.parts[part].role;
	bool seenEarlier = false;
	for (int32_t i = 0; i < part; i++) {
		if (genre.parts[i].role == role) {
			seenEarlier = true;
			break;
		}
	}
	return rowIndex(role, seenEarlier);
}

MidiRoute MidiRouting::routeFor(const Genre& genre, int32_t part) const {
	const int32_t r = rowFor(genre, part);
	return r >= 0 ? row(r) : MidiRoute::off();
}

PartMidiRoutes MidiRouting::routesFor(const Genre& genre) const {
	PartMidiRoutes out;
	const int32_t count = partCount(genre);
	for (int32_t p = 0; p < count; p++) {
		out.parts[p] = routeFor(genre, p);
	}
	return out;
}

void midiRowPartNames(const Genre& genre, int32_t row, std::span<char> out) {
	if (out.empty()) {
		return;
	}
	out[0] = '\0';
	if (row < 0 || row >= MidiRouting::kRows) {
		return;
	}
	const std::string_view roleName = kRowNames[MidiRouting::rowIndex(MidiRouting::rowRole(row), false)];
	size_t length = 0;
	auto append = [&](std::string_view text) {
		for (char c : text) {
			if (length + 1 < out.size()) {
				out[length++] = c;
			}
		}
	};
	const int32_t count = partCount(genre);
	for (int32_t p = 0; p < count; p++) {
		const std::string_view name = genre.parts[p].name;
		if (MidiRouting::rowFor(genre, p) != row || equalsIgnoringCase(name, roleName)) {
			continue;
		}
		if (length > 0) {
			append("+");
		}
		append(name);
	}
	out[length] = '\0';
}

const char* midiRoutingRowName(int32_t row) {
	return row >= 0 && row < MidiRouting::kRows ? kRowNames[row] : "";
}

int32_t findMidiRoutingRow(std::string_view name) {
	for (int32_t r = 0; r < MidiRouting::kRows; r++) {
		if (equalsIgnoringCase(name, kRowNames[r])) {
			return r;
		}
	}
	return -1;
}

const char* midiCcControlName(SoundControl control) {
	const auto i = static_cast<int32_t>(control);
	return i >= 0 && i < kNumSoundControls ? kControlNames[i] : "";
}

int32_t findMidiCcControl(std::string_view name) {
	for (int32_t c = 0; c < kNumSoundControls; c++) {
		if (equalsIgnoringCase(name, kControlNames[c])) {
			return c;
		}
	}
	return -1;
}

void formatMidiCcNumber(uint8_t cc, char (&out)[4]) {
	int32_t i = 0;
	if (cc >= 100) {
		out[i++] = static_cast<char>('0' + cc / 100);
		out[i++] = static_cast<char>('0' + (cc / 10) % 10);
		out[i++] = static_cast<char>('0' + cc % 10);
	}
	else if (cc >= 10) {
		out[i++] = static_cast<char>('0' + cc / 10);
		out[i++] = static_cast<char>('0' + cc % 10);
	}
	else {
		out[i++] = static_cast<char>('0' + cc);
	}
	out[i] = '\0';
}

const char* formatMidiCcValue(MidiCc cc, char (&out)[4]) {
	if (!cc.mapped()) {
		return "off";
	}
	formatMidiCcNumber(cc.ccNumber(), out);
	return out;
}

void writeMidiRouting(MidiRoutingWriter& writer, const MidiRouting& routing) {
	writer.openTag(kMidiRoutingTag);
	writer.endAttributes();
	for (int32_t r = 0; r < MidiRouting::kRows; r++) {
		const MidiRoute route = routing.row(r);
		if (!route.routed()) {
			continue;
		}
		char ch[4];
		formatMidiCcNumber(route.uiChannel(), ch);
		writer.openTag("route");
		writer.attribute("row", midiRoutingRowName(r));
		writer.attribute("channel", ch);
		writer.closeEmptyTag();
	}
	for (int32_t c = 0; c < kNumSoundControls; c++) {
		const auto control = static_cast<SoundControl>(c);
		const MidiCc cc = routing.ccs.cc(control);
		if (cc == defaultMidiCc(control)) {
			continue;
		}
		char num[4];
		writer.openTag("cc");
		writer.attribute("control", midiCcControlName(control));
		writer.attribute("number", formatMidiCcValue(cc, num));
		writer.closeEmptyTag();
	}
	writer.closeTag(kMidiRoutingTag);
}

bool parseMidiRouting(std::string_view text, MidiRouting& out) {
	out.clear();
	constexpr int32_t kMaxDepth = 8;
	xml::Tags tags(text);
	xml::Tag tag;
	std::string_view open[kMaxDepth];
	int32_t depth = 0;
	bool sawRoot = false;
	bool seenRow[MidiRouting::kRows] = {};
	bool seenCc[kNumSoundControls] = {};

	auto fail = [&]() {
		out.clear();
		return false;
	};

	while (tags.next(tag)) {
		if (tag.closing) {
			if (depth == 0 || open[depth - 1] != tag.name) {
				return fail();
			}
			depth--;
			continue;
		}
		if (depth == 0) {
			if (tag.name != kMidiRoutingTag || sawRoot) {
				return fail();
			}
			sawRoot = true;
		}
		else if (depth == 1 && tag.name == "route") {
			std::string_view rowText;
			std::string_view chText;
			if (!xml::attribute(tag, "row", rowText) || !xml::attribute(tag, "channel", chText)) {
				return fail();
			}
			const int32_t row = findMidiRoutingRow(rowText);
			int64_t ch = 0;
			if (row < 0 || seenRow[row] || !xml::wholeNumber(chText, 100, ch) || ch < MidiRoute::kMinChannel
			    || ch > MidiRoute::kMaxChannel) {
				return fail();
			}
			seenRow[row] = true;
			out.setRow(row, MidiRoute::channel(static_cast<int32_t>(ch)));
		}
		else if (depth == 1 && tag.name == "cc") {
			std::string_view controlText;
			std::string_view numText;
			if (!xml::attribute(tag, "control", controlText) || !xml::attribute(tag, "number", numText)) {
				return fail();
			}
			const int32_t ctrl = findMidiCcControl(controlText);
			if (ctrl < 0 || seenCc[ctrl]) {
				return fail();
			}
			seenCc[ctrl] = true;
			const auto control = static_cast<SoundControl>(ctrl);
			if (equalsIgnoringCase(numText, "off")) {
				out.ccs.set(control, MidiCc::off());
			}
			else {
				int64_t num = 0;
				if (!xml::wholeNumber(numText, 1000, num) || num < MidiCc::kMinNumber || num > MidiCc::kMaxNumber) {
					return fail();
				}
				out.ccs.set(control, MidiCc::number(static_cast<int32_t>(num)));
			}
		}
		if (tag.selfClosing) {
			continue;
		}
		if (depth == kMaxDepth) {
			return fail();
		}
		open[depth++] = tag.name;
	}
	if (tags.failed() || depth != 0 || !sawRoot) {
		return fail();
	}
	return true;
}

} // namespace deluge::generative
