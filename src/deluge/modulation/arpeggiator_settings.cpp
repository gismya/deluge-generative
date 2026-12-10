/*
 * Copyright © 2017-2023 Synthstrom Audible Limited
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

// ArpeggiatorSettings code that needs nothing beyond arpeggiator.h, so the unit tests can link it without the rest of
// arpeggiator.cpp.

#include "modulation/arpeggiator.h"

void ArpeggiatorSettings::cloneFrom(ArpeggiatorSettings const* other) {
	// Static params
	preset = other->preset;
	mode = other->mode;
	octaveMode = other->octaveMode;
	noteMode = other->noteMode;
	chordTypeIndex = other->chordTypeIndex;
	numOctaves = other->numOctaves;
	numStepRepeats = other->numStepRepeats;
	includeInKitArp = other->includeInKitArp;
	randomizerLock = other->randomizerLock;
	syncType = other->syncType;
	syncLevel = other->syncLevel;
	mpeVelocity = other->mpeVelocity;
	// Automatable params
	rate = other->rate;
	gate = other->gate;
	rhythm = other->rhythm;
	sequenceLength = other->sequenceLength;
	chordPolyphony = other->chordPolyphony;
	ratchetAmount = other->ratchetAmount;
	noteProbability = other->noteProbability;
	bassProbability = other->bassProbability;
	swapProbability = other->swapProbability;
	glideProbability = other->glideProbability;
	reverseProbability = other->reverseProbability;
	chordProbability = other->chordProbability;
	ratchetProbability = other->ratchetProbability;
	spreadVelocity = other->spreadVelocity;
	spreadGate = other->spreadGate;
	spreadOctave = other->spreadOctave;
	// The pattern and the randomizer lock's values are saved with the arp, so a clone (a preset's settings copied into
	// its clip) has to carry them, or the saved ones are lost on load.
	notePattern = other->notePattern;
	lastLockedNoteProbabilityParameterValue = other->lastLockedNoteProbabilityParameterValue;
	lastLockedBassProbabilityParameterValue = other->lastLockedBassProbabilityParameterValue;
	lastLockedSwapProbabilityParameterValue = other->lastLockedSwapProbabilityParameterValue;
	lastLockedGlideProbabilityParameterValue = other->lastLockedGlideProbabilityParameterValue;
	lastLockedReverseProbabilityParameterValue = other->lastLockedReverseProbabilityParameterValue;
	lastLockedChordProbabilityParameterValue = other->lastLockedChordProbabilityParameterValue;
	lastLockedRatchetProbabilityParameterValue = other->lastLockedRatchetProbabilityParameterValue;
	lastLockedSpreadVelocityParameterValue = other->lastLockedSpreadVelocityParameterValue;
	lastLockedSpreadGateParameterValue = other->lastLockedSpreadGateParameterValue;
	lastLockedSpreadOctaveParameterValue = other->lastLockedSpreadOctaveParameterValue;
	lockedNoteProbabilityValues = other->lockedNoteProbabilityValues;
	lockedBassProbabilityValues = other->lockedBassProbabilityValues;
	lockedSwapProbabilityValues = other->lockedSwapProbabilityValues;
	lockedGlideProbabilityValues = other->lockedGlideProbabilityValues;
	lockedReverseProbabilityValues = other->lockedReverseProbabilityValues;
	lockedChordProbabilityValues = other->lockedChordProbabilityValues;
	lockedRatchetProbabilityValues = other->lockedRatchetProbabilityValues;
	lockedSpreadVelocityValues = other->lockedSpreadVelocityValues;
	lockedSpreadGateValues = other->lockedSpreadGateValues;
	lockedSpreadOctaveValues = other->lockedSpreadOctaveValues;
}
