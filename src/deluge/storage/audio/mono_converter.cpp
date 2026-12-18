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

/// Bytes the output is written in, at most. The audio engine waits while a write runs: in delugemu, 32 KB writes kept
/// it from rendering about a quarter of a 16-bit conversion's time, 16 KB ones about 2%.
constexpr size_t kWriteBufferSize = 16384;
/// The card's sector: the writes are made of whole ones
constexpr size_t kSectorSize = 512;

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

	/// Room for numBytes (at most kMaxHeaderSize) at the end of the buffer, writing the buffer's whole sectors out
	/// first if needed. nullptr if that write failed.
	PLACE_SDRAM_TEXT uint8_t* reserve(size_t numBytes) {
		if (used_ + numBytes > kWriteBufferSize && write(used_ & ~(kSectorSize - 1)) != Error::NONE) {
			return nullptr;
		}
		uint8_t* pos = &buffer_[used_];
		used_ += numBytes;
		return pos;
	}

	/// Writes out what's left
	PLACE_SDRAM_TEXT Error flush() { return write(used_); }

	[[nodiscard]] Error error() const { return error_; }

private:
	/// Writes the buffer's first numBytes, and moves the rest to its start. Every write but the last is of whole
	/// sectors (a 24-bit file's frames don't divide the buffer), so FatFS writes the card's sectors without reading
	/// them first.
	PLACE_SDRAM_TEXT Error write(size_t numBytes) {
		if (error_ != Error::NONE || numBytes == 0) {
			return error_;
		}
		auto written = file_.write({reinterpret_cast<std::byte*>(buffer_), numBytes});
		if (!written) {
			error_ = Error::SD_CARD;
		}
		else if (written.value() != numBytes) {
			error_ = Error::SD_CARD_FULL;
		}
		used_ -= numBytes;
		memmove(buffer_, &buffer_[numBytes], used_);
		return error_;
	}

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

PLACE_SDRAM_TEXT Error pathPicked(mono_wav::PickResult picked, String& path, char const* picks) {
	switch (picked) {
	case mono_wav::PickResult::PICKED:
		return path.set(picks);
	case mono_wav::PickResult::TOO_LONG:
		return Error::POS_PAST_STRING;
	case mono_wav::PickResult::ALL_TAKEN:
		break;
	}
	return Error::FILE_ALREADY_EXISTS;
}

/// A new recording's paths for the mono copy of an unsaved recording. Sets recordingNumber once it has taken a
/// recording's number.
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

/// After a failed conversion took a new recording's number: gives it back, as the sample recorder does when it
/// aborts, so the next recording can have it
PLACE_SDRAM_TEXT void giveBackRecordingNumber(int32_t recordingNumber) {
	auto& highest = audioFileManager.highestUsedAudioRecordingNumber[util::to_underlying(AudioRecordingFolder::CLIPS)];
	if (recordingNumber >= 0 && highest == recordingNumber) {
		highest--;
	}
}

PLACE_SDRAM_TEXT Error renameError(FRESULT result) {
	// A folder that must grow for the new name, on a full card
	return (result == FR_DENIED) ? Error::SD_CARD_FULL : fresultToDelugeErrorCode(result);
}

/// Puts the file at newPath in place of the one at path, under its name: renames the original to backupPath, newPath
/// to path, and deletes the backup. On an error, the original is back at path (or, if even that fails, still at
/// backupPath) and newPath is deleted.
PLACE_SDRAM_TEXT Error replaceFile(char const* path, char const* newPath, char const* backupPath) {
	FRESULT result = f_rename(path, backupPath);
	if (result != FR_OK) {
		f_unlink(newPath);
		return renameError(result);
	}
	result = f_rename(newPath, path);
	if (result != FR_OK) {
		f_rename(backupPath, path);
		f_unlink(newPath);
		return renameError(result);
	}
	f_unlink(backupPath); // Done anyway: if this fails, the original is left as the backup, which loses nothing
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
/// The old Sample's file is gone, so it's never read again; it's freed once its holders let go of it.
PLACE_SDRAM_TEXT void takeOriginalsPlace(Sample& source, Sample& converted, String& backupPath) {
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
	source.markAsUnloadable();

	i = audioFiles.searchForExactObject(&converted);
	if (i >= 0) {
		audioFiles.renameMember(i, &filePath);
	}
	else {
		converted.filePath.set(&filePath);
	}
	converted.loadedFromAlternatePath.set(&alternatePath);
}

/// One conversion: the source, how it's mixed, and what it tells the caller as it goes
class Conversion {
public:
	PLACE_SDRAM_TEXT Conversion(Sample& source, MonoMode mode, ProgressCallback onProgress, RedrawCallback onRedraw)
	    : source_(source), mode_(mode),
	      progress_(onProgress, static_cast<uint64_t>(source.lengthInSamples) * ((mode == MonoMode::AUTO) ? 2 : 1)),
	      onRedraw_(onRedraw) {}

	PLACE_SDRAM_TEXT Error run(Target target, Sample*& converted) {
		if (mode_ == MonoMode::AUTO) {
			Error error = analyseForAuto();
			if (error != Error::NONE) {
				return error;
			}
		}
		return (target == Target::REPLACE_ORIGINAL) ? replaceOriginal(converted) : writeNewFile(converted);
	}

private:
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

	/// Writes the mono file at path. On success, filePointer locates it. On an error, deletes what it wrote.
	PLACE_SDRAM_TEXT Error writeMonoFile(char const* path, bool mayOverwrite, FilePointer& filePointer) {
		mono_wav::Format format = outputFormat();
		uint8_t header[mono_wav::kMaxHeaderSize];
		size_t headerSize = mono_wav::writeHeader(header, format);
		uint64_t fileSize = headerSize + static_cast<uint64_t>(format.numFrames) * format.byteDepth
		                    + mono_wav::dataPaddingBytes(format);
		if (fileSize > static_cast<uint64_t>(kMaxFileSize)) {
			return Error::FILE_TOO_BIG; // It couldn't be loaded (an 8-bit source makes a 24-bit file)
		}
		if (!cardHasRoomFor(fileSize)) {
			return Error::SD_CARD_FULL;
		}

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
		if (error == Error::NONE && !closed) {
			error = Error::SD_CARD;
		}
		if (error == Error::NONE && filePointer.objsize != fileSize) {
			error = Error::SD_CARD;
		}
		if (error != Error::NONE) {
			f_unlink(path);
		}
		return error;
	}

	/// Writes the mono file at writePath and loads a Sample for it, named filePath, which then holds the caller's
	/// reason. On an error, no file is left.
	PLACE_SDRAM_TEXT Error writeAndLoad(String& filePath, char const* writePath, bool mayOverwrite,
	                                    Sample*& newSample) {
		FilePointer filePointer{};
		Error error = writeMonoFile(writePath, mayOverwrite, filePointer);
		if (error != Error::NONE) {
			return error;
		}

		newSample = static_cast<Sample*>(
		    audioFileManager.getAudioFileFromFilename(filePath, true, &error, &filePointer, AudioFileType::SAMPLE));
		if (newSample == nullptr) {
			f_unlink(writePath); // Written, but couldn't be loaded
			return (error == Error::NONE) ? Error::UNSPECIFIED : error;
		}

		newSample->addReason(); // The caller's. Nothing could steal it since it was loaded.
		return Error::NONE;
	}

	PLACE_SDRAM_TEXT Error writeNewFile(Sample*& converted) {
		String filePath;
		if (!source_.tempFilePathForRecording.isEmpty()) {
			String tempFilePath;
			int32_t recordingNumber = -1;
			Error error = chooseRecordingPaths(source_, filePath, tempFilePath, recordingNumber);
			if (error == Error::NONE) {
				error = writeAndLoad(filePath, tempFilePath.get(), true, converted);
			}
			if (error != Error::NONE) {
				giveBackRecordingNumber(recordingNumber);
				return error;
			}
			converted->tempFilePathForRecording.set(&tempFilePath);
			return Error::NONE;
		}

		Error error = StorageManager::initSD();
		if (error != Error::NONE) {
			return error;
		}
		char path[256];
		error = pathPicked(mono_wav::pickMonoFilePath(path, sizeof(path), source_.filePath.get(), isPathTaken),
		                   filePath, path);
		if (error != Error::NONE) {
			return error;
		}
		return writeAndLoad(filePath, filePath.get(), false, converted);
	}

	PLACE_SDRAM_TEXT Error replaceOriginal(Sample*& converted) {
		// What the Sample was read from: for a song saved with its media collected, the copy in the song's folder
		String original;
		original.set(source_.loadedFromAlternatePath.isEmpty() ? &source_.filePath : &source_.loadedFromAlternatePath);

		Error error = StorageManager::initSD();
		if (error != Error::NONE) {
			return error;
		}
		// The mono file is written under the name New file would give it, so if anything stops the swap, it's left
		// as a normal conversion; the original waits under a name saying what it is
		char path[256];
		String newPath;
		error = pathPicked(mono_wav::pickMonoFilePath(path, sizeof(path), original.get(), isPathTaken), newPath, path);
		if (error != Error::NONE) {
			return error;
		}
		String backupPath;
		error =
		    pathPicked(mono_wav::pickBackupFilePath(path, sizeof(path), original.get(), isPathTaken), backupPath, path);
		if (error != Error::NONE) {
			return error;
		}

		Sample* newSample = nullptr;
		error = writeAndLoad(newPath, newPath.get(), false, newSample);
		if (error != Error::NONE) {
			return error;
		}
		error = replaceFile(original.get(), newPath.get(), backupPath.get());
		if (error != Error::NONE) {
			discard(*newSample);
			return error;
		}

		takeOriginalsPlace(source_, *newSample, backupPath);
		converted = newSample;
		return Error::NONE;
	}

	Sample& source_;
	MonoMode mode_;
	Progress progress_;
	RedrawCallback onRedraw_;
};

} // namespace

PLACE_SDRAM_TEXT bool isConvertible(Sample const* sample) {
	return sample != nullptr && sample->numChannels == 2 && !sample->unloadable && sample->byteDepth >= 1
	       && sample->byteDepth <= 4 && sample->lengthInSamples > 0
	       && sample->audioDataLengthBytes != Sample::kLengthUnknown;
}

PLACE_SDRAM_TEXT bool canReplaceOriginal(Sample const& sample) {
	return *sample.tempFilePathForRecording.get() == 0;
}

PLACE_SDRAM_TEXT Error convert(Sample& source, MonoMode mode, Target target, Sample*& converted,
                               ProgressCallback onProgress, RedrawCallback onRedraw) {
	converted = nullptr;
	if (!isConvertible(&source) || AudioEngine::isSampleBeingRecorded(&source)
	    || (target == Target::REPLACE_ORIGINAL && !canReplaceOriginal(source))) {
		return Error::BUG;
	}

	source.addReason(); // So it stays while we yield
	Error error = Conversion(source, mode, onProgress, onRedraw).run(target, converted);
	source.removeReason("E472");
	return error;
}

} // namespace deluge::mono_converter
