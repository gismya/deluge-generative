#include "CppUTest/TestHarness.h"
#include "storage/audio/mono_wav.h"
#include <cstring>
#include <string_view>

using namespace deluge;

TEST_GROUP(MonoWavAuto){};

TEST(MonoWavAuto, quietRightKeepsLeft) {
	// The recorder's rule: R below L/64 means R isn't there
	CHECK(MonoMode::LEFT == mono_wav::resolveAutoMode(6400, 99));
}

TEST(MonoWavAuto, quietLeftKeepsRight) {
	CHECK(MonoMode::RIGHT == mono_wav::resolveAutoMode(99, 6400));
}

TEST(MonoWavAuto, bothChannelsPresentMixes) {
	CHECK(MonoMode::MIX == mono_wav::resolveAutoMode(6400, 100));
	CHECK(MonoMode::MIX == mono_wav::resolveAutoMode(100, 6400));
	CHECK(MonoMode::MIX == mono_wav::resolveAutoMode(5000, 7000));
}

TEST(MonoWavAuto, silenceMixes) {
	CHECK(MonoMode::MIX == mono_wav::resolveAutoMode(0, 0));
}

TEST_GROUP(MonoWavDownmix){};

TEST(MonoWavDownmix, leftAndRightPickOneChannel) {
	CHECK_EQUAL(0x12345600, mono_wav::downmix(0x12345600, -0x200000, MonoMode::LEFT));
	CHECK_EQUAL(-0x200000, mono_wav::downmix(0x12345600, -0x200000, MonoMode::RIGHT));
}

TEST(MonoWavDownmix, mixAverages) {
	CHECK_EQUAL(0x30000000, mono_wav::downmix(0x40000000, 0x20000000, MonoMode::MIX));
	CHECK_EQUAL(0, mono_wav::downmix(0x40000000, -0x40000000, MonoMode::MIX));
}

TEST(MonoWavDownmix, mixOfFullScaleDoesNotWrap) {
	CHECK_EQUAL(INT32_MAX, mono_wav::downmix(INT32_MAX, INT32_MAX, MonoMode::MIX));
	CHECK_EQUAL(INT32_MIN, mono_wav::downmix(INT32_MIN, INT32_MIN, MonoMode::MIX));
	CHECK_EQUAL(-1, mono_wav::downmix(INT32_MAX, INT32_MIN, MonoMode::MIX));
}

TEST(MonoWavDownmix, mixRoundsDown) {
	CHECK_EQUAL(1, mono_wav::downmix(1, 2, MonoMode::MIX));
	CHECK_EQUAL(-1, mono_wav::downmix(1, -2, MonoMode::MIX));
}

TEST_GROUP(MonoWavSamples){};

TEST(MonoWavSamples, readsEachDepthLeftJustified) {
	uint8_t const bytes8[] = {0x80};
	uint8_t const bytes16[] = {0x34, 0x12};
	uint8_t const bytes16Negative[] = {0x00, 0x80};
	uint8_t const bytes24[] = {0x56, 0x34, 0x12};
	uint8_t const bytes32[] = {0x78, 0x56, 0x34, 0x12};
	CHECK_EQUAL(INT32_MIN, mono_wav::readSample(bytes8, 1));
	CHECK_EQUAL(0x12340000, mono_wav::readSample(bytes16, 2));
	CHECK_EQUAL(INT32_MIN, mono_wav::readSample(bytes16Negative, 2));
	CHECK_EQUAL(0x12345600, mono_wav::readSample(bytes24, 3));
	CHECK_EQUAL(0x12345678, mono_wav::readSample(bytes32, 4));
}

TEST(MonoWavSamples, writesTopBytesLittleEndian) {
	uint8_t out[4] = {0xEE, 0xEE, 0xEE, 0xEE};
	mono_wav::writeSample(out, 0x12345678, 2);
	BYTES_EQUAL(0x34, out[0]);
	BYTES_EQUAL(0x12, out[1]);
	BYTES_EQUAL(0xEE, out[2]);

	mono_wav::writeSample(out, (int32_t)0xFEDCBA98, 3);
	BYTES_EQUAL(0xBA, out[0]);
	BYTES_EQUAL(0xDC, out[1]);
	BYTES_EQUAL(0xFE, out[2]);
	BYTES_EQUAL(0xEE, out[3]);
}

TEST(MonoWavSamples, sixteenBitStaysSixteenEverythingElseBecomesTwentyFour) {
	CHECK_EQUAL(3, mono_wav::outputByteDepth(1));
	CHECK_EQUAL(2, mono_wav::outputByteDepth(2));
	CHECK_EQUAL(3, mono_wav::outputByteDepth(3));
	CHECK_EQUAL(3, mono_wav::outputByteDepth(4));
}

namespace {
struct Bytes {
	uint8_t data[200];
	size_t size = 0;
	Bytes& tag(char const* fourCC) {
		for (int i = 0; i < 4; i++) {
			data[size++] = fourCC[i];
		}
		return *this;
	}
	Bytes& u32(uint32_t v) {
		for (int i = 0; i < 4; i++) {
			data[size++] = v >> (8 * i);
		}
		return *this;
	}
	Bytes& u16(uint16_t v) {
		data[size++] = v;
		data[size++] = v >> 8;
		return *this;
	}
};

void checkBytes(Bytes const& expected, uint8_t const* actual, size_t actualSize) {
	CHECK_EQUAL(expected.size, actualSize);
	for (size_t i = 0; i < expected.size; i++) {
		if (expected.data[i] != actual[i]) {
			FAIL(StringFromFormat("byte %zu: expected 0x%02X, got 0x%02X", i, expected.data[i], actual[i])
			         .asCharString());
		}
	}
}
} // namespace

TEST_GROUP(MonoWavHeader){};

TEST(MonoWavHeader, plainSixteenBit) {
	mono_wav::Format format{.sampleRate = 44100, .byteDepth = 2, .numFrames = 3};
	uint8_t out[mono_wav::kMaxHeaderSize];
	size_t size = mono_wav::writeHeader(out, format);

	Bytes expected;
	expected.tag("RIFF").u32(42).tag("WAVE");
	expected.tag("fmt ").u32(16).u16(1).u16(1).u32(44100).u32(88200).u16(2).u16(16);
	expected.tag("data").u32(6);
	checkBytes(expected, out, size);
}

TEST(MonoWavHeader, oddLengthTwentyFourBitCountsThePadByte) {
	mono_wav::Format format{.sampleRate = 48000, .byteDepth = 3, .numFrames = 3};
	uint8_t out[mono_wav::kMaxHeaderSize];
	size_t size = mono_wav::writeHeader(out, format);

	Bytes expected;
	expected.tag("RIFF").u32(46).tag("WAVE");
	expected.tag("fmt ").u32(16).u16(1).u16(1).u32(48000).u32(144000).u16(3).u16(24);
	expected.tag("data").u32(9);
	checkBytes(expected, out, size);
	CHECK_EQUAL(1, mono_wav::dataPaddingBytes(format));
	CHECK_EQUAL(0, mono_wav::dataPaddingBytes({.sampleRate = 48000, .byteDepth = 3, .numFrames = 4}));
}

TEST(MonoWavHeader, loopAndMidiNoteGoInASmplChunk) {
	mono_wav::Format format{.sampleRate = 44100,
	                        .byteDepth = 3,
	                        .numFrames = 4000,
	                        .hasLoop = true,
	                        .loopStart = 100,
	                        .loopEnd = 2000,
	                        .midiNote = 60.5};
	uint8_t out[mono_wav::kMaxHeaderSize];
	size_t size = mono_wav::writeHeader(out, format);

	Bytes expected;
	expected.tag("RIFF").u32(112 - 8 + 12000).tag("WAVE");
	expected.tag("fmt ").u32(16).u16(1).u16(1).u32(44100).u32(132300).u16(3).u16(24);
	expected.tag("smpl").u32(60).u32(0).u32(0).u32(22676).u32(60).u32(0x80000000).u32(0).u32(0).u32(1).u32(0);
	expected.u32(0).u32(0).u32(100).u32(2000).u32(0).u32(0);
	expected.tag("data").u32(12000);
	checkBytes(expected, out, size);
	CHECK_EQUAL(112, size);
}

TEST(MonoWavHeader, midiNoteWithoutLoop) {
	mono_wav::Format format{.sampleRate = 44100, .byteDepth = 2, .numFrames = 2, .midiNote = 69};
	uint8_t out[mono_wav::kMaxHeaderSize];
	size_t size = mono_wav::writeHeader(out, format);

	Bytes expected;
	expected.tag("RIFF").u32(88 - 8 + 4).tag("WAVE");
	expected.tag("fmt ").u32(16).u16(1).u16(1).u32(44100).u32(88200).u16(2).u16(16);
	expected.tag("smpl").u32(36).u32(0).u32(0).u32(22676).u32(69).u32(0).u32(0).u32(0).u32(0).u32(0);
	expected.tag("data").u32(4);
	checkBytes(expected, out, size);
}

TEST(MonoWavHeader, loopWithoutMidiNote) {
	mono_wav::Format format{
	    .sampleRate = 44100, .byteDepth = 2, .numFrames = 2, .hasLoop = true, .loopStart = 0, .loopEnd = 1};
	uint8_t out[mono_wav::kMaxHeaderSize];
	size_t size = mono_wav::writeHeader(out, format);

	Bytes expected;
	expected.tag("RIFF").u32(112 - 8 + 4).tag("WAVE");
	expected.tag("fmt ").u32(16).u16(1).u16(1).u32(44100).u32(88200).u16(2).u16(16);
	expected.tag("smpl").u32(60).u32(0).u32(0).u32(22676).u32(0).u32(0).u32(0).u32(0).u32(1).u32(0);
	expected.u32(0).u32(0).u32(0).u32(1).u32(0).u32(0);
	expected.tag("data").u32(4);
	checkBytes(expected, out, size);
}

TEST_GROUP(MonoWavNames){};

TEST(MonoWavNames, firstTryIsNameMono) {
	char out[64];
	CHECK_TRUE(mono_wav::makeMonoFilePath(out, sizeof(out), "SAMPLES/DRUMS/Kick.wav", 1));
	STRCMP_EQUAL("SAMPLES/DRUMS/Kick_MONO.WAV", out);
}

TEST(MonoWavNames, laterTriesAreNumbered) {
	char out[64];
	CHECK_TRUE(mono_wav::makeMonoFilePath(out, sizeof(out), "SAMPLES/DRUMS/Kick.wav", 2));
	STRCMP_EQUAL("SAMPLES/DRUMS/Kick_MONO2.WAV", out);
	CHECK_TRUE(mono_wav::makeMonoFilePath(out, sizeof(out), "SAMPLES/DRUMS/Kick.wav", 13));
	STRCMP_EQUAL("SAMPLES/DRUMS/Kick_MONO13.WAV", out);
}

TEST(MonoWavNames, anyExtensionBecomesWav) {
	char out[64];
	CHECK_TRUE(mono_wav::makeMonoFilePath(out, sizeof(out), "SAMPLES/Pad.aiff", 1));
	STRCMP_EQUAL("SAMPLES/Pad_MONO.WAV", out);
}

TEST(MonoWavNames, dotInAFolderNameIsNotAnExtension) {
	char out[64];
	CHECK_TRUE(mono_wav::makeMonoFilePath(out, sizeof(out), "SAMPLES/v1.2/Loop", 1));
	STRCMP_EQUAL("SAMPLES/v1.2/Loop_MONO.WAV", out);
}

TEST(MonoWavNames, refusesWhatDoesNotFit) {
	char out[20];
	CHECK_FALSE(mono_wav::makeMonoFilePath(out, sizeof(out), "SAMPLES/DRUMS/Kick.wav", 1));
}

namespace {
bool takenKickNames(char const* path) {
	return !strcmp(path, "SAMPLES/Kick_MONO.WAV") || !strcmp(path, "SAMPLES/Kick_MONO2.WAV");
}
bool everythingTaken(char const*) {
	return true;
}
} // namespace

TEST(MonoWavNames, picksTheFirstFreeName) {
	char out[64];
	CHECK(mono_wav::PickResult::PICKED
	      == mono_wav::pickMonoFilePath(out, sizeof(out), "SAMPLES/Kick.wav", takenKickNames));
	STRCMP_EQUAL("SAMPLES/Kick_MONO3.WAV", out);
	CHECK(mono_wav::PickResult::PICKED
	      == mono_wav::pickMonoFilePath(out, sizeof(out), "SAMPLES/Snare.wav", takenKickNames));
	STRCMP_EQUAL("SAMPLES/Snare_MONO.WAV", out);
}

TEST(MonoWavNames, givesUpWhenEveryNameIsTaken) {
	char out[64];
	CHECK(mono_wav::PickResult::ALL_TAKEN
	      == mono_wav::pickMonoFilePath(out, sizeof(out), "SAMPLES/Kick.wav", everythingTaken));
}

TEST(MonoWavNames, tellsATooLongPathFromTakenNames) {
	char out[20];
	CHECK(mono_wav::PickResult::TOO_LONG
	      == mono_wav::pickMonoFilePath(out, sizeof(out), "SAMPLES/DRUMS/Kick.wav", everythingTaken));
	CHECK(mono_wav::PickResult::TOO_LONG
	      == mono_wav::pickMonoFilePath(out, sizeof(out), "SAMPLES/DRUMS/Kick.wav", takenKickNames));
}

TEST(MonoWavNames, recordingChannelNameDropsTheRecordingNumber) {
	char out[64];
	CHECK_TRUE(mono_wav::makeRecordingChannelName(out, sizeof(out), "CLIPS/SONG 1/IntMic_003.wav"));
	STRCMP_EQUAL("IntMic_MONO", out);
	CHECK_TRUE(mono_wav::makeRecordingChannelName(out, sizeof(out), "CLIPS/REC00012.WAV"));
	STRCMP_EQUAL("REC00012_MONO", out);
	CHECK_TRUE(mono_wav::makeRecordingChannelName(out, sizeof(out), "CLIPS/A/Name_12.wav"));
	STRCMP_EQUAL("Name_MONO", out);
}

TEST(MonoWavNames, recordingChannelNameDropsANumberOfAnyLength) {
	char out[64];
	CHECK_TRUE(mono_wav::makeRecordingChannelName(out, sizeof(out), "CLIPS/SONG 1/IntMic_1000.wav"));
	STRCMP_EQUAL("IntMic_MONO", out);
	CHECK_TRUE(mono_wav::makeRecordingChannelName(out, sizeof(out), "CLIPS/SONG 1/Ch_2_7.wav"));
	STRCMP_EQUAL("Ch_2_MONO", out);
	CHECK_TRUE(mono_wav::makeRecordingChannelName(out, sizeof(out), "CLIPS/SONG 1/_42.wav"));
	STRCMP_EQUAL("_42_MONO", out); // Nothing would be left of the name
}

TEST(MonoWavNames, backupKeepsTheOriginalsExtension) {
	char out[64];
	CHECK(mono_wav::PickResult::PICKED
	      == mono_wav::pickBackupFilePath(out, sizeof(out), "SAMPLES/Pad.aiff", takenKickNames));
	STRCMP_EQUAL("SAMPLES/Pad_ORIGINAL.aiff", out);
	CHECK(mono_wav::PickResult::PICKED
	      == mono_wav::pickBackupFilePath(out, sizeof(out), "SAMPLES/v1.2/Loop", takenKickNames));
	STRCMP_EQUAL("SAMPLES/v1.2/Loop_ORIGINAL", out);
}

namespace {
bool takenBackupNames(char const* path) {
	return !strcmp(path, "SAMPLES/Kick_ORIGINAL.wav");
}
} // namespace

TEST(MonoWavNames, backupSkipsTakenNames) {
	char out[64];
	CHECK(mono_wav::PickResult::PICKED
	      == mono_wav::pickBackupFilePath(out, sizeof(out), "SAMPLES/Kick.wav", takenBackupNames));
	STRCMP_EQUAL("SAMPLES/Kick_ORIGINAL2.wav", out);
	CHECK(mono_wav::PickResult::ALL_TAKEN
	      == mono_wav::pickBackupFilePath(out, sizeof(out), "SAMPLES/Kick.wav", everythingTaken));
	char tooShort[20];
	CHECK(mono_wav::PickResult::TOO_LONG
	      == mono_wav::pickBackupFilePath(tooShort, sizeof(tooShort), "SAMPLES/Kick.wav", takenBackupNames));
}

TEST(MonoWavNames, fileNameWithoutFolderOrExtension) {
	CHECK(std::string_view("Kick") == mono_wav::fileNameWithoutExtension("SAMPLES/DRUMS/Kick.wav"));
	CHECK(std::string_view("Kick") == mono_wav::fileNameWithoutExtension("Kick.wav"));
	CHECK(std::string_view("Loop") == mono_wav::fileNameWithoutExtension("SAMPLES/v1.2/Loop"));
	CHECK(std::string_view("Pad.x") == mono_wav::fileNameWithoutExtension("SAMPLES/Pad.x.aiff"));
	CHECK(std::string_view("") == mono_wav::fileNameWithoutExtension("SAMPLES/"));
}

TEST(MonoWavNames, aNameStartingWithADotKeepsIt) {
	CHECK(std::string_view(".hidden") == mono_wav::fileNameWithoutExtension("SAMPLES/.hidden"));
	CHECK(std::string_view(".hidden") == mono_wav::fileNameWithoutExtension("SAMPLES/.hidden.wav"));
	CHECK(std::string_view(".wav") == mono_wav::fileNameWithoutExtension(".wav"));
}

// The new names start from the name without its extension as fileNameWithoutExtension() sees it: a leading dot is part
// of the name
TEST(MonoWavNames, aDotfilesNamesKeepItsName) {
	char out[64];
	CHECK_TRUE(mono_wav::makeMonoFilePath(out, sizeof(out), "SAMPLES/.hidden", 1));
	STRCMP_EQUAL("SAMPLES/.hidden_MONO.WAV", out);
	CHECK_TRUE(mono_wav::makeMonoFilePath(out, sizeof(out), "SAMPLES/.hidden.wav", 1));
	STRCMP_EQUAL("SAMPLES/.hidden_MONO.WAV", out);
	CHECK_TRUE(mono_wav::makeMonoFilePath(out, sizeof(out), ".wav", 1));
	STRCMP_EQUAL(".wav_MONO.WAV", out);
	CHECK(mono_wav::PickResult::PICKED
	      == mono_wav::pickBackupFilePath(out, sizeof(out), "SAMPLES/.hidden", takenKickNames));
	STRCMP_EQUAL("SAMPLES/.hidden_ORIGINAL", out);
	CHECK(mono_wav::PickResult::PICKED
	      == mono_wav::pickBackupFilePath(out, sizeof(out), "SAMPLES/.hidden.wav", takenKickNames));
	STRCMP_EQUAL("SAMPLES/.hidden_ORIGINAL.wav", out);
}

namespace {
int32_t progressCalls;
int32_t lastPercent;
void recordProgress(int32_t percent) {
	progressCalls++;
	CHECK(percent > lastPercent); // Only called when it changes, and it only goes up
	lastPercent = percent;
}
} // namespace

TEST_GROUP(MonoWavFrames){void setup() override{progressCalls = 0;
lastPercent = -1;
}
}
;

TEST(MonoWavFrames, visitsEveryFrameAndYieldsBetweenBlocks) {
	mono_wav::Progress progress(nullptr, 1300);
	uint32_t visited = 0;
	int32_t yields = 0;
	CHECK_TRUE(mono_wav::forEachFrame(
	    1300, progress,
	    [&] {
		    visited++;
		    return true;
	    },
	    [&] { yields++; }));
	CHECK_EQUAL(1300u, visited);
	CHECK_EQUAL(2, yields); // Before frames 512 and 1024
}

TEST(MonoWavFrames, progressReachesTheEndOnAWholeNumberOfBlocks) {
	// 1024 frames: two whole blocks of 512. The progress used to stop at 50%.
	mono_wav::Progress progress(recordProgress, 1024);
	CHECK_TRUE(mono_wav::forEachFrame(1024, progress, [] { return true; }, [] {}));
	CHECK_EQUAL(100, lastPercent);
}

TEST(MonoWavFrames, progressOverTwoPassesEndsAt100) {
	// AUTO reads the sample twice: once to choose, once to write
	mono_wav::Progress progress(recordProgress, 2048);
	CHECK_TRUE(mono_wav::forEachFrame(1024, progress, [] { return true; }, [] {}));
	CHECK_EQUAL(50, lastPercent);
	CHECK_TRUE(mono_wav::forEachFrame(1024, progress, [] { return true; }, [] {}));
	CHECK_EQUAL(100, lastPercent);
}

TEST(MonoWavFrames, progressReachesTheEndOnAPartBlock) {
	mono_wav::Progress progress(recordProgress, 700);
	CHECK_TRUE(mono_wav::forEachFrame(700, progress, [] { return true; }, [] {}));
	CHECK_EQUAL(100, lastPercent);
	CHECK(progressCalls >= 2);
}

TEST(MonoWavFrames, stopsWhenAFrameFails) {
	mono_wav::Progress progress(nullptr, 2000);
	uint32_t visited = 0;
	CHECK_FALSE(mono_wav::forEachFrame(
	    2000, progress,
	    [&] {
		    visited++;
		    return visited <= 600;
	    },
	    [] {}));
	CHECK_EQUAL(601u, visited);
}

TEST(MonoWavFrames, noFramesIsDone) {
	mono_wav::Progress progress(recordProgress, 0);
	CHECK_TRUE(mono_wav::forEachFrame(0, progress, [] { return false; }, [] {}));
}
