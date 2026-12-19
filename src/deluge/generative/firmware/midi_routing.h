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

// Device-wide MIDI routing setting persisted in `GENERATIVE/MIDI OUT.XML` (spec §10.8).
// Read once on first use after boot (a menu open or a build); written asynchronously when MIDI OUT closes after a
// change, waiting while another card job holds the card.

#pragma once

#include "generative/core/midi_routing.h"
#include <cstdint>

namespace deluge::generative::firmware {

constexpr char kGenerativeFolder[] = "GENERATIVE";
constexpr char kMidiRoutingPath[] = "GENERATIVE/MIDI OUT.XML";

/// Holds the active MIDI routing in SDRAM (zero-filled at boot: all rows OFF, unloaded).
class MidiRoutingStore {
public:
	/// Loads `GENERATIVE/MIDI OUT.XML` on first call after boot when the card is free (UI / test port). Returns whether
	/// the routing is loaded: false while the card is busy before the first read, when nothing may edit it.
	bool ensureLoaded();

	/// Loads `GENERATIVE/MIDI OUT.XML` on first call after boot from inside a runner job that already holds the card.
	void ensureLoadedInJob();

	[[nodiscard]] const MidiRouting& routing() const { return routing_; }

	/// Updates one row in memory; marks dirty and returns true only when the route actually changed.
	bool setRow(int32_t row, MidiRoute route);

	/// Updates one sound control's CC mapping in memory; marks dirty and returns true only when it actually changed.
	bool setCc(SoundControl control, MidiCc cc);

	/// Schedules the deferred card write if dirty and not already scheduled. Runs only after MIDI OUT closes and no
	/// card job holds the card.
	void scheduleSaveIfDirty();

	/// Scheduler task body: writes `GENERATIVE/MIDI OUT.XML` when MIDI OUT is closed and the card is free.
	void runSaveTask();

#if ENABLE_SYSEX_TEST
	/// Test port: sets one row in memory without dirtying the card file.
	void setRowForTest(int32_t row, MidiRoute route);
	/// Test port: sets one sound control's CC in memory without dirtying the card file.
	void setCcForTest(SoundControl control, MidiCc cc);
	/// Test port: resets all six sound-control CCs to defaults in memory without dirtying the card file.
	void resetCcsForTest();
	/// Test port: clears every row to OFF and resets CCs to defaults in memory without dirtying the card file.
	void clearForTest();
	/// Test port (`reset settings`): as clearForTest(), so nothing reads the card file until a reboot (#599). A save
	/// still pending keeps its edit, to write it.
	void resetForTest();
#endif

private:
	void loadFromCard();

	MidiRouting routing_{};
	bool loaded_ = false;
	bool dirty_ = false;
	bool saveScheduled_ = false;
};

extern MidiRoutingStore midiRouting;

} // namespace deluge::generative::firmware
