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
#include "drivers/pic/pic.h"
#include "gui/ui_timer_manager.h"
#include "memory/general_memory_allocator.h"
#include "model/sample/sample.h"
#include "model/song/song.h"
#include "processing/engines/audio_engine.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/cluster/cluster.h"
#include "storage/storage_manager.h"
#include <cstring>
#include <span>

extern "C" {
#include "fatfs/ff.h"
}

namespace MonoConverter {

namespace {

/// Bytes the output is written in
constexpr size_t kWriteBufferSize = 32768;

using MonoWav::Progress;

/// Lets the audio and the timers run, as loading a song does, and the caller redraw what it shows (the loading
/// animation)
void yieldToAudio(RedrawCallback onRedraw) {
	AudioEngine::routineWithClusterLoading();
	uiTimerManager.routine();
	if (onRedraw != nullptr) {
		onRedraw();
	}
	PIC::flush();
}

uint32_t absValue(int32_t value) {
	return (value < 0) ? 0u - static_cast<uint32_t>(value) : static_cast<uint32_t>(value);
}

/// Reads a stereo Sample's frames, in order, from its clusters, which the cluster loader has already converted to
/// native PCM. Holds a reason on the cluster it reads and the one after, so the cluster loader has copied the next
/// cluster's first bytes to the end of this one and a frame straddling the boundary can be read in one go. Gives
/// back its reasons when destroyed.
class FrameReader {
public:
	explicit FrameReader(Sample& sample)
	    : sample_(sample), byteDepth_(sample.byteDepth), frameBytes_(sample.byteDepth * 2),
	      clusterIndex_(sample.audioDataStartPosBytes >> Cluster::size_magnitude),
	      posInCluster_(sample.audioDataStartPosBytes & (Cluster::size - 1)),
	      endClusterIndex_(sample.getFirstClusterIndexWithNoAudioData()) {}

	~FrameReader() {
		release(current_);
		release(next_);
	}

	FrameReader(FrameReader const&) = delete;
	FrameReader& operator=(FrameReader const&) = delete;

	Error start() {
		Error error = load(clusterIndex_, current_);
		if (error != Error::NONE) {
			return error;
		}
		return loadNext();
	}

	Error read(int32_t& left, int32_t& right) {
		if (posInCluster_ >= Cluster::size) {
			Error error = advance();
			if (error != Error::NONE) {
				return error;
			}
		}
		auto const* frame = reinterpret_cast<uint8_t const*>(&current_->data[posInCluster_]);
		left = MonoWav::readSample(frame, byteDepth_);
		right = MonoWav::readSample(frame + byteDepth_, byteDepth_);
		posInCluster_ += frameBytes_;
		return Error::NONE;
	}

private:
	Error load(int32_t index, Cluster*& cluster) {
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

	Error loadNext() {
		if (clusterIndex_ + 1 >= endClusterIndex_) {
			return Error::NONE; // No frame straddles the end of the last cluster
		}
		return load(clusterIndex_ + 1, next_);
	}

	Error advance() {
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

	static void release(Cluster*& cluster) {
		if (cluster != nullptr) {
			audioFileManager.removeReasonFromCluster(*cluster, "MON1");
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
	explicit BufferedWriter(FatFS::File& file) : file_(file) {
		buffer_ = static_cast<uint8_t*>(GeneralMemoryAllocator::get().allocLowSpeed(kWriteBufferSize));
	}

	~BufferedWriter() {
		if (buffer_ != nullptr) {
			delugeDealloc(buffer_);
		}
	}

	BufferedWriter(BufferedWriter const&) = delete;
	BufferedWriter& operator=(BufferedWriter const&) = delete;

	[[nodiscard]] bool allocated() const { return buffer_ != nullptr; }

	/// Room for numBytes (at most kMaxHeaderSize) at the end of the buffer, writing the buffer out first if needed.
	/// nullptr if that write failed.
	uint8_t* reserve(size_t numBytes) {
		if (used_ + numBytes > kWriteBufferSize && flush() != Error::NONE) {
			return nullptr;
		}
		uint8_t* pos = &buffer_[used_];
		used_ += numBytes;
		return pos;
	}

	Error flush() {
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

Error analyseForAuto(Sample& source, MonoMode& mode, Progress& progress, RedrawCallback onRedraw) {
	FrameReader reader(source);
	Error error = reader.start();
	if (error != Error::NONE) {
		return error;
	}

	uint64_t sumLeft = 0;
	uint64_t sumRight = 0;
	MonoWav::forEachFrame(
	    source.lengthInSamples, progress,
	    [&](uint32_t) {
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
	    [onRedraw] { yieldToAudio(onRedraw); });
	if (error != Error::NONE) {
		return error;
	}

	mode = MonoWav::resolveAutoMode(sumLeft, sumRight);
	return Error::NONE;
}

MonoWav::Format outputFormat(Sample const& source) {
	MonoWav::Format format{
	    .sampleRate = source.sampleRate,
	    .byteDepth = static_cast<uint8_t>(MonoWav::outputByteDepth(source.byteDepth)),
	    .numFrames = static_cast<uint32_t>(source.lengthInSamples),
	};
	if (source.fileLoopStartSamples || source.fileLoopEndSamples) {
		format.hasLoop = true;
		format.loopStart = source.fileLoopStartSamples;
		format.loopEnd = source.fileLoopEndSamples;
	}
	format.midiNote = source.midiNoteFromFile; // Below 0 if the file has none
	return format;
}

/// Whether a file at this path exists on the card or as an AudioFile in memory
bool isPathTaken(char const* path) {
	bool foundExact = false;
	audioFileManager.audioFiles.search(path, GREATER_OR_EQUAL, &foundExact);
	return foundExact || StorageManager::fileExists(path);
}

/// Where the new file goes. Sets recordingNumber once it has taken a new recording's number, else leaves it.
Error choosePaths(Sample& source, String& filePath, String& tempFilePath, int32_t& recordingNumber,
                  bool& isUnsavedRecording) {
	isUnsavedRecording = !source.tempFilePathForRecording.isEmpty();

	if (isUnsavedRecording) {
		char channelName[64];
		if (!MonoWav::makeRecordingChannelName(channelName, sizeof(channelName), source.filePath.get())) {
			strcpy(channelName, "MONO");
		}
		uint32_t number = 0;
		Error error = audioFileManager.getUnusedAudioRecordingFilePath(
		    filePath, &tempFilePath, AudioRecordingFolder::CLIPS, &number, channelName, &currentSong->name);
		if (error != Error::NONE) {
			return error;
		}
		recordingNumber = static_cast<int32_t>(number);
		bool foundExact = false;
		audioFileManager.audioFiles.search(filePath.get(), GREATER_OR_EQUAL, &foundExact);
		return foundExact ? Error::FILE_ALREADY_EXISTS : Error::NONE;
	}

	Error error = StorageManager::initSD();
	if (error != Error::NONE) {
		return error;
	}
	char path[256];
	switch (MonoWav::pickMonoFilePath(path, sizeof(path), source.filePath.get(), isPathTaken)) {
	case MonoWav::PickResult::PICKED:
		return filePath.set(path);
	case MonoWav::PickResult::TOO_LONG:
		return Error::POS_PAST_STRING;
	case MonoWav::PickResult::ALL_TAKEN:
		break;
	}
	return Error::FILE_ALREADY_EXISTS;
}

/// Whether the card has room for numBytes more, as far as FatFS knows
bool cardHasRoomFor(uint64_t numBytes) {
	uint32_t freeClusters = fileSystem.free_clst;
	if (freeClusters > fileSystem.n_fatent - 2) {
		return true; // Not known
	}
	uint64_t clusterBytes = static_cast<uint64_t>(fileSystem.csize) * 512;
	return (numBytes + clusterBytes - 1) / clusterBytes <= freeClusters;
}

/// Writes the header, then the mono frames, through a buffer into the open file
Error writeFrames(FatFS::File& file, FrameReader& reader, MonoMode mode, MonoWav::Format const& format,
                  std::span<uint8_t const> header, Progress& progress, RedrawCallback onRedraw) {
	BufferedWriter writer(file);
	if (!writer.allocated()) {
		return Error::INSUFFICIENT_RAM;
	}

	memcpy(writer.reserve(header.size()), header.data(), header.size()); // Can't fail: the buffer is empty

	Error error = Error::NONE;
	int32_t byteDepth = format.byteDepth;
	MonoWav::forEachFrame(
	    format.numFrames, progress,
	    [&](uint32_t) {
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
		    MonoWav::writeSample(out, MonoWav::downmix(left, right, mode), byteDepth);
		    return true;
	    },
	    [onRedraw] { yieldToAudio(onRedraw); });
	if (error != Error::NONE) {
		return error;
	}

	if (MonoWav::dataPaddingBytes(format)) {
		uint8_t* out = writer.reserve(1);
		if (out == nullptr) {
			return writer.error();
		}
		*out = 0;
	}
	return writer.flush();
}

/// Writes the mono file at path. On success, filePointer locates it. On an error, deletes what it wrote.
Error writeMonoFile(Sample& source, MonoMode mode, char const* path, bool mayOverwrite, Progress& progress,
                    RedrawCallback onRedraw, FilePointer& filePointer) {
	MonoWav::Format format = outputFormat(source);
	uint8_t header[MonoWav::kMaxHeaderSize];
	size_t headerSize = MonoWav::writeHeader(header, format);
	uint64_t fileSize =
	    headerSize + static_cast<uint64_t>(format.numFrames) * format.byteDepth + MonoWav::dataPaddingBytes(format);
	if (!cardHasRoomFor(fileSize)) {
		return Error::SD_CARD_FULL;
	}

	FrameReader reader(source);
	Error error = reader.start();
	if (error != Error::NONE) {
		return error;
	}

	auto created = StorageManager::createFile(path, mayOverwrite);
	if (!created) {
		return created.error();
	}
	// A reference, not a copy: the File left in `created` would close its stale FIL when it goes, after ours, and
	// write the directory entry back as it was when created (no clusters, length 0)
	FatFS::File& file = created.value();

	error = writeFrames(file, reader, mode, format, {header, headerSize}, progress, onRedraw);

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

/// Writes the mono file and loads a Sample for it, which then holds the caller's reason. On an error, no file is left.
Error writeAndLoad(Sample& source, MonoMode mode, String& filePath, String& tempFilePath, bool isUnsavedRecording,
                   Progress& progress, RedrawCallback onRedraw, Sample*& newSample) {
	char const* writePath = isUnsavedRecording ? tempFilePath.get() : filePath.get();
	FilePointer filePointer{};
	Error error = writeMonoFile(source, mode, writePath, isUnsavedRecording, progress, onRedraw, filePointer);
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
	if (isUnsavedRecording) {
		newSample->tempFilePathForRecording.set(&tempFilePath);
	}
	return Error::NONE;
}

/// After a failed conversion took a new recording's number: gives it back, as the sample recorder does when it
/// aborts, so the next recording can have it
void giveBackRecordingNumber(int32_t recordingNumber) {
	auto& highest = audioFileManager.highestUsedAudioRecordingNumber[util::to_underlying(AudioRecordingFolder::CLIPS)];
	if (recordingNumber >= 0 && highest == recordingNumber) {
		highest--;
	}
}

Error convertHeld(Sample& source, MonoMode mode, Result& result, ProgressCallback onProgress, RedrawCallback onRedraw) {
	uint32_t numFrames = source.lengthInSamples;
	Progress progress(onProgress, static_cast<uint64_t>(numFrames) * ((mode == MonoMode::AUTO) ? 2 : 1));

	if (mode == MonoMode::AUTO) {
		Error error = analyseForAuto(source, mode, progress, onRedraw);
		if (error != Error::NONE) {
			return error;
		}
	}

	String filePath;
	String tempFilePath;
	int32_t recordingNumber = -1;
	bool isUnsavedRecording = false;
	Sample* newSample = nullptr;
	Error error = choosePaths(source, filePath, tempFilePath, recordingNumber, isUnsavedRecording);
	if (error == Error::NONE) {
		error = writeAndLoad(source, mode, filePath, tempFilePath, isUnsavedRecording, progress, onRedraw, newSample);
	}
	if (error != Error::NONE) {
		giveBackRecordingNumber(recordingNumber);
		return error;
	}

	result.sample = newSample;
	result.mode = mode;
	return Error::NONE;
}

} // namespace

bool isConvertible(Sample const* sample) {
	return sample != nullptr && sample->numChannels == 2 && !sample->unloadable && sample->byteDepth >= 1
	       && sample->byteDepth <= 4 && sample->lengthInSamples > 0
	       && sample->audioDataLengthBytes != Sample::kLengthUnknown;
}

Error convert(Sample& source, MonoMode mode, Result& result, ProgressCallback onProgress, RedrawCallback onRedraw) {
	result = Result{};
	if (!isConvertible(&source) || AudioEngine::isSampleBeingRecorded(&source)) {
		return Error::BUG;
	}

	source.addReason(); // So it stays while we yield
	Error error = convertHeld(source, mode, result, onProgress, onRedraw);
	source.removeReason("MON2");
	return error;
}

} // namespace MonoConverter
