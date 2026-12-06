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

/// Writes 1..16 into `out` as decimal digits, null-terminated (no libc stdio).
void formatChannel(uint8_t channel, char (&out)[4]) {
	if (channel >= 10) {
		out[0] = static_cast<char>('0' + channel / 10);
		out[1] = static_cast<char>('0' + channel % 10);
		out[2] = '\0';
	}
	else {
		out[0] = static_cast<char>('0' + channel);
		out[1] = '\0';
	}
}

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

void writeMidiRouting(MidiRoutingWriter& writer, const MidiRouting& routing) {
	writer.openTag(kMidiRoutingTag);
	writer.endAttributes();
	for (int32_t r = 0; r < MidiRouting::kRows; r++) {
		const MidiRoute route = routing.row(r);
		if (!route.routed()) {
			continue;
		}
		char ch[4];
		formatChannel(route.uiChannel(), ch);
		writer.openTag("route");
		writer.attribute("row", midiRoutingRowName(r));
		writer.attribute("channel", ch);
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
