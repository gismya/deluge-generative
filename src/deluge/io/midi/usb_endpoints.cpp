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

#include "io/midi/usb_endpoints.h"
#include "deluge/deluge.h" // usbInitializationPeriodComplete
#include "gui/l10n/strings.h"
#include "io/midi/mapping_index_stale.h"
#include "io/midi/midi_device_manager.h"
#include "io/midi/midi_engine.h"
#include "util/notify.h"
#include <algorithm>
#include <optional>
#include <string>
#include <string_view>

namespace deluge::midi {

namespace {

/// The one USB controller the hosted slots hang off.
constexpr int32_t kController = 0;
static_assert(DELUGE_USB_NUM_CONTROLLERS == 1, "the hosted slots are one controller's");

/// Cables a connection holds (ConnectedUSBMIDIDevice::cable).
constexpr uint8_t kMaxCables = 4;

/// Devices that take no MIDI from the Deluge.
bool sent_midi(std::string_view name) {
	return name != "Synthstrom MIDI Foot Controller" && name != "LUMI Keys BLOCK";
}

/// What a hosted device's later cable is called: the device's name and its jack's ("SQ-1 CTRL"), the jack's alone when
/// it already starts with the device's, else the device's and the cable's number ("SQ-1 2").
std::string port_name(const std::string& device, const char (&jack)[DELUGE_USB_CABLE_NAME_BYTES], uint8_t cable) {
	const std::string_view name{jack, static_cast<size_t>(std::find(std::begin(jack), std::end(jack), '\0') - jack)};
	if (name.empty()) {
		return device + " " + std::to_string(cable + 1);
	}
	if (name.starts_with(device)) {
		return std::string{name};
	}
	return device + " " + std::string{name};
}

/// The hosted slot behind @p port, if it is one.
std::optional<uint8_t> slot_of(DelugeMidiPort port) {
	for (uint8_t slot = 0; slot < MAX_NUM_USB_MIDI_DEVICES; slot++) {
		if (deluge_midi_usb_host_port(slot) == port) {
			return slot;
		}
	}
	return std::nullopt;
}

} // namespace

void UsbEndpoints::poll() {
	// Every port the app follows, not only deluge_midi_port_count()'s: a board with nothing on it may count none, and
	// what went must still be seen going. DIN is always there.
	for (DelugeMidiPort port = DELUGE_MIDI_DIN + 1; port < seen_.size(); port++) {
		DelugeMidiEndpoint endpoint{};
		const uint32_t generation = deluge_midi_endpoint(port, &endpoint) ? endpoint.generation : 0;
		if (generation == seen_[port]) {
			continue;
		}
		if (seen_[port] != 0) {
			disconnect_port(port);
		}
		seen_[port] = generation != 0 && connect_port(port, endpoint) ? generation : 0;
		// The board serves the port only for the connection accepted: what was sent for another is refused or dropped
		deluge_midi_endpoint_accept(port, seen_[port]);
	}
}

bool UsbEndpoints::computer_connected() const {
	return seen_[deluge_midi_usb_peripheral_port()] != 0;
}

bool UsbEndpoints::connect_port(DelugeMidiPort port, const DelugeMidiEndpoint& endpoint) {
	if (port == deluge_midi_usb_peripheral_port()) {
		// The computer's cables are the Deluge's own upstream devices, whatever it reports (their mapping is 5b2's).
		MIDIDeviceManager::configuredAsPeripheral(kController);
		return true;
	}
	const std::optional<uint8_t> slot = slot_of(port);
	return !slot || connect(*slot, endpoint);
}

void UsbEndpoints::disconnect_port(DelugeMidiPort port) {
	if (port == deluge_midi_usb_peripheral_port()) {
		MIDIDeviceManager::detachedAsPeripheral(kController);
		midiEngine.abandon_peripheral_sysex();
		return;
	}
	if (const std::optional<uint8_t> slot = slot_of(port)) {
		disconnect(*slot);
	}
}

bool UsbEndpoints::connect(uint8_t slot, const DelugeMidiEndpoint& endpoint) {
	const uint8_t cables = std::min(std::max(endpoint.cables_from_device, endpoint.cables_to_device), kMaxCables);
	if (cables == 0) {
		return true; // nothing to read or send
	}
	std::string name{endpoint.name, std::find(std::begin(endpoint.name), std::end(endpoint.name), '\0')};
	Device* device =
	    MIDIDeviceManager::getOrCreateHostedMIDIDeviceFromDetails(&name, endpoint.vendor_id, endpoint.product_id);
	if (device == nullptr) {
		return false; // out of RAM: the next poll tries again
	}

	ConnectedUSBMIDIDevice& connection = connectedUSBMIDIDevices[kController][slot];
	connection.setup();
	connection.maxPortConnected = cables - 1;
	// A device with no cables towards it (a source) has nothing to send on
	connection.canHaveMIDISent = endpoint.cables_to_device > 0 && sent_midi(device->name());
	const bool maySend = connection.canHaveMIDISent != 0;
	for (uint8_t cable = 0; cable < cables; cable++) {
		// Each cable after the first is a device of its own, named for its jack ("SQ-1 CTRL") or else its number
		// ("SQ-1 2"); a cable towards the device has a route to it. Its input goes where its input mode says.
		Device* port = device;
		if (cable > 0) {
			std::string portName = port_name(device->name(), endpoint.cable_names[cable], cable);
			port = MIDIDeviceManager::getOrCreateHostedMIDIDeviceFromDetails(&portName, endpoint.vendor_id,
			                                                                 endpoint.product_id, cable);
			if (port == nullptr) {
				port = device; // out of RAM: the cable is the first's, sent nothing of its own
			}
		}
		connection.cable[cable] = port;
		if (port != device || cable == 0) {
			if (cable == 0 || cable < endpoint.cables_to_device) { // the first keeps its route, even a source's
				(void)port->routes().add({.port = connection.port, .group = cable, .may_send = maySend});
			}
			MIDIDeviceManager::connectedNow(*port, slot);
		}
	}
	MIDIDeviceManager::recountSmallestMPEZones();  // after the devices' connection slots are set
	device->connection().freshly_connected = true; // the routine runs its connect hook
	markMappingDevicesChanged();

	// Not while a hub's devices enumerate at once (the app's window after a hub attaches)
	if (usbInitializationPeriodComplete()) {
		std::string text{device->name()};
		text.append(" attached");
		base::notify::notice(text, base::notify::Notice::Kind::Console);
	}
	return true;
}

void UsbEndpoints::disconnect(uint8_t slot) {
	ConnectedUSBMIDIDevice& connection = connectedUSBMIDIDevices[kController][slot];
	for (int32_t cable = 0; cable <= connection.maxPortConnected; cable++) {
		if (Device* device = connection.cable[cable]) {
			device->connection().slots &= ~(1 << slot);
			device->routes().remove_on(connection.port);
			device->group().forget_sysex(); // a SysEx begun before the detach never ends
			device->group().forget_held();  // no note-off comes for a note held when it went
		}
		connection.cable[cable] = nullptr;
	}
	midiEngine.forget_port(connection.port);
	MIDIDeviceManager::recountSmallestMPEZones();
	markMappingDevicesChanged();
	if (usbInitializationPeriodComplete()) {
		base::notify::notice(l10n::String::STRING_FOR_USB_DEVICE_DETACHED, base::notify::Notice::Kind::Console);
	}
}

UsbEndpoints& usb_endpoints() {
	static UsbEndpoints endpoints;
	return endpoints;
}

} // namespace deluge::midi
