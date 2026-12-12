#include "CppUTest/TestHarness.h"
#include "io/midi/usb_midi_descriptor.h"
#include <cstdint>
#include <vector>

namespace {
// MIDIStreaming interface, then an OUT and an IN bulk endpoint, each followed by its MS_GENERAL descriptor
std::vector<uint8_t> streamingInterface(uint8_t outJacks, uint8_t inJacks) {
	std::vector<uint8_t> d = {9, 0x04, 1,    0,    2,    0x01, 0x03, 0, 0, // interface
	                          7, 0x24, 0x01, 0x00, 0x01, 0x41, 0x00};      // class-specific MS header
	d.insert(d.end(), {9, 0x05, 0x01, 0x02, 64, 0, 0, 0, 0});              // OUT endpoint
	d.insert(d.end(), {uint8_t(4 + outJacks), 0x25, 0x01, outJacks});
	for (uint8_t j = 0; j < outJacks; j++) {
		d.push_back(j + 1);
	}
	d.insert(d.end(), {9, 0x05, 0x81, 0x02, 64, 0, 0, 0, 0}); // IN endpoint
	d.insert(d.end(), {uint8_t(4 + inJacks), 0x25, 0x01, inJacks});
	for (uint8_t j = 0; j < inJacks; j++) {
		d.push_back(j + 0x11);
	}
	return d;
}
} // namespace

TEST_GROUP(UsbMidiDescriptorTests){};

TEST(UsbMidiDescriptorTests, singlePortDevice) {
	auto d = streamingInterface(1, 1);
	CHECK_EQUAL(1, usbMidiCountPorts(d.data(), d.size()));
}

TEST(UsbMidiDescriptorTests, twoPortsLikeTheSQ1) {
	auto d = streamingInterface(2, 2);
	CHECK_EQUAL(2, usbMidiCountPorts(d.data(), d.size()));
}

TEST(UsbMidiDescriptorTests, takesTheLargerDirection) {
	auto d = streamingInterface(3, 1);
	CHECK_EQUAL(3, usbMidiCountPorts(d.data(), d.size()));
}

TEST(UsbMidiDescriptorTests, clampsToFourPorts) {
	auto d = streamingInterface(8, 8);
	CHECK_EQUAL(4, usbMidiCountPorts(d.data(), d.size()));
}

TEST(UsbMidiDescriptorTests, stopsAtTheNextInterface) {
	auto d = streamingInterface(1, 1);
	auto other = streamingInterface(4, 4);
	d.insert(d.end(), other.begin(), other.end());
	CHECK_EQUAL(1, usbMidiCountPorts(d.data(), d.size()));
}

TEST(UsbMidiDescriptorTests, noJackDescriptorsMeansOnePort) {
	std::vector<uint8_t> d = {9, 0x04, 1, 0, 2, 0x01, 0x03, 0, 0, 7, 0x05, 0x01, 0x02, 64, 0, 0};
	CHECK_EQUAL(1, usbMidiCountPorts(d.data(), d.size()));
}

TEST(UsbMidiDescriptorTests, survivesMalformedLengths) {
	std::vector<uint8_t> d = {9, 0x04, 1, 0, 2, 0x01, 0x03, 0, 0, 0, 0x25};
	CHECK_EQUAL(1, usbMidiCountPorts(d.data(), d.size()));
	auto truncated = streamingInterface(2, 2);
	truncated.resize(truncated.size() - 3); // Cuts off the IN endpoint's jack count
	CHECK_EQUAL(2, usbMidiCountPorts(truncated.data(), truncated.size()));
}
