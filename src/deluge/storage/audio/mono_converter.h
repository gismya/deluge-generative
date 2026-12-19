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

class AudioFile;
class Sample;
class String;

/// Converts a loaded stereo Sample to a mono WAV file. It has no UI: the menus call it.
///
/// Where the mono file goes (Target):
/// - NEW_FILE, the Sample being an unsaved audio clip recording (tempFilePathForRecording set): a new recording in the
///   CLIPS folder, written to its temp path, so saving the song moves it like any recording and not saving discards it.
/// - NEW_FILE, any other Sample: next to the source, as <NAME>_MONO.WAV, then <NAME>_MONO2.WAV ... if taken. "Next to"
///   means next to the Sample's filePath, also when the Sample was read from loadedFromAlternatePath (a song saved with
///   its media collected): the new file goes to the original location, not the song's folder. The original is kept.
/// - REPLACE_ORIGINAL: in place of the file the Sample was read from (loadedFromAlternatePath if set, else filePath),
///   under its name, so everything that uses the file gets the mono version from now on. Not for an unsaved recording.
///
/// The output is PCM at the source's sample rate, 16-bit if the source is 16-bit and 24-bit otherwise, and keeps the
/// source file's loop points and MIDI note. A note below 0 (an AIFF or inst note 0 tuned down) isn't kept, and note
/// 0 exactly is written but reads back as no note: the smpl chunk can't tell the two apart. Positions in the song
/// (start, end, loop points) are in frames, so they stay valid for the new Sample.
namespace deluge::mono_converter {

/// Gets the progress of a conversion, 0 to 100, each time it changes.
using ProgressCallback = mono_wav::Progress::Callback;

/// Called each time a conversion lets the audio run (every few hundred frames), so the caller can send what it shows
/// (the loading animation) to the display.
using RedrawCallback = void (*)();

/// Where the mono file goes: see the namespace's comment
enum class Target : uint8_t {
	NEW_FILE,
	REPLACE_ORIGINAL,
};

/// Whether convert() can work on this Sample: a loaded stereo Sample whose length is known. False for nullptr. Cheap,
/// for a menu item's isRelevant().
bool isConvertible(Sample const* sample);

/// Whether the Sample's file can be replaced: false for an unsaved recording, which has no file anything else uses.
bool canReplaceOriginal(Sample const& sample);

/// What convert() did, besides the error it returns
struct Outcome {
	/// On success, the new Sample (see convert())
	Sample* converted = nullptr;
	/// The mode it mixed with: what AUTO picked, else the mode asked for
	MonoMode modeUsed = MonoMode::AUTO;
	/// Whether it got as far as writing to the card. If not, it was refused, or couldn't read the source, before
	/// anything was written: the card is as it was.
	bool startedWriting = false;
};

/// Writes a mono copy of the Sample as a WAV file and loads a Sample for it, outcome.converted. Audio keeps running
/// meanwhile. The caller must make sure isConvertible(), that nothing is recording into the Sample, and for
/// REPLACE_ORIGINAL canReplaceOriginal() (else it's Error::BUG).
///
/// On success, outcome.converted is in audioFileManager.audioFiles and holds one reason for the caller, so it can't be
/// stolen before the caller points its holders at it: remove that reason once they hold their own. With
/// REPLACE_ORIGINAL it has the source's filePath and loadedFromAlternatePath, and the source is left with the path of
/// the original's backup and, if the backup was deleted, marked unloadable: the caller must cut its voices and point
/// its holders at outcome.converted before anything plays it again.
///
/// On an error, no new file is left behind, the original is where it was, and nothing in memory has changed. (Should
/// even putting the original back fail, the original is left as <NAME>_ORIGINAL and the mono file as <NAME>_MONO.WAV.)
/// Errors: SD_CARD, SD_CARD_FULL, INSUFFICIENT_RAM, FILE_CORRUPTED, FILE_TOO_BIG, FILE_ALREADY_EXISTS (every name
/// taken), POS_PAST_STRING (the path would be too long), what creating, renaming or loading a file returns, and for
/// REPLACE_ORIGINAL CANT_REPLACE_AIFF (refusesToReplace()), FILE_LOADED_TWICE (isLoadedTwice()) and FILE_READ_ONLY (the
/// original is marked read-only).
///
/// The errors that need no reading of the source come before AUTO reads it all: the paths, the Replace file checks
/// (above), FILE_TOO_BIG and SD_CARD_FULL as far as the card's free count tells.
Error convert(Sample& source, MonoMode mode, Target target, Outcome& outcome, ProgressCallback onProgress = nullptr,
              RedrawCallback onRedraw = nullptr);

/// The file an AudioFile was read from, which Replace file replaces: its loadedFromAlternatePath if set (for a song
/// saved with its media collected, the copy in the song's folder), else its filePath
String& fileReadFrom(AudioFile& audioFile);

/// Why Replace file can't replace the file the Sample was read from, known without the card: CANT_REPLACE_AIFF when
/// it's named .AIF or .AIFF, as the WAV data would get that name. Else Error::NONE.
Error refusesToReplace(Sample& sample);

/// Whether an AudioFile other than audioFile reads the file at path: one whose file it is (its loadedFromAlternatePath
/// if set, else its filePath; compared ignoring case), or a recording being written to it. Replace file refuses then:
/// the other would go on reading the clusters the mono file takes over.
bool isLoadedTwice(char const* path, AudioFile const& audioFile);

} // namespace deluge::mono_converter
