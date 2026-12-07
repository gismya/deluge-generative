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

// MIDI routing (spec §10.8): twelve rows (six roles × first and second part in a roster), each OFF or MIDI channel
// 1–16, and the CC each sound control sends (OFF or 0–119), stored in `GENERATIVE/MIDI OUT.XML`. Portable, so the
// harness tests the same mapping and file format.
//
//   <?xml version="1.0" encoding="UTF-8"?>
//   <midiOut>
//   	<route
//   		row="drums"
//   		channel="10" />
//   	<route
//   		row="pad2"
//   		channel="3" />
//   	<cc
//   		control="thin"
//   		number="off" />
//   </midiOut>
//
// A row that is OFF has no <route> element, and a control on its default CC has no <cc> element, so with every row
// OFF and every CC at its default the file is `<midiOut>\n</midiOut>`. A file without <cc> elements (written before
// the CCs existed) loads with the default CCs.

#pragma once

#include "generative/core/types.h"
#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace deluge::generative {

struct Genre;

/// One row's or part's MIDI route: OFF or a 1-based MIDI channel (1..16).
/// Keeps UI channels (1..16) apart from stock's 0-based channels (0..15): stockChannel() is the one conversion.
struct MidiRoute {
	static constexpr uint8_t kOff = 0;
	static constexpr uint8_t kMinChannel = 1;
	static constexpr uint8_t kMaxChannel = 16;

	uint8_t value = kOff; ///< 0 = OFF, 1..16 = 1-based MIDI channel. Zero-init is OFF (safe in .sdram_bss).

	[[nodiscard]] static constexpr MidiRoute off() { return {kOff}; }
	[[nodiscard]] static constexpr MidiRoute channel(int32_t oneBased) {
		return oneBased >= kMinChannel && oneBased <= kMaxChannel ? MidiRoute{static_cast<uint8_t>(oneBased)} : off();
	}
	[[nodiscard]] static constexpr MidiRoute fromUiValue(int32_t uiValue) { return channel(uiValue); }

	[[nodiscard]] constexpr bool routed() const { return value >= kMinChannel && value <= kMaxChannel; }
	[[nodiscard]] constexpr bool isOff() const { return !routed(); }

	/// 0 for OFF, 1..16 for a routed channel (matches the menu's Selection index and display).
	[[nodiscard]] constexpr uint8_t uiChannel() const { return routed() ? value : kOff; }

	/// The one conversion from a routed 1-based channel (1..16) to stock's 0-based MIDI channel (0..15).
	/// Returns -1 when OFF.
	[[nodiscard]] constexpr int32_t stockChannel() const { return routed() ? static_cast<int32_t>(value) - 1 : -1; }

	constexpr bool operator==(const MidiRoute&) const = default;
};
static_assert(sizeof(MidiRoute) == 1);

/// Per-part MIDI routes snapshotted when a roster is built (spec §10.8, **When it applies**).
struct PartMidiRoutes {
	std::array<MidiRoute, kMaxParts> parts = {};

	[[nodiscard]] constexpr MidiRoute operator[](int32_t part) const {
		return part >= 0 && part < kMaxParts ? parts[part] : MidiRoute::off();
	}
	[[nodiscard]] constexpr bool anyRouted() const {
		for (MidiRoute r : parts) {
			if (r.routed()) {
				return true;
			}
		}
		return false;
	}
	constexpr bool operator==(const PartMidiRoutes&) const = default;
};

/// One sound control's MIDI CC mapping: OFF or CC 0..119 (spec §10.8).
struct MidiCc {
	static constexpr uint8_t kMinNumber = 0;
	static constexpr uint8_t kMaxNumber = 119;
	static constexpr uint8_t kOff = 0xFF;

	uint8_t value = kOff; ///< 0..119 = CC number, kOff = OFF.

	[[nodiscard]] static constexpr MidiCc off() { return {kOff}; }
	[[nodiscard]] static constexpr MidiCc number(int32_t cc) {
		return cc >= kMinNumber && cc <= kMaxNumber ? MidiCc{static_cast<uint8_t>(cc)} : off();
	}
	[[nodiscard]] static constexpr MidiCc fromRaw(uint8_t raw) { return raw <= kMaxNumber ? MidiCc{raw} : off(); }
	/// Menu integer value: -1 for OFF, 0..119 for CC 0..119.
	[[nodiscard]] static constexpr MidiCc fromMenuValue(int32_t menuValue) { return number(menuValue); }

	[[nodiscard]] constexpr bool mapped() const { return value <= kMaxNumber; }
	[[nodiscard]] constexpr bool isOff() const { return !mapped(); }
	[[nodiscard]] constexpr uint8_t raw() const { return mapped() ? value : kOff; }
	[[nodiscard]] constexpr uint8_t ccNumber() const { return mapped() ? value : kOff; }
	/// Menu integer value: -1 for OFF, 0..119 for CC 0..119.
	[[nodiscard]] constexpr int32_t menuValue() const { return mapped() ? static_cast<int32_t>(value) : -1; }

	constexpr bool operator==(const MidiCc&) const = default;
};
static_assert(sizeof(MidiCc) == 1);

/// Default CC number for each sound control (spec §10.8).
[[nodiscard]] constexpr MidiCc defaultMidiCc(SoundControl control) {
	switch (control) {
	case SoundControl::Brightness:
		return MidiCc::number(74);
	case SoundControl::Decay:
		return MidiCc::number(72);
	case SoundControl::Drive:
		return MidiCc::number(76);
	case SoundControl::Space:
		return MidiCc::number(91);
	case SoundControl::Wobble:
		return MidiCc::number(1);
	case SoundControl::Thin:
		return MidiCc::number(75);
	}
	return MidiCc::off();
}

/// Device-wide CC numbers for the six sound controls (spec §10.8). Stored as `raw ^ default` so zero-initialized
/// memory (including `.sdram_bss`) holds the defaults without a boot-time constructor.
struct MidiCcMap {
	std::array<uint8_t, kNumSoundControls> xorDefault = {};

	[[nodiscard]] constexpr MidiCc cc(SoundControl control) const {
		const auto i = static_cast<int32_t>(control);
		if (i < 0 || i >= kNumSoundControls) {
			return MidiCc::off();
		}
		return MidiCc::fromRaw(static_cast<uint8_t>(xorDefault[i] ^ defaultMidiCc(control).raw()));
	}

	constexpr void set(SoundControl control, MidiCc value) {
		const auto i = static_cast<int32_t>(control);
		if (i >= 0 && i < kNumSoundControls) {
			const MidiCc norm = value.mapped() ? value : MidiCc::off();
			xorDefault[i] = static_cast<uint8_t>(norm.raw() ^ defaultMidiCc(control).raw());
		}
	}

	constexpr void resetDefaults() { xorDefault = {}; }
	[[nodiscard]] constexpr bool isDefault() const { return xorDefault == std::array<uint8_t, kNumSoundControls>{}; }

	/// True when `control` is mapped and no earlier SoundControl maps to the same CC number (first-control-owns rule,
	/// spec §10.8): used in Perform, the PART page, leave reset, Compose, and Capture.
	[[nodiscard]] constexpr bool ownsControl(SoundControl control) const {
		const MidiCc mine = cc(control);
		if (!mine.mapped()) {
			return false;
		}
		const auto idx = static_cast<int32_t>(control);
		for (int32_t earlier = 0; earlier < idx; earlier++) {
			if (cc(static_cast<SoundControl>(earlier)) == mine) {
				return false;
			}
		}
		return true;
	}

	constexpr bool operator==(const MidiCcMap&) const = default;
};
static_assert(sizeof(MidiCcMap) == kNumSoundControls);

/// The player's twelve-row MIDI routing setting and six sound-control CC numbers (spec §10.8): DRUMS..FX (0..5),
/// then DRUMS 2..FX 2 (6..11).
struct MidiRouting {
	static constexpr int32_t kRows = kNumRoles * 2;
	static constexpr int32_t kMaxFileBytes = 2048;

	std::array<MidiRoute, kRows> rows = {};
	MidiCcMap ccs = {};

	[[nodiscard]] static constexpr int32_t rowIndex(Role role, bool second) {
		return static_cast<int32_t>(role) + (second ? kNumRoles : 0);
	}
	[[nodiscard]] static constexpr Role rowRole(int32_t row) { return static_cast<Role>(row % kNumRoles); }
	[[nodiscard]] static constexpr bool rowIsSecond(int32_t row) { return row >= kNumRoles; }

	/// Which row (0..11) `genre`'s part `part` maps to, or -1 if `part` is out of range: the role's first row for the
	/// roster's first part of that role, else the second row (also for a third part of that role).
	[[nodiscard]] static int32_t rowFor(const Genre& genre, int32_t part);

	[[nodiscard]] constexpr MidiRoute row(int32_t index) const {
		return index >= 0 && index < kRows ? rows[index] : MidiRoute::off();
	}
	constexpr void setRow(int32_t index, MidiRoute route) {
		if (index >= 0 && index < kRows) {
			rows[index] = route.routed() ? route : MidiRoute::off();
		}
	}

	/// The route `genre`'s part `part` takes under this setting (OFF if `part` is out of range).
	[[nodiscard]] MidiRoute routeFor(const Genre& genre, int32_t part) const;

	/// Snapshot of every part's route for a roster build of `genre`.
	[[nodiscard]] PartMidiRoutes routesFor(const Genre& genre) const;

	[[nodiscard]] constexpr bool anyRouted() const {
		for (MidiRoute r : rows) {
			if (r.routed()) {
				return true;
			}
		}
		return false;
	}
	constexpr void clear() {
		rows = {};
		ccs.resetDefaults();
	}

	constexpr bool operator==(const MidiRouting&) const = default;
};

/// The longest MIDI OUT row name with its part names (`CHORDS 2 (...)`) that fits a menu row before a channel value.
constexpr int32_t kMidiRowLabelMaxChars = 16;

/// Writes the names of `genre`'s parts that take row `row` into `out` (spec §10.8, **Where it's set**), for the MIDI
/// OUT menu's row label: joined with "+" in roster order, leaving out a part named as its role (BASS on the BASS row).
/// Writes "" if no part takes the row, or each one is named as its role. Truncates to fit `out`, null included.
void midiRowPartNames(const Genre& genre, int32_t row, std::span<char> out);

/// Stable XML and test-port name for row 0..11 ("drums", ..., "fx", "drums2", ..., "fx2"), or "" out of range.
[[nodiscard]] const char* midiRoutingRowName(int32_t row);

/// Row index 0..11 for `name` (case-insensitive), or -1 if unknown.
[[nodiscard]] int32_t findMidiRoutingRow(std::string_view name);

/// Stable XML and test-port name for a SoundControl ("brightness", ..., "thin"), or "" out of range.
[[nodiscard]] const char* midiCcControlName(SoundControl control);

/// SoundControl index 0..5 for `name` (case-insensitive), or -1 if unknown.
[[nodiscard]] int32_t findMidiCcControl(std::string_view name);

/// Writes 0..119 into `out` as decimal digits, null-terminated (no libc stdio).
void formatMidiCcNumber(uint8_t cc, char (&out)[4]);

/// Formats `cc` as decimal 0..119 in `out`, or returns `"off"` when unmapped.
[[nodiscard]] const char* formatMidiCcValue(MidiCc cc, char (&out)[4]);

/// Fixed MIDI note for a Drums or FX Kit lane (spec §10.8): General MIDI drum map for Drums, white keys from middle C
/// for FX. Returns -1 for Lane::None or out of range.
[[nodiscard]] constexpr int32_t midiLaneNote(Lane lane) {
	switch (lane) {
	case Lane::Kick:
		return 36;
	case Lane::Rim:
		return 37;
	case Lane::Snare:
		return 38;
	case Lane::Clap:
		return 39;
	case Lane::ClosedHat:
		return 42;
	case Lane::OpenHat:
		return 46;
	case Lane::Tom:
		return 47;
	case Lane::Crash:
		return 49;
	case Lane::Ride:
		return 51;
	case Lane::Perc1:
		return 63;
	case Lane::Perc2:
		return 64;
	case Lane::Riser:
		return 60;
	case Lane::Fall:
		return 62;
	case Lane::Impact:
		return 64;
	case Lane::Siren:
		return 65;
	case Lane::None:
		return -1;
	}
	return -1;
}

/// The root tag, and the text a whole file ends with (for XMLSerializer's write check).
constexpr const char* kMidiRoutingTag = "midiOut";
constexpr const char* kMidiRoutingFileEnd = "</midiOut>\n";

/// Where writeMidiRouting() writes: the firmware backs this with stock XMLSerializer, the harness with plain text.
class MidiRoutingWriter {
public:
	virtual ~MidiRoutingWriter() = default;
	virtual void openTag(const char* tag) = 0;
	virtual void attribute(const char* name, const char* value) = 0;
	virtual void endAttributes() = 0;
	virtual void closeEmptyTag() = 0;
	virtual void closeTag(const char* tag) = 0;
};

/// Writes `routing` as a `GENERATIVE/MIDI OUT.XML` document: one `<route>` per routed row and one `<cc>` per control
/// whose CC isn't its default.
void writeMidiRouting(MidiRoutingWriter& writer, const MidiRouting& routing);

/// Parses `GENERATIVE/MIDI OUT.XML` into `out`. Returns false on malformed XML, an unknown or duplicate row or
/// control, a channel outside 1..16, or a CC that is neither `off` nor 0..119, leaving `out` with every row OFF and
/// every CC at its default. A control with no `<cc>` element keeps its default CC.
[[nodiscard]] bool parseMidiRouting(std::string_view text, MidiRouting& out);

} // namespace deluge::generative
