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

#include "storage/audio/mono_wav.h"
#include "definitions.h"
#include <cctype>
#include <cstring>

namespace deluge::mono_wav {

PLACE_SDRAM_TEXT MonoMode resolveAutoMode(uint64_t sumAbsLeft, uint64_t sumAbsRight) {
	if (sumAbsRight < (sumAbsLeft >> 6)) {
		return MonoMode::LEFT;
	}
	if (sumAbsLeft < (sumAbsRight >> 6)) {
		return MonoMode::RIGHT;
	}
	return MonoMode::MIX;
}

namespace {

PLACE_SDRAM_TEXT void put32(uint8_t*& pos, uint32_t value) {
	for (int32_t i = 0; i < 4; i++) {
		*pos++ = value >> (8 * i);
	}
}

PLACE_SDRAM_TEXT void put16(uint8_t*& pos, uint16_t value) {
	*pos++ = value;
	*pos++ = value >> 8;
}

PLACE_SDRAM_TEXT void putTag(uint8_t*& pos, char const* fourCC) {
	for (int32_t i = 0; i < 4; i++) {
		*pos++ = fourCC[i];
	}
}

} // namespace

PLACE_SDRAM_TEXT uint32_t dataPaddingBytes(Format const& format) {
	return (format.numFrames * format.byteDepth) & 1;
}

PLACE_SDRAM_TEXT size_t writeHeader(uint8_t* out, Format const& format) {
	uint8_t* pos = out;
	uint32_t dataLength = format.numFrames * format.byteDepth;
	bool hasMidiNote = format.midiNote >= 0 && format.midiNote < 128;
	bool hasSmpl = format.hasLoop || hasMidiNote;
	uint32_t numLoops = format.hasLoop ? 1 : 0;
	uint32_t smplLength = 36 + 24 * numLoops;
	uint32_t headerLength = 44 + (hasSmpl ? 8 + smplLength : 0);

	putTag(pos, "RIFF");
	put32(pos, headerLength - 8 + dataLength + dataPaddingBytes(format));
	putTag(pos, "WAVE");

	putTag(pos, "fmt ");
	put32(pos, 16);
	put16(pos, 1); // PCM
	put16(pos, 1); // Channels
	put32(pos, format.sampleRate);
	put32(pos, format.sampleRate * format.byteDepth); // Bytes per second
	put16(pos, format.byteDepth);                     // Bytes per frame
	put16(pos, format.byteDepth * 8);

	if (hasSmpl) {
		uint32_t unityNote = 0;
		uint32_t pitchFraction = 0;
		if (hasMidiNote) {
			unityNote = static_cast<uint32_t>(format.midiNote);
			pitchFraction = static_cast<uint32_t>((format.midiNote - unityNote) * 4294967296.0);
		}

		putTag(pos, "smpl");
		put32(pos, smplLength);
		put32(pos, 0);                                                           // Manufacturer
		put32(pos, 0);                                                           // Product
		put32(pos, (1000000000 + (format.sampleRate >> 1)) / format.sampleRate); // Nanoseconds per sample
		put32(pos, unityNote);
		put32(pos, pitchFraction);
		put32(pos, 0); // SMPTE format
		put32(pos, 0); // SMPTE offset
		put32(pos, numLoops);
		put32(pos, 0); // Sampler data bytes

		if (format.hasLoop) {
			put32(pos, 0); // Cue point ID
			put32(pos, 0); // Forward loop
			put32(pos, format.loopStart);
			put32(pos, format.loopEnd);
			put32(pos, 0); // Fraction
			put32(pos, 0); // Play count: forever
		}
	}

	putTag(pos, "data");
	put32(pos, dataLength);

	return pos - out;
}

namespace {

/// The length of path without the extension of its file name, if it has one.
PLACE_SDRAM_TEXT size_t lengthWithoutExtension(char const* path) {
	char const* dot = strrchr(path, '.');
	char const* slash = strrchr(path, '/');
	if (dot != nullptr && (slash == nullptr || dot > slash)) {
		return dot - path;
	}
	return strlen(path);
}

/// Builds a string in a fixed buffer, remembering if it didn't fit
class Builder {
public:
	Builder(char* out, size_t outSize) : out_(out), outSize_(outSize) {}

	PLACE_SDRAM_TEXT Builder& add(char const* text, size_t length) {
		if (length_ + length >= outSize_) {
			fits_ = false;
			return *this;
		}
		memcpy(&out_[length_], text, length);
		length_ += length;
		out_[length_] = 0;
		return *this;
	}

	Builder& add(char const* text) { return add(text, strlen(text)); }

	PLACE_SDRAM_TEXT Builder& add(int32_t number) {
		char digits[12];
		int32_t numDigits = 0;
		do {
			digits[sizeof(digits) - 1 - numDigits++] = '0' + number % 10;
			number /= 10;
		} while (number > 0);
		return add(&digits[sizeof(digits) - numDigits], numDigits);
	}

	[[nodiscard]] bool fits() const { return fits_ && outSize_ > 0; }

private:
	char* out_;
	size_t outSize_;
	size_t length_ = 0;
	bool fits_ = true;
};

/// Builds <sourcePath without its extension><suffix><number, if above 1><extension>, where a null extension keeps the
/// source's (or its lack of one)
PLACE_SDRAM_TEXT bool makeSiblingPath(char* out, size_t outSize, char const* sourcePath, char const* suffix,
                                      int32_t number, char const* extension) {
	size_t stemLength = lengthWithoutExtension(sourcePath);
	Builder builder(out, outSize);
	builder.add(sourcePath, stemLength).add(suffix);
	if (number > 1) {
		builder.add(number);
	}
	return builder.add((extension != nullptr) ? extension : &sourcePath[stemLength]).fits();
}

PLACE_SDRAM_TEXT PickResult pickSiblingPath(char* out, size_t outSize, char const* sourcePath, char const* suffix,
                                            char const* extension, bool (*isTaken)(char const* path)) {
	for (int32_t number = 1; number <= kMaxMonoFileNumber; number++) {
		if (!makeSiblingPath(out, outSize, sourcePath, suffix, number, extension)) {
			return PickResult::TOO_LONG;
		}
		if (!isTaken(out)) {
			return PickResult::PICKED;
		}
	}
	return PickResult::ALL_TAKEN;
}

} // namespace

PLACE_SDRAM_TEXT bool makeMonoFilePath(char* out, size_t outSize, char const* sourcePath, int32_t number) {
	return makeSiblingPath(out, outSize, sourcePath, "_MONO", number, ".WAV");
}

PLACE_SDRAM_TEXT PickResult pickMonoFilePath(char* out, size_t outSize, char const* sourcePath,
                                             bool (*isTaken)(char const* path)) {
	return pickSiblingPath(out, outSize, sourcePath, "_MONO", ".WAV", isTaken);
}

PLACE_SDRAM_TEXT PickResult pickBackupFilePath(char* out, size_t outSize, char const* sourcePath,
                                               bool (*isTaken)(char const* path)) {
	return pickSiblingPath(out, outSize, sourcePath, "_ORIGINAL", nullptr, isTaken);
}

PLACE_SDRAM_TEXT std::string_view fileNameWithoutExtension(char const* path) {
	char const* slash = strrchr(path, '/');
	char const* name = (slash != nullptr) ? slash + 1 : path;
	char const* dot = strrchr(name, '.');
	size_t length = (dot != nullptr && dot != name) ? dot - name : strlen(name);
	return {name, length};
}

PLACE_SDRAM_TEXT bool makeRecordingChannelName(char* out, size_t outSize, char const* sourcePath) {
	std::string_view name = fileNameWithoutExtension(sourcePath);
	size_t length = name.size();

	// Recordings are named <channel>_<number>: drop the number, if a name is left
	size_t digitsStart = length;
	while (digitsStart > 0 && isdigit(static_cast<unsigned char>(name[digitsStart - 1]))) {
		digitsStart--;
	}
	if (digitsStart > 1 && digitsStart < length && name[digitsStart - 1] == '_') {
		length = digitsStart - 1;
	}

	return Builder(out, outSize).add(name.data(), length).add("_MONO").fits();
}

} // namespace deluge::mono_wav
