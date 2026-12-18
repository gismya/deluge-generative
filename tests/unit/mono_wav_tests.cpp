#include "CppUTest/TestHarness.h"
#include "storage/audio/mono_wav.h"
#include <cstring>

TEST_GROUP(MonoWavAuto){};

TEST(MonoWavAuto, quietRightKeepsLeft) {
	// The recorder's rule: R below L/64 means R isn't there
	CHECK(MonoMode::LEFT == MonoWav::resolveAutoMode(6400, 99));
}

TEST(MonoWavAuto, quietLeftKeepsRight) {
	CHECK(MonoMode::RIGHT == MonoWav::resolveAutoMode(99, 6400));
}

TEST(MonoWavAuto, bothChannelsPresentMixes) {
	CHECK(MonoMode::MIX == MonoWav::resolveAutoMode(6400, 100));
	CHECK(MonoMode::MIX == MonoWav::resolveAutoMode(100, 6400));
	CHECK(MonoMode::MIX == MonoWav::resolveAutoMode(5000, 7000));
}

TEST(MonoWavAuto, silenceMixes) {
	CHECK(MonoMode::MIX == MonoWav::resolveAutoMode(0, 0));
}

TEST_GROUP(MonoWavDownmix){};

TEST(MonoWavDownmix, leftAndRightPickOneChannel) {
	CHECK_EQUAL(0x12345600, MonoWav::downmix(0x12345600, -0x200000, MonoMode::LEFT));
	CHECK_EQUAL(-0x200000, MonoWav::downmix(0x12345600, -0x200000, MonoMode::RIGHT));
}

TEST(MonoWavDownmix, mixAverages) {
	CHECK_EQUAL(0x30000000, MonoWav::downmix(0x40000000, 0x20000000, MonoMode::MIX));
	CHECK_EQUAL(0, MonoWav::downmix(0x40000000, -0x40000000, MonoMode::MIX));
}

TEST(MonoWavDownmix, mixOfFullScaleDoesNotWrap) {
	CHECK_EQUAL(INT32_MAX, MonoWav::downmix(INT32_MAX, INT32_MAX, MonoMode::MIX));
	CHECK_EQUAL(INT32_MIN, MonoWav::downmix(INT32_MIN, INT32_MIN, MonoMode::MIX));
	CHECK_EQUAL(-1, MonoWav::downmix(INT32_MAX, INT32_MIN, MonoMode::MIX));
}

TEST(MonoWavDownmix, mixRoundsDown) {
	CHECK_EQUAL(1, MonoWav::downmix(1, 2, MonoMode::MIX));
	CHECK_EQUAL(-1, MonoWav::downmix(1, -2, MonoMode::MIX));
}

TEST_GROUP(MonoWavSamples){};

TEST(MonoWavSamples, readsEachDepthLeftJustified) {
	uint8_t const bytes8[] = {0x80};
	uint8_t const bytes16[] = {0x34, 0x12};
	uint8_t const bytes16Negative[] = {0x00, 0x80};
	uint8_t const bytes24[] = {0x56, 0x34, 0x12};
	uint8_t const bytes32[] = {0x78, 0x56, 0x34, 0x12};
	CHECK_EQUAL(INT32_MIN, MonoWav::readSample(bytes8, 1));
	CHECK_EQUAL(0x12340000, MonoWav::readSample(bytes16, 2));
	CHECK_EQUAL(INT32_MIN, MonoWav::readSample(bytes16Negative, 2));
	CHECK_EQUAL(0x12345600, MonoWav::readSample(bytes24, 3));
	CHECK_EQUAL(0x12345678, MonoWav::readSample(bytes32, 4));
}

TEST(MonoWavSamples, writesTopBytesLittleEndian) {
	uint8_t out[4] = {0xEE, 0xEE, 0xEE, 0xEE};
	MonoWav::writeSample(out, 0x12345678, 2);
	BYTES_EQUAL(0x34, out[0]);
	BYTES_EQUAL(0x12, out[1]);
	BYTES_EQUAL(0xEE, out[2]);

	MonoWav::writeSample(out, (int32_t)0xFEDCBA98, 3);
	BYTES_EQUAL(0xBA, out[0]);
	BYTES_EQUAL(0xDC, out[1]);
	BYTES_EQUAL(0xFE, out[2]);
	BYTES_EQUAL(0xEE, out[3]);
}

TEST(MonoWavSamples, sixteenBitStaysSixteenEverythingElseBecomesTwentyFour) {
	CHECK_EQUAL(3, MonoWav::outputByteDepth(1));
	CHECK_EQUAL(2, MonoWav::outputByteDepth(2));
	CHECK_EQUAL(3, MonoWav::outputByteDepth(3));
	CHECK_EQUAL(3, MonoWav::outputByteDepth(4));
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
	MonoWav::Format format{.sampleRate = 44100, .byteDepth = 2, .numFrames = 3};
	uint8_t out[MonoWav::kMaxHeaderSize];
	size_t size = MonoWav::writeHeader(out, format);

	Bytes expected;
	expected.tag("RIFF").u32(42).tag("WAVE");
	expected.tag("fmt ").u32(16).u16(1).u16(1).u32(44100).u32(88200).u16(2).u16(16);
	expected.tag("data").u32(6);
	checkBytes(expected, out, size);
}

TEST(MonoWavHeader, oddLengthTwentyFourBitCountsThePadByte) {
	MonoWav::Format format{.sampleRate = 48000, .byteDepth = 3, .numFrames = 3};
	uint8_t out[MonoWav::kMaxHeaderSize];
	size_t size = MonoWav::writeHeader(out, format);

	Bytes expected;
	expected.tag("RIFF").u32(46).tag("WAVE");
	expected.tag("fmt ").u32(16).u16(1).u16(1).u32(48000).u32(144000).u16(3).u16(24);
	expected.tag("data").u32(9);
	checkBytes(expected, out, size);
	CHECK_EQUAL(1, MonoWav::dataPaddingBytes(format));
	CHECK_EQUAL(0, MonoWav::dataPaddingBytes({.sampleRate = 48000, .byteDepth = 3, .numFrames = 4}));
}

TEST(MonoWavHeader, loopAndMidiNoteGoInASmplChunk) {
	MonoWav::Format format{.sampleRate = 44100,
	                       .byteDepth = 3,
	                       .numFrames = 4000,
	                       .hasLoop = true,
	                       .loopStart = 100,
	                       .loopEnd = 2000,
	                       .midiNote = 60.5};
	uint8_t out[MonoWav::kMaxHeaderSize];
	size_t size = MonoWav::writeHeader(out, format);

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
	MonoWav::Format format{.sampleRate = 44100, .byteDepth = 2, .numFrames = 2, .midiNote = 69};
	uint8_t out[MonoWav::kMaxHeaderSize];
	size_t size = MonoWav::writeHeader(out, format);

	Bytes expected;
	expected.tag("RIFF").u32(88 - 8 + 4).tag("WAVE");
	expected.tag("fmt ").u32(16).u16(1).u16(1).u32(44100).u32(88200).u16(2).u16(16);
	expected.tag("smpl").u32(36).u32(0).u32(0).u32(22676).u32(69).u32(0).u32(0).u32(0).u32(0).u32(0);
	expected.tag("data").u32(4);
	checkBytes(expected, out, size);
}

TEST(MonoWavHeader, loopWithoutMidiNote) {
	MonoWav::Format format{
	    .sampleRate = 44100, .byteDepth = 2, .numFrames = 2, .hasLoop = true, .loopStart = 0, .loopEnd = 1};
	uint8_t out[MonoWav::kMaxHeaderSize];
	size_t size = MonoWav::writeHeader(out, format);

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
	CHECK_TRUE(MonoWav::makeMonoFilePath(out, sizeof(out), "SAMPLES/DRUMS/Kick.wav", 1));
	STRCMP_EQUAL("SAMPLES/DRUMS/Kick_MONO.WAV", out);
}

TEST(MonoWavNames, laterTriesAreNumbered) {
	char out[64];
	CHECK_TRUE(MonoWav::makeMonoFilePath(out, sizeof(out), "SAMPLES/DRUMS/Kick.wav", 2));
	STRCMP_EQUAL("SAMPLES/DRUMS/Kick_MONO2.WAV", out);
	CHECK_TRUE(MonoWav::makeMonoFilePath(out, sizeof(out), "SAMPLES/DRUMS/Kick.wav", 13));
	STRCMP_EQUAL("SAMPLES/DRUMS/Kick_MONO13.WAV", out);
}

TEST(MonoWavNames, anyExtensionBecomesWav) {
	char out[64];
	CHECK_TRUE(MonoWav::makeMonoFilePath(out, sizeof(out), "SAMPLES/Pad.aiff", 1));
	STRCMP_EQUAL("SAMPLES/Pad_MONO.WAV", out);
}

TEST(MonoWavNames, dotInAFolderNameIsNotAnExtension) {
	char out[64];
	CHECK_TRUE(MonoWav::makeMonoFilePath(out, sizeof(out), "SAMPLES/v1.2/Loop", 1));
	STRCMP_EQUAL("SAMPLES/v1.2/Loop_MONO.WAV", out);
}

TEST(MonoWavNames, refusesWhatDoesNotFit) {
	char out[20];
	CHECK_FALSE(MonoWav::makeMonoFilePath(out, sizeof(out), "SAMPLES/DRUMS/Kick.wav", 1));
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
	CHECK(MonoWav::PickResult::PICKED
	      == MonoWav::pickMonoFilePath(out, sizeof(out), "SAMPLES/Kick.wav", takenKickNames));
	STRCMP_EQUAL("SAMPLES/Kick_MONO3.WAV", out);
	CHECK(MonoWav::PickResult::PICKED
	      == MonoWav::pickMonoFilePath(out, sizeof(out), "SAMPLES/Snare.wav", takenKickNames));
	STRCMP_EQUAL("SAMPLES/Snare_MONO.WAV", out);
}

TEST(MonoWavNames, givesUpWhenEveryNameIsTaken) {
	char out[64];
	CHECK(MonoWav::PickResult::ALL_TAKEN
	      == MonoWav::pickMonoFilePath(out, sizeof(out), "SAMPLES/Kick.wav", everythingTaken));
}

TEST(MonoWavNames, tellsATooLongPathFromTakenNames) {
	char out[20];
	CHECK(MonoWav::PickResult::TOO_LONG
	      == MonoWav::pickMonoFilePath(out, sizeof(out), "SAMPLES/DRUMS/Kick.wav", everythingTaken));
	CHECK(MonoWav::PickResult::TOO_LONG
	      == MonoWav::pickMonoFilePath(out, sizeof(out), "SAMPLES/DRUMS/Kick.wav", takenKickNames));
}

TEST(MonoWavNames, recordingChannelNameDropsTheRecordingNumber) {
	char out[64];
	CHECK_TRUE(MonoWav::makeRecordingChannelName(out, sizeof(out), "CLIPS/SONG 1/IntMic_003.wav"));
	STRCMP_EQUAL("IntMic_MONO", out);
	CHECK_TRUE(MonoWav::makeRecordingChannelName(out, sizeof(out), "CLIPS/REC00012.WAV"));
	STRCMP_EQUAL("REC00012_MONO", out);
	CHECK_TRUE(MonoWav::makeRecordingChannelName(out, sizeof(out), "CLIPS/A/Name_12.wav"));
	STRCMP_EQUAL("Name_12_MONO", out);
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
	MonoWav::Progress progress(nullptr, 1300);
	uint32_t visited = 0;
	int32_t yields = 0;
	CHECK_TRUE(MonoWav::forEachFrame(
	    1300, progress,
	    [&](uint32_t frame) {
		    CHECK_EQUAL(visited, frame);
		    visited++;
		    return true;
	    },
	    [&] { yields++; }));
	CHECK_EQUAL(1300u, visited);
	CHECK_EQUAL(2, yields); // Before frames 512 and 1024
}

TEST(MonoWavFrames, progressReachesTheEndOnAWholeNumberOfBlocks) {
	// 1024 frames: two whole blocks of 512. The progress used to stop at 50%.
	MonoWav::Progress progress(recordProgress, 1024);
	CHECK_TRUE(MonoWav::forEachFrame(1024, progress, [](uint32_t) { return true; }, [] {}));
	CHECK_EQUAL(100, lastPercent);
}

TEST(MonoWavFrames, progressOverTwoPassesEndsAt100) {
	// AUTO reads the sample twice: once to choose, once to write
	MonoWav::Progress progress(recordProgress, 2048);
	CHECK_TRUE(MonoWav::forEachFrame(1024, progress, [](uint32_t) { return true; }, [] {}));
	CHECK_EQUAL(50, lastPercent);
	CHECK_TRUE(MonoWav::forEachFrame(1024, progress, [](uint32_t) { return true; }, [] {}));
	CHECK_EQUAL(100, lastPercent);
}

TEST(MonoWavFrames, progressReachesTheEndOnAPartBlock) {
	MonoWav::Progress progress(recordProgress, 700);
	CHECK_TRUE(MonoWav::forEachFrame(700, progress, [](uint32_t) { return true; }, [] {}));
	CHECK_EQUAL(100, lastPercent);
	CHECK(progressCalls >= 2);
}

TEST(MonoWavFrames, stopsWhenAFrameFails) {
	MonoWav::Progress progress(nullptr, 2000);
	uint32_t visited = 0;
	CHECK_FALSE(MonoWav::forEachFrame(
	    2000, progress,
	    [&](uint32_t frame) {
		    visited++;
		    return frame < 600;
	    },
	    [] {}));
	CHECK_EQUAL(601u, visited);
}

TEST(MonoWavFrames, noFramesIsDone) {
	MonoWav::Progress progress(recordProgress, 0);
	CHECK_TRUE(MonoWav::forEachFrame(0, progress, [](uint32_t) { return false; }, [] {}));
}
