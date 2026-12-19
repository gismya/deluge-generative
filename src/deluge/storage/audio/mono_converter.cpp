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

#include "storage/audio/mono_converter.h"
#include "definitions.h"
#include "drivers/pic/pic.h"
#include "gui/ui_timer_manager.h"
#include "memory/general_memory_allocator.h"
#include "model/sample/sample.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/cluster/cluster.h"
#include "storage/storage_manager.h"
#include "util/functions.h"
#include <cstring>
#include <span>

extern "C" {
#include "fatfs/ff.h"
}

namespace deluge::mono_converter {

namespace {

/// Bytes the output is written in
constexpr size_t kWriteBufferSize = 32768;

using mono_wav::Progress;

PLACE_SDRAM_TEXT uint32_t absValue(int32_t value) {
	return (value < 0) ? 0u - static_cast<uint32_t>(value) : static_cast<uint32_t>(value);
}

/// Reads a stereo Sample's frames, in order, from its clusters, which the cluster loader has already converted to
/// native PCM. Holds a reason on the cluster it reads and the one after, so the cluster loader has copied the next
/// cluster's first bytes to the end of this one and a frame straddling the boundary can be read in one go. Gives
/// back its reasons when destroyed.
class FrameReader {
public:
	PLACE_SDRAM_TEXT explicit FrameReader(Sample& sample)
	    : sample_(sample), byteDepth_(sample.byteDepth), frameBytes_(sample.byteDepth * 2),
	      clusterIndex_(sample.audioDataStartPosBytes >> Cluster::size_magnitude),
	      posInCluster_(sample.audioDataStartPosBytes & (Cluster::size - 1)),
	      endClusterIndex_(sample.getFirstClusterIndexWithNoAudioData()) {}

	PLACE_SDRAM_TEXT ~FrameReader() {
		release(current_);
		release(next_);
	}

	FrameReader(FrameReader const&) = delete;
	FrameReader& operator=(FrameReader const&) = delete;

	PLACE_SDRAM_TEXT Error start() {
		Error error = load(clusterIndex_, current_);
		if (error != Error::NONE) {
			return error;
		}
		return loadNext();
	}

	PLACE_SDRAM_TEXT Error read(int32_t& left, int32_t& right) {
		if (posInCluster_ >= Cluster::size) {
			Error error = advance();
			if (error != Error::NONE) {
				return error;
			}
		}
		auto const* frame = reinterpret_cast<uint8_t const*>(&current_->data[posInCluster_]);
		left = mono_wav::readSample(frame, byteDepth_);
		right = mono_wav::readSample(frame + byteDepth_, byteDepth_);
		posInCluster_ += frameBytes_;
		return Error::NONE;
	}

private:
	PLACE_SDRAM_TEXT Error load(int32_t index, Cluster*& cluster) {
		if (index >= endClusterIndex_) {
			return Error::FILE_CORRUPTED; // The audio data ends before the Sample's length says
		}
		Error error = Error::NONE;
		cluster = sample_.clusters.getElement(index)->getCluster(&sample_, index, CLUSTER_LOAD_IMMEDIATELY, 0, &error);
		if (cluster == nullptr) {
			return (error == Error::NONE || error == Error::UNSPECIFIED) ? Error::SD_CARD : error;
		}
		return Error::NONE;
	}

	PLACE_SDRAM_TEXT Error loadNext() {
		if (clusterIndex_ + 1 >= endClusterIndex_) {
			return Error::NONE; // No frame straddles the end of the last cluster
		}
		return load(clusterIndex_ + 1, next_);
	}

	PLACE_SDRAM_TEXT Error advance() {
		posInCluster_ -= Cluster::size;
		release(current_);
		current_ = next_;
		next_ = nullptr;
		clusterIndex_++;
		if (current_ == nullptr) {
			return Error::FILE_CORRUPTED;
		}
		return loadNext();
	}

	PLACE_SDRAM_TEXT static void release(Cluster*& cluster) {
		if (cluster != nullptr) {
			audioFileManager.removeReasonFromCluster(*cluster, "E471");
			cluster = nullptr;
		}
	}

	Sample& sample_;
	int32_t byteDepth_;
	uint32_t frameBytes_;
	int32_t clusterIndex_;
	uint32_t posInCluster_;
	int32_t endClusterIndex_;
	Cluster* current_ = nullptr;
	Cluster* next_ = nullptr;
};

/// Buffers the output file's bytes and writes them in big blocks
class BufferedWriter {
public:
	PLACE_SDRAM_TEXT explicit BufferedWriter(FatFS::File& file) : file_(file) {
		buffer_ = static_cast<uint8_t*>(GeneralMemoryAllocator::get().allocLowSpeed(kWriteBufferSize));
	}

	PLACE_SDRAM_TEXT ~BufferedWriter() {
		if (buffer_ != nullptr) {
			delugeDealloc(buffer_);
		}
	}

	BufferedWriter(BufferedWriter const&) = delete;
	BufferedWriter& operator=(BufferedWriter const&) = delete;

	[[nodiscard]] bool allocated() const { return buffer_ != nullptr; }

	/// Room for numBytes (at most kMaxHeaderSize) at the end of the buffer, writing the buffer out first if needed.
	/// nullptr if that write failed.
	PLACE_SDRAM_TEXT uint8_t* reserve(size_t numBytes) {
		if (used_ + numBytes > kWriteBufferSize && flush() != Error::NONE) {
			return nullptr;
		}
		uint8_t* pos = &buffer_[used_];
		used_ += numBytes;
		return pos;
	}

	PLACE_SDRAM_TEXT Error flush() {
		if (error_ != Error::NONE) {
			return error_;
		}
		if (used_ == 0) {
			return Error::NONE;
		}
		auto written = file_.write({reinterpret_cast<std::byte*>(buffer_), used_});
		if (!written) {
			error_ = Error::SD_CARD;
		}
		else if (written.value() != used_) {
			error_ = Error::SD_CARD_FULL;
		}
		used_ = 0;
		return error_;
	}

	[[nodiscard]] Error error() const { return error_; }

private:
	FatFS::File& file_;
	uint8_t* buffer_ = nullptr;
	size_t used_ = 0;
	Error error_ = Error::NONE;
};

/// The in-memory search of isPathTaken()
PLACE_SDRAM_TEXT bool isInMemory(char const* path) {
	bool foundExact = false;
	audioFileManager.audioFiles.search(path, GREATER_OR_EQUAL, &foundExact);
	return foundExact;
}

/// Whether a file at this path exists on the card or as an AudioFile in memory
PLACE_SDRAM_TEXT bool isPathTaken(char const* path) {
	return isInMemory(path) || StorageManager::fileExists(path);
}

using PickFunction = mono_wav::PickResult (*)(char* out, size_t outSize, char const* sourcePath,
                                              bool (*isTaken)(char const* path));

/// Puts in `picked` the free path pick() finds next to sourcePath
PLACE_SDRAM_TEXT Error pickPath(PickFunction pick, char const* sourcePath, String& picked) {
	char pickedPath[256];
	switch (pick(pickedPath, sizeof(pickedPath), sourcePath, isPathTaken)) {
	case mono_wav::PickResult::PICKED:
		return picked.set(pickedPath);
	case mono_wav::PickResult::TOO_LONG:
		return Error::POS_PAST_STRING;
	case mono_wav::PickResult::ALL_TAKEN:
		break;
	}
	return Error::FILE_ALREADY_EXISTS;
}

/// Gets the card ready and puts in monoPath the path New file would write the mono copy of sourcePath at
PLACE_SDRAM_TEXT Error pickMonoPath(char const* sourcePath, String& monoPath) {
	Error error = StorageManager::initSD();
	if (error != Error::NONE) {
		return error;
	}
	return pickPath(mono_wav::pickMonoFilePath, sourcePath, monoPath);
}

} // namespace

PLACE_SDRAM_TEXT String& fileReadFrom(AudioFile& audioFile) {
	return audioFile.loadedFromAlternatePath.isEmpty() ? audioFile.filePath : audioFile.loadedFromAlternatePath;
}

PLACE_SDRAM_TEXT Error refusesToReplace(Sample& sample) {
	return isAiffFilename(fileReadFrom(sample).get()) ? Error::CANT_REPLACE_AIFF : Error::NONE;
}

PLACE_SDRAM_TEXT bool isLoadedTwice(char const* path, AudioFile const& audioFile) {
	// Not a search by path: the list is sorted by filePath, and an AudioFile may have been read from another file
	AudioFileVector& audioFiles = audioFileManager.audioFiles;
	for (int32_t i = 0; i < audioFiles.getNumElements(); i++) {
		auto* other = static_cast<AudioFile*>(audioFiles.getElement(i));
		if (other == &audioFile) {
			continue;
		}
		if (fileReadFrom(*other).equalsCaseIrrespective(path)) {
			return true;
		}
		if (other->type == AudioFileType::SAMPLE
		    && static_cast<Sample*>(other)->tempFilePathForRecording.equalsCaseIrrespective(path)) {
			return true;
		}
	}
	return false;
}

namespace {

/// Whether the file at path is marked read-only. FatFS renames such a file but won't delete it.
PLACE_SDRAM_TEXT Error checkNotReadOnly(char const* path) {
	FILINFO info;
	FRESULT result = f_stat(path, &info);
	if (result != FR_OK) {
		return fresultToDelugeErrorCode(result);
	}
	return (info.fattrib & AM_RDO) ? Error::FILE_READ_ONLY : Error::NONE;
}

/// A new recording's paths for the mono copy of an unsaved recording. Sets recordingNumber to the last recording number
/// it took.
PLACE_SDRAM_TEXT Error chooseRecordingPaths(Sample& source, String& filePath, String& tempFilePath,
                                            int32_t& recordingNumber) {
	char channelName[64];
	if (!mono_wav::makeRecordingChannelName(channelName, sizeof(channelName), source.filePath.get())) {
		strcpy(channelName, "MONO");
	}
	// The recording paths are only checked against the card: skip one an AudioFile in memory still has
	constexpr int32_t kMaxTries = 100;
	String lastTry;
	for (int32_t tries = 0; tries < kMaxTries; tries++) {
		uint32_t number = 0;
		Error error = audioFileManager.getUnusedAudioRecordingFilePath(
		    filePath, &tempFilePath, AudioRecordingFolder::CLIPS, &number, channelName, &currentSong->name);
		if (error != Error::NONE) {
			return error;
		}
		recordingNumber = static_cast<int32_t>(number);
		if (!isInMemory(filePath.get())) {
			return Error::NONE;
		}
		if (filePath.equals(&lastTry)) {
			break; // A named song's recordings are numbered from what's on the card: every try gives this path
		}
		lastTry.set(&filePath);
	}
	return Error::FILE_ALREADY_EXISTS;
}

/// Whether the card has room for numBytes more, as far as FatFS knows
PLACE_SDRAM_TEXT bool cardHasRoomFor(uint64_t numBytes) {
	uint32_t freeClusters = fileSystem.free_clst;
	if (freeClusters > fileSystem.n_fatent - 2) {
		return true; // Not known
	}
	uint64_t clusterBytes = static_cast<uint64_t>(fileSystem.csize) * 512;
	return (numBytes + clusterBytes - 1) / clusterBytes <= freeClusters;
}

PLACE_SDRAM_TEXT int32_t& highestRecordingNumber() {
	return audioFileManager.highestUsedAudioRecordingNumber[util::to_underlying(AudioRecordingFolder::CLIPS)];
}

/// After a failed conversion took new recordings' numbers (up to recordingNumber): gives them back, as the sample
/// recorder does when it aborts, so no number is skipped. highestBefore is the counter before the first was taken.
PLACE_SDRAM_TEXT void giveBackRecordingNumbers(int32_t highestBefore, int32_t recordingNumber) {
	int32_t& highest = highestRecordingNumber();
	if (recordingNumber >= 0 && highest == recordingNumber) {
		highest = highestBefore;
	}
}

PLACE_SDRAM_TEXT Error renameError(FRESULT result) {
	// A folder that must grow for the new name, on a full card
	return (result == FR_DENIED) ? Error::SD_CARD_FULL : fresultToDelugeErrorCode(result);
}

/// Puts the file at newPath in place of the one at path, under its name: renames the original to backupPath, newPath
/// to path, and deletes the backup, setting backupDeleted if it's gone (if not, the original is left as the backup,
/// which loses nothing). On an error, the original is back at path and newPath is deleted; if even putting the
/// original back fails, the original stays at backupPath and newPath is kept, so neither is lost.
PLACE_SDRAM_TEXT Error replaceFile(char const* path, char const* newPath, char const* backupPath, bool& backupDeleted) {
	backupDeleted = false;
	FRESULT result = f_rename(path, backupPath);
	if (result != FR_OK) {
		f_unlink(newPath);
		return renameError(result);
	}
	result = f_rename(newPath, path);
	if (result != FR_OK) {
		if (f_rename(backupPath, path) == FR_OK) {
			f_unlink(newPath);
		}
		return renameError(result);
	}
	backupDeleted = (f_unlink(backupPath) == FR_OK);
	return Error::NONE;
}

/// Takes a Sample loaded for a file that's gone back out of memory
PLACE_SDRAM_TEXT void discard(Sample& sample) {
	sample.removeReason("E475");
	if (sample.numReasonsToBeLoaded == 0) {
		audioFileManager.deleteUnusedAudioFileFromMemoryIndexUnknown(sample);
	}
	else {
		sample.markAsUnloadable(); // Freed once unused, but never read from the card again
	}
}

/// After the mono file replaced the original on the card: in audioFileManager's list, which is sorted and searched by
/// path, the old Sample leaves the original's path for the backup's, then the new Sample takes the original's path.
/// If the backup was deleted, the old Sample's file is gone, so it's never read again; it's freed once its holders let
/// go of it. If not, it stays loadable, from the backup.
PLACE_SDRAM_TEXT void takeOriginalsPlace(Sample& source, Sample& converted, String& backupPath, bool backupDeleted) {
	String filePath;
	filePath.set(&source.filePath); // Shares the memory, so it can't fail
	String alternatePath;
	alternatePath.set(&source.loadedFromAlternatePath);

	AudioFileVector& audioFiles = audioFileManager.audioFiles;
	int32_t i = audioFiles.searchForExactObject(&source);
	if (i >= 0) {
		audioFiles.renameMember(i, &backupPath);
	}
	else {
		source.filePath.set(&backupPath);
	}
	source.loadedFromAlternatePath.clear();
	if (backupDeleted) {
		source.markAsUnloadable();
	}

	i = audioFiles.searchForExactObject(&converted);
	if (i >= 0) {
		audioFiles.renameMember(i, &filePath);
	}
	else {
		converted.filePath.set(&filePath);
	}
	converted.loadedFromAlternatePath.set(&alternatePath);
}

/// One conversion: the source, how it's mixed, where the mono file goes, and what it tells the caller as it goes
class Conversion {
public:
	PLACE_SDRAM_TEXT Conversion(Sample& source, MonoMode mode, Target target, ProgressCallback onProgress,
	                            RedrawCallback onRedraw)
	    : source_(source), mode_(mode), target_(target),
	      progress_(onProgress, static_cast<uint64_t>(source.lengthInSamples) * ((mode == MonoMode::AUTO) ? 2 : 1)),
	      onRedraw_(onRedraw) {}

	/// Converts: see convert()
	PLACE_SDRAM_TEXT Error run(Outcome& outcome) {
		// Everything that can refuse without reading the source comes first: AUTO's analysis reads all of it
		Error error = (target_ == Target::REPLACE_ORIGINAL) ? prepareReplace() : prepareNewFile();
		if (error == Error::NONE) {
			error = checkRoom();
		}
		if (error == Error::NONE && mode_ == MonoMode::AUTO) {
			error = analyseForAuto();
		}
		if (error == Error::NONE) {
			outcome.startedWriting = true;
			error = (target_ == Target::REPLACE_ORIGINAL) ? replaceOriginal(outcome.converted)
			                                              : writeNewFile(outcome.converted);
		}
		if (error != Error::NONE) {
			giveBackRecordingNumbers(highestRecordingBefore_, recordingNumber_);
			return error;
		}
		outcome.modeUsed = mode_;
		return Error::NONE;
	}

private:
	/// Picks where New file writes: a new recording for an unsaved recording, else next to the source
	PLACE_SDRAM_TEXT Error prepareNewFile() {
		if (source_.tempFilePathForRecording.isEmpty()) {
			Error error = pickMonoPath(source_.filePath.get(), filePath_);
			if (error == Error::NONE) {
				writePath_.set(&filePath_);
			}
			return error;
		}
		highestRecordingBefore_ = highestRecordingNumber();
		return chooseRecordingPaths(source_, filePath_, writePath_, recordingNumber_);
	}

	/// The checks Replace file makes before anything is written, and its paths: the mono file's, which is New file's,
	/// and the backup's
	PLACE_SDRAM_TEXT Error prepareReplace() {
		original_.set(&fileReadFrom(source_));
		// The menus ask before Overwrite?; checked again here, as for every other refusal
		if (Error error = refusesToReplace(source_); error != Error::NONE) {
			return error;
		}
		// The other one would go on reading the original's clusters, which the mono file takes over. Not repointed.
		if (isLoadedTwice(original_.get(), source_)) {
			return Error::FILE_LOADED_TWICE;
		}
		// The mono file is written under the name New file would give it, so if anything stops the swap, it's left
		// as a normal conversion; the original waits under a name saying what it is
		Error error = pickMonoPath(original_.get(), filePath_);
		if (error != Error::NONE) {
			return error;
		}
		writePath_.set(&filePath_);
		error = checkNotReadOnly(original_.get());
		if (error != Error::NONE) {
			return error;
		}
		return pickPath(mono_wav::pickBackupFilePath, original_.get(), backupPath_);
	}

	/// Whether the mono file can be loaded once written, and the card has room for it
	PLACE_SDRAM_TEXT Error checkRoom() const {
		uint64_t size = fileSize(outputFormat());
		if (size > static_cast<uint64_t>(kMaxFileSize)) {
			return Error::FILE_TOO_BIG; // An 8-bit source makes a 24-bit file
		}
		return cardHasRoomFor(size) ? Error::NONE : Error::SD_CARD_FULL;
	}

	/// Lets the audio and the timers run, as loading a song does, and the caller redraw what it shows (the loading
	/// animation)
	PLACE_SDRAM_TEXT void yieldToAudio() {
		AudioEngine::routineWithClusterLoading();
		uiTimerManager.routine();
		if (onRedraw_ != nullptr) {
			onRedraw_();
		}
		PIC::flush();
	}

	PLACE_SDRAM_TEXT Error analyseForAuto() {
		FrameReader reader(source_);
		Error error = reader.start();
		if (error != Error::NONE) {
			return error;
		}

		uint64_t sumLeft = 0;
		uint64_t sumRight = 0;
		mono_wav::forEachFrame(
		    source_.lengthInSamples, progress_,
		    [&] {
			    int32_t left;
			    int32_t right;
			    error = reader.read(left, right);
			    if (error != Error::NONE) {
				    return false;
			    }
			    sumLeft += absValue(left);
			    sumRight += absValue(right);
			    return true;
		    },
		    [this] { yieldToAudio(); });
		if (error != Error::NONE) {
			return error;
		}

		mode_ = mono_wav::resolveAutoMode(sumLeft, sumRight);
		return Error::NONE;
	}

	[[nodiscard]] PLACE_SDRAM_TEXT mono_wav::Format outputFormat() const {
		mono_wav::Format format{
		    .sampleRate = source_.sampleRate,
		    .byteDepth = static_cast<uint8_t>(mono_wav::outputByteDepth(source_.byteDepth)),
		    .numFrames = static_cast<uint32_t>(source_.lengthInSamples),
		};
		if (source_.fileLoopStartSamples || source_.fileLoopEndSamples) {
			format.hasLoop = true;
			format.loopStart = source_.fileLoopStartSamples;
			format.loopEnd = source_.fileLoopEndSamples;
		}
		format.midiNote = source_.midiNoteFromFile; // Below 0 if the file has none
		return format;
	}

	/// The length of the file written in this format
	PLACE_SDRAM_TEXT static uint64_t fileSize(mono_wav::Format const& format) {
		uint8_t header[mono_wav::kMaxHeaderSize];
		return mono_wav::writeHeader(header, format) + static_cast<uint64_t>(format.numFrames) * format.byteDepth
		       + mono_wav::dataPaddingBytes(format);
	}

	/// Writes the header, then the mono frames, through a buffer into the open file
	PLACE_SDRAM_TEXT Error writeFrames(FatFS::File& file, FrameReader& reader, mono_wav::Format const& format,
	                                   std::span<uint8_t const> header) {
		BufferedWriter writer(file);
		if (!writer.allocated()) {
			return Error::INSUFFICIENT_RAM;
		}

		memcpy(writer.reserve(header.size()), header.data(), header.size()); // Can't fail: the buffer is empty

		Error error = Error::NONE;
		int32_t byteDepth = format.byteDepth;
		mono_wav::forEachFrame(
		    format.numFrames, progress_,
		    [&] {
			    int32_t left;
			    int32_t right;
			    error = reader.read(left, right);
			    if (error != Error::NONE) {
				    return false;
			    }
			    uint8_t* out = writer.reserve(byteDepth);
			    if (out == nullptr) {
				    error = writer.error();
				    return false;
			    }
			    mono_wav::writeSample(out, mono_wav::downmix(left, right, mode_), byteDepth);
			    return true;
		    },
		    [this] { yieldToAudio(); });
		if (error != Error::NONE) {
			return error;
		}

		if (mono_wav::dataPaddingBytes(format)) {
			uint8_t* out = writer.reserve(1);
			if (out == nullptr) {
				return writer.error();
			}
			*out = 0;
		}
		return writer.flush();
	}

	/// Writes the mono file at writePath_ (checkRoom() having passed). On success, filePointer locates it. On an
	/// error, deletes what it wrote.
	PLACE_SDRAM_TEXT Error writeMonoFile(bool mayOverwrite, FilePointer& filePointer) {
		char const* path = writePath_.get();
		mono_wav::Format format = outputFormat();
		uint8_t header[mono_wav::kMaxHeaderSize];
		size_t headerSize = mono_wav::writeHeader(header, format);

		FrameReader reader(source_);
		Error error = reader.start();
		if (error != Error::NONE) {
			return error;
		}

		auto created = StorageManager::createFile(path, mayOverwrite);
		if (!created) {
			return created.error();
		}
		// A reference, not a copy: the File left in `created` would close its stale FIL when it goes, after ours,
		// and write the directory entry back as it was when created (no clusters, length 0)
		FatFS::File& file = created.value();

		error = writeFrames(file, reader, format, {header, headerSize});

		filePointer.sclust = file.inner().obj.sclust;
		filePointer.objsize = file.inner().obj.objsize;
		auto closed = file.close();
		if (!closed) {
			// The FIL is still open: the File would close it again when it goes, after the file is deleted below,
			// writing the deleted entry back
			file.inner().obj.fs = nullptr;
			if (error == Error::NONE) {
				error = Error::SD_CARD;
			}
		}
		if (error == Error::NONE && filePointer.objsize != fileSize(format)) {
			error = Error::SD_CARD;
		}
		if (error != Error::NONE) {
			f_unlink(path);
		}
		return error;
	}

	/// Writes the mono file at writePath_ and loads a Sample for it, named filePath_, which then holds the caller's
	/// reason. On an error, no file is left.
	PLACE_SDRAM_TEXT Error writeAndLoad(bool mayOverwrite, Sample*& newSample) {
		FilePointer filePointer{};
		Error error = writeMonoFile(mayOverwrite, filePointer);
		if (error != Error::NONE) {
			return error;
		}

		newSample = static_cast<Sample*>(
		    audioFileManager.getAudioFileFromFilename(filePath_, true, &error, &filePointer, AudioFileType::SAMPLE));
		if (newSample == nullptr) {
			f_unlink(writePath_.get()); // Written, but couldn't be loaded
			return (error == Error::NONE) ? Error::UNSPECIFIED : error;
		}

		newSample->addReason(); // The caller's. Nothing could steal it since it was loaded.
		return Error::NONE;
	}

	PLACE_SDRAM_TEXT Error writeNewFile(Sample*& converted) {
		bool recording = recordingNumber_ >= 0;
		Error error = writeAndLoad(recording, converted); // A recording's temp file may be there from before
		if (error == Error::NONE && recording) {
			converted->tempFilePathForRecording.set(&writePath_);
		}
		return error;
	}

	PLACE_SDRAM_TEXT Error replaceOriginal(Sample*& converted) {
		Sample* newSample = nullptr;
		Error error = writeAndLoad(false, newSample);
		if (error != Error::NONE) {
			return error;
		}
		bool backupDeleted = false;
		error = replaceFile(original_.get(), filePath_.get(), backupPath_.get(), backupDeleted);
		if (error != Error::NONE) {
			discard(*newSample);
			return error;
		}

		takeOriginalsPlace(source_, *newSample, backupPath_, backupDeleted);
		converted = newSample;
		return Error::NONE;
	}

	Sample& source_;
	MonoMode mode_;
	Target target_;
	Progress progress_;
	RedrawCallback onRedraw_;
	/// The name the new Sample gets
	String filePath_;
	/// Where the mono file is written: filePath_, or for a new recording its temp path
	String writePath_;
	/// Replace file: the file the source was read from, and the name it waits under while the mono file takes its name
	String original_;
	String backupPath_;
	/// A new recording: the recording number it took (-1 if none), and the counter before it took any
	int32_t recordingNumber_ = -1;
	int32_t highestRecordingBefore_ = 0;
};

} // namespace

PLACE_SDRAM_TEXT bool isConvertible(Sample const* sample) {
	return sample != nullptr && sample->numChannels == 2 && !sample->unloadable && sample->byteDepth >= 1
	       && sample->byteDepth <= 4 && sample->lengthInSamples > 0
	       && sample->audioDataLengthBytes != Sample::kLengthUnknown;
}

PLACE_SDRAM_TEXT bool canReplaceOriginal(Sample const& sample) {
	return sample.tempFilePathForRecording.isEmpty();
}

PLACE_SDRAM_TEXT Error convert(Sample& source, MonoMode mode, Target target, Outcome& outcome,
                               ProgressCallback onProgress, RedrawCallback onRedraw) {
	outcome = Outcome{.modeUsed = mode};
	if (!isConvertible(&source) || AudioEngine::isSampleBeingRecorded(&source)
	    || (target == Target::REPLACE_ORIGINAL && !canReplaceOriginal(source))) {
		return Error::BUG;
	}

	source.addReason(); // So it stays while we yield
	Error error = Conversion(source, mode, target, onProgress, onRedraw).run(outcome);
	source.removeReason("E472");
	return error;
}

} // namespace deluge::mono_converter
