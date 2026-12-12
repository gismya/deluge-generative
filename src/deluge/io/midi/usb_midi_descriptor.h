/*
 * Copyright © 2026 Synthstrom Audible Limited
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

// Shared by the USB host driver (C) and the unit tests (C++), so plain C only.
#include <stdint.h>

#define USB_MIDI_MAX_PORTS 4

/// Counts the MIDI ports (USB-MIDI "cables") of a hosted device's MIDIStreaming interface.
///
/// `table` points at the interface descriptor and `length` is the number of descriptor bytes from there. Each bulk
/// endpoint is followed by a class-specific endpoint descriptor (type 0x25, subtype 0x01 MS_GENERAL) whose
/// bNumEmbMIDIJack gives the number of ports on that endpoint. Returns the larger of the IN and OUT counts, clamped
/// to 1..USB_MIDI_MAX_PORTS, so a device that doesn't describe its jacks keeps working as a single port.
static inline int usbMidiCountPorts(const uint8_t* table, uint16_t length) {
	int ports = 1;
	uint16_t offset = 0;
	while (offset + 1 < length) {
		uint8_t descLength = table[offset];
		uint8_t descType = table[offset + 1];
		if (descLength < 2) {
			break; // Malformed - stop rather than loop forever
		}
		if (offset > 0 && descType == 0x04) {
			break; // The next interface - ours is done
		}
		if (descType == 0x25 && descLength >= 4 && offset + 3 < length && table[offset + 2] == 0x01) {
			int numJacks = table[offset + 3];
			if (numJacks > ports) {
				ports = numJacks;
			}
		}
		offset += descLength;
	}
	return ports > USB_MIDI_MAX_PORTS ? USB_MIDI_MAX_PORTS : ports;
}
