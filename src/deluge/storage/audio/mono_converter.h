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

#include "definitions_cxx.hpp"
#include "storage/audio/mono_wav.h"

class Sample;

/// Converts a loaded stereo Sample to a new mono WAV file, keeping the original file. It has no UI: the menus call it.
///
/// Where the new file goes:
/// - The Sample is an unsaved audio clip recording (tempFilePathForRecording set): a new recording in the CLIPS folder,
///   written to its temp path, so saving the song moves it like any recording and not saving discards it.
/// - Otherwise: next to the source, as <NAME>_MONO.WAV, then <NAME>_MONO2.WAV ... if taken. "Next to" means next to the
///   Sample's filePath, also when the Sample was read from loadedFromAlternatePath (a song saved with its media
///   collected): the new file goes to the original location, not the song's folder.
///
/// The output is PCM at the source's sample rate, 16-bit if the source is 16-bit and 24-bit otherwise, and keeps the
/// source file's loop points and MIDI note. A note below 0 (an AIFF or inst note 0 tuned down) isn't kept, and note
/// 0 exactly is written but reads back as no note: the smpl chunk can't tell the two apart. Positions in the song
/// (start, end, loop points) are in frames, so they stay valid for the new Sample.
namespace MonoConverter {

/// Gets the progress of a conversion, 0 to 100, each time it changes.
using ProgressCallback = void (*)(int32_t percent);

/// Called each time a conversion lets the audio run (every few hundred frames), so the caller can send what it shows
/// (the loading animation) to the display.
using RedrawCallback = void (*)();

/// What a successful convert() made.
struct Result {
	/// The Sample for the new file, already in audioFileManager.audioFiles. It holds one reason for the caller, so it
	/// can't be stolen before the caller points its holders at it: remove that reason once they hold their own.
	Sample* sample = nullptr;
	/// The mode used: AUTO is resolved to MIX, LEFT or RIGHT.
	MonoMode mode = MonoMode::MIX;
};

/// Whether convert() can work on this Sample: a loaded stereo Sample whose length is known. False for nullptr. Cheap,
/// for a menu item's isRelevant().
bool isConvertible(Sample const* sample);

/// Writes a mono copy of the Sample as a new WAV file and loads a Sample for it. Audio keeps running meanwhile.
/// The caller must make sure isConvertible() and that nothing is recording into the Sample (that's Error::BUG).
/// On an error, no file is left behind and nothing else has changed. Errors: SD_CARD, SD_CARD_FULL, INSUFFICIENT_RAM,
/// FILE_CORRUPTED, FILE_ALREADY_EXISTS (every _MONO name taken), POS_PAST_STRING (the path would be too long), or
/// what creating or loading the file returns.
Error convert(Sample& source, MonoMode mode, Result& result, ProgressCallback onProgress = nullptr,
              RedrawCallback onRedraw = nullptr);

} // namespace MonoConverter
