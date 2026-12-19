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

#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace deluge {

/// How a stereo sample becomes mono. AUTO picks one of the others from the audio.
enum class MonoMode : uint8_t {
	AUTO,
	MIX,
	LEFT,
	RIGHT,
};

} // namespace deluge

/// The pure parts of converting a stereo sample to a mono WAV file: no card, no Sample.
namespace deluge::mono_wav {

/// AUTO's choice, from the sums of |L| and |R| over the whole sample: a channel quieter than the other one / 64 (the
/// sample recorder's "no right channel" rule) is dropped, otherwise both are mixed.
MonoMode resolveAutoMode(uint64_t sumAbsLeft, uint64_t sumAbsRight);

/// One mono value from a stereo frame, all as left-justified 32-bit values. MIX is (L + R) / 2 rounded down, which
/// can't clip. AUTO must be resolved first.
inline int32_t downmix(int32_t left, int32_t right, MonoMode mode) {
	switch (mode) {
	case MonoMode::LEFT:
		return left;
	case MonoMode::RIGHT:
		return right;
	default:
		return static_cast<int32_t>((static_cast<int64_t>(left) + right) >> 1);
	}
}

/// One value of a Sample's audio data, after the cluster loader has made it native (little-endian, signed), as a
/// left-justified 32-bit value.
inline int32_t readSample(uint8_t const* bytes, int32_t byteDepth) {
	uint32_t value = 0;
	for (int32_t i = 0; i < byteDepth; i++) {
		value |= static_cast<uint32_t>(bytes[i]) << (8 * (4 - byteDepth + i));
	}
	return static_cast<int32_t>(value);
}

/// Writes the top byteDepth (2 or 3) bytes of value, little-endian.
inline void writeSample(uint8_t* bytes, int32_t value, int32_t byteDepth) {
	for (int32_t i = 0; i < byteDepth; i++) {
		bytes[i] = static_cast<uint32_t>(value) >> (8 * (4 - byteDepth + i));
	}
}

/// The output's bytes per sample: 16-bit stays 16-bit, anything else becomes 24-bit.
constexpr int32_t outputByteDepth(int32_t sourceByteDepth) {
	return (sourceByteDepth == 2) ? 2 : 3;
}

/// What goes in a mono WAV file's header.
struct Format {
	uint32_t sampleRate;
	uint8_t byteDepth; ///< 2 or 3
	uint32_t numFrames;
	bool hasLoop = false;
	uint32_t loopStart = 0;
	uint32_t loopEnd = 0;
	/// Below 0: none. Fractions are kept. Note 0 with no fraction is written, but the smpl chunk can't tell it from no
	/// note, so it reads back as none.
	float midiNote = -1;
};

/// The header writeHeader() writes is at most this long.
constexpr size_t kMaxHeaderSize = 112;

/// Writes the header of a PCM mono WAV file, ending with the "data" chunk's header, so the audio data follows it. A
/// "smpl" chunk holds the loop and MIDI note when there are any. Returns its length.
size_t writeHeader(uint8_t* out, Format const& format);

/// The zero byte that must follow audio data of an odd length, as RIFF chunks are word-aligned.
uint32_t dataPaddingBytes(Format const& format);

/// The pick...FilePath() functions try this many names before giving up: pickMonoFilePath()'s mono names and
/// pickBackupFilePath()'s backup names alike.
constexpr int32_t kMaxMonoFileNumber = 9999;

/// The path for a mono copy of sourcePath, next to it: <NAME>_MONO.WAV for number 1, <NAME>_MONO<number>.WAV after
/// that. False if it doesn't fit in out.
bool makeMonoFilePath(char* out, size_t outSize, char const* sourcePath, int32_t number);

/// What the pick...FilePath() functions found.
enum class PickResult : uint8_t {
	PICKED,    ///< out holds a free name
	TOO_LONG,  ///< The names don't fit in out
	ALL_TAKEN, ///< Every name up to kMaxMonoFileNumber is taken
};

/// Puts in out the first path makeMonoFilePath() makes that isTaken() says is free.
PickResult pickMonoFilePath(char* out, size_t outSize, char const* sourcePath, bool (*isTaken)(char const* path));

/// Puts in out a free path for the original file while its mono copy takes its name: next to it, as
/// <NAME>_ORIGINAL<extension>, then <NAME>_ORIGINAL2<extension> ..., keeping the original's extension (or lack of one),
/// so a backup left behind is still the file it was.
PickResult pickBackupFilePath(char* out, size_t outSize, char const* sourcePath, bool (*isTaken)(char const* path));

/// The name of the file at path, without its folders or its extension. A name starting with a dot keeps it.
std::string_view fileNameWithoutExtension(char const* path);

/// The channel name a mono copy of the recording at sourcePath gets in its new recording file name: the source's name
/// without its extension and its recording number ("_003", "_1000"), then "_MONO". False if it doesn't fit in out.
bool makeRecordingChannelName(char* out, size_t outSize, char const* sourcePath);

/// Frames handled between two calls of forEachFrame()'s onYield
constexpr uint32_t kFramesPerYield = 512;

/// Counts frames done out of a total, and calls a callback with the percentage done each time it changes.
class Progress {
public:
	using Callback = void (*)(int32_t percent);

	Progress(Callback callback, uint64_t total) : callback_(callback), total_(total ? total : 1) {}

	void advance(uint64_t amount) {
		done_ += amount;
		auto percent = static_cast<int32_t>(done_ * 100 / total_);
		if (callback_ != nullptr && percent != lastPercent_) {
			lastPercent_ = percent;
			callback_(percent);
		}
	}

private:
	Callback callback_;
	uint64_t total_;
	uint64_t done_ = 0;
	int32_t lastPercent_ = -1;
};

/// Calls onFrame() numFrames times, and onYield() before each block of kFramesPerYield frames but the first. Advances
/// progress by every frame done, so after the last one it has counted all numFrames. Stops, and returns false, as soon
/// as onFrame returns false. Always inlined, so the loop is in its caller's code section.
template <typename OnFrame, typename OnYield>
[[gnu::always_inline]] inline bool forEachFrame(uint32_t numFrames, Progress& progress, OnFrame onFrame,
                                                OnYield onYield) {
	uint32_t sinceProgress = 0;
	for (uint32_t frame = 0; frame < numFrames; frame++) {
		if (sinceProgress == kFramesPerYield) {
			progress.advance(sinceProgress);
			sinceProgress = 0;
			onYield();
		}
		if (!onFrame()) {
			return false;
		}
		sinceProgress++;
	}
	progress.advance(sinceProgress);
	return true;
}

} // namespace deluge::mono_wav
