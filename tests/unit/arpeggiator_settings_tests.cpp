#include "CppUTest/TestHarness.h"
#include "modulation/arpeggiator.h"

// The real constructor (arpeggiator.cpp) reads the current Song and FlashStorage, so the tests stub it: each test sets
// every field it checks.
ArpeggiatorSettings::ArpeggiatorSettings() {
	syncType = SYNC_TYPE_EVEN;
	syncLevel = SYNC_LEVEL_16TH;
}

namespace {

template <size_t N>
void fillFrom(std::array<int8_t, N>& values, int8_t start) {
	for (size_t i = 0; i < N; i++) {
		values[i] = static_cast<int8_t>(start + i);
	}
}

} // namespace

TEST_GROUP(ArpeggiatorSettingsTests){};

// A preset's arp is read into the Instrument's default settings and cloned into its clip, so the clip (and every save
// of it) keeps the preset's pattern only if cloneFrom copies it.
TEST(ArpeggiatorSettingsTests, cloneKeepsNotePattern) {
	ArpeggiatorSettings source;
	for (size_t i = 0; i < PATTERN_MAX_BUFFER_SIZE; i++) {
		source.notePattern[i] = static_cast<int8_t>(PATTERN_MAX_BUFFER_SIZE - 1 - i);
	}
	ArpeggiatorSettings clone;
	clone.notePattern.fill(0);

	clone.cloneFrom(&source);

	CHECK(clone.notePattern == source.notePattern);
}

// With randomizerLock on, the locked values and the parameter values they were rolled for are saved with the arp. A
// clone that drops them plays zeros, then re-rolls.
TEST(ArpeggiatorSettingsTests, cloneKeepsRandomizerLockState) {
	ArpeggiatorSettings source;
	source.randomizerLock = true;
	source.lastLockedNoteProbabilityParameterValue = 101;
	source.lastLockedBassProbabilityParameterValue = 102;
	source.lastLockedSwapProbabilityParameterValue = 103;
	source.lastLockedGlideProbabilityParameterValue = 104;
	source.lastLockedReverseProbabilityParameterValue = 105;
	source.lastLockedChordProbabilityParameterValue = 106;
	source.lastLockedRatchetProbabilityParameterValue = 107;
	source.lastLockedSpreadVelocityParameterValue = 108;
	source.lastLockedSpreadGateParameterValue = 109;
	source.lastLockedSpreadOctaveParameterValue = 110;
	fillFrom(source.lockedNoteProbabilityValues, 1);
	fillFrom(source.lockedBassProbabilityValues, 2);
	fillFrom(source.lockedSwapProbabilityValues, 3);
	fillFrom(source.lockedGlideProbabilityValues, 4);
	fillFrom(source.lockedReverseProbabilityValues, 5);
	fillFrom(source.lockedChordProbabilityValues, 6);
	fillFrom(source.lockedRatchetProbabilityValues, 7);
	fillFrom(source.lockedSpreadVelocityValues, -8);
	fillFrom(source.lockedSpreadGateValues, -9);
	fillFrom(source.lockedSpreadOctaveValues, -10);

	ArpeggiatorSettings clone;
	clone.lockedNoteProbabilityValues.fill(0);
	clone.lockedBassProbabilityValues.fill(0);
	clone.lockedSwapProbabilityValues.fill(0);
	clone.lockedGlideProbabilityValues.fill(0);
	clone.lockedReverseProbabilityValues.fill(0);
	clone.lockedChordProbabilityValues.fill(0);
	clone.lockedRatchetProbabilityValues.fill(0);
	clone.lockedSpreadVelocityValues.fill(0);
	clone.lockedSpreadGateValues.fill(0);
	clone.lockedSpreadOctaveValues.fill(0);

	clone.cloneFrom(&source);

	CHECK(clone.randomizerLock);
	CHECK_EQUAL(101, clone.lastLockedNoteProbabilityParameterValue);
	CHECK_EQUAL(102, clone.lastLockedBassProbabilityParameterValue);
	CHECK_EQUAL(103, clone.lastLockedSwapProbabilityParameterValue);
	CHECK_EQUAL(104, clone.lastLockedGlideProbabilityParameterValue);
	CHECK_EQUAL(105, clone.lastLockedReverseProbabilityParameterValue);
	CHECK_EQUAL(106, clone.lastLockedChordProbabilityParameterValue);
	CHECK_EQUAL(107, clone.lastLockedRatchetProbabilityParameterValue);
	CHECK_EQUAL(108, clone.lastLockedSpreadVelocityParameterValue);
	CHECK_EQUAL(109, clone.lastLockedSpreadGateParameterValue);
	CHECK_EQUAL(110, clone.lastLockedSpreadOctaveParameterValue);
	CHECK(clone.lockedNoteProbabilityValues == source.lockedNoteProbabilityValues);
	CHECK(clone.lockedBassProbabilityValues == source.lockedBassProbabilityValues);
	CHECK(clone.lockedSwapProbabilityValues == source.lockedSwapProbabilityValues);
	CHECK(clone.lockedGlideProbabilityValues == source.lockedGlideProbabilityValues);
	CHECK(clone.lockedReverseProbabilityValues == source.lockedReverseProbabilityValues);
	CHECK(clone.lockedChordProbabilityValues == source.lockedChordProbabilityValues);
	CHECK(clone.lockedRatchetProbabilityValues == source.lockedRatchetProbabilityValues);
	CHECK(clone.lockedSpreadVelocityValues == source.lockedSpreadVelocityValues);
	CHECK(clone.lockedSpreadGateValues == source.lockedSpreadGateValues);
	CHECK(clone.lockedSpreadOctaveValues == source.lockedSpreadOctaveValues);
}
