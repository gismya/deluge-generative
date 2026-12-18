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

#include <cstdint>

class Instrument;
class Sample;
class SampleHolder;
class Song;

/// Finds the places a song keeps a sample: every SampleHolder in it.
namespace song_sample_holders {

/// Gets each SampleHolder forEach() finds, whether its sample plays reversed there, and the synth or kit it's in
/// (nullptr for an audio clip's).
class Visitor {
public:
	virtual ~Visitor() = default;
	virtual void visit(SampleHolder& holder, bool reversed, Instrument* instrument) = 0;
};

/// Calls the visitor for every SampleHolder the song holds:
/// - each audio clip's, in the session and arrangement-only;
/// - each one of every Source with multisample ranges, whatever its oscillator type (a Source switched from SAMPLE
///   to SAW keeps its ranges and Samples), of every Sound: synths and kit rows, of outputs in use and of hibernating
///   instruments (held by the song while no clip uses them). Each multisample range's holder, then its round-robin /
///   velocity variant slots.
/// Holders with no file are included.
void forEach(Song& song, Visitor& visitor);

/// Points every holder in the song that holds `from` (or, not loaded, names its file) at `to`: its file path and
/// its Sample, keeping its start and end markers and loop points. Voices must already be cut, as anything playing
/// `from` would read its clusters. `from` must be valid when called; it holds a reason on it for the walk, and drops
/// it at the end, so if no holder is left `from` may be freed at any time after it returns: don't use it then. `to`
/// must be kept by the caller (a reason of its own) until it returns. Each synth or kit it changes is marked edited, as
/// it no longer matches its preset file: changing its preset keeps it (hibernating) rather than dropping the change.
/// Returns how many holders it changed.
int32_t repoint(Song& song, Sample& from, Sample& to);

} // namespace song_sample_holders
