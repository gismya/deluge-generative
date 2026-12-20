/*
 * Copyright © 2026 Lars Johansson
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

#if ENABLE_SYSEX_TEST

#include <cstddef>
#include <cstdint>

class Sound;

namespace TestPort {

/// In test-port builds: the time the audio engine spent in renderAudio(), in getSystemTicks() counts, and the voices it
/// culled for CPU, since the reader last reset it ("report render").
struct RenderTiming {
	uint32_t counts = 0;
	uint32_t samples = 0;
	uint32_t maxCounts = 0; ///< The slowest render.
	// The rest of each render window's work, before renderAudio(): counts, maxCounts and the distributions below leave
	// it out, as in 1.3, which had no deferred note-ons. 1.3 started a sequenced note's voice in the song tick, and 1.4
	// does too while the render's voice-start budget allows; past it, the note waits for sendWhatCanStart().
	uint32_t tickCounts = 0;     ///< tickSongFinalizeWindows(): the song tick (upstream's songTickCost span)
	uint32_t preCounts = 0;      ///< DeferredNoteOns::sendWhatCanStart() and usb_audio::fillInputRing()
	uint32_t totalMaxCounts = 0; ///< The slowest window: its tick, pre and render together
	uint32_t direRenders = 0;    ///< Renders with AudioEngine::cpuDireness above 0 (cheaper interpolation, oscillators)
	int32_t direnessMax = 0;     ///< The highest cpuDireness a render ran with
	uint32_t culls = 0;          ///< Voices culled for CPU: killed, terminated or force-released.
	const Sound* lastCulled = nullptr; ///< The Sound of the last voice culled, for its part's name; null once freed.
	// The renders' distribution, the longest wait between two renders, the most samples the output buffer had drained
	// when a render began, and sample-streaming misses.
	uint32_t hist[7] = {};       ///< Renders under 250, 500, 750, 1000, 1250, 1500 µs, and the rest
	uint32_t gapMaxCounts = 0;   ///< The longest span from one render's start to the next's
	uint32_t gaps[6] = {};       ///< Spans between renders under 1, 2, 2.9 (the TX buffer), 5, 10 ms, and the rest
	uint32_t drainedMax = 0;     ///< The most samples waiting in the routine (of the 128-sample TX buffer)
	uint32_t lateClusters = 0;   ///< A playing voice's next Cluster wasn't loaded in time (the sound cuts)
	uint32_t unloadedStarts = 0; ///< A voice's first Cluster wasn't loaded when it started or jumped
	// The audio output's margin: at each entry to the audio routine, the audio the TX ring still held
	// (io/midi/output_margin.h). Render starts alone don't show it, as one routine call may copy audio rendered
	// earlier.
	uint32_t routineCalls = 0;
	uint32_t underruns = 0;              ///< Entries after the ring ran dry: the codec replayed old samples.
	int32_t marginMinCounts = INT32_MAX; ///< The least audio left at an entry; negative once it ran dry.
	uint32_t margins[4] = {};            ///< Entries with under 0.5, 1 and 2 ms left, and the rest (not underruns).
	int32_t dmaDriftMax = 0;             ///< The DMA's largest move off the timer at an entry, in samples (dmaDrift()).
	/// The task that finished last before each underrun's entry: the one that kept the routine away. The first
	/// kNamedLateTasks tasks each get a slot; the last slot counts any more as task "other".
	static constexpr int32_t kNamedLateTasks = 4;
	struct LateTask {
		const char* name = nullptr;
		bool nested = false; ///< The routine ran inside `name` (it called the routine), rather than after it.
		uint32_t underruns = 0;
		uint32_t runMaxCounts = 0; ///< Its longest run before an underrun.
	};
	LateTask lateTasks[kNamedLateTasks + 1] = {};
	/// The UI timers (TimerName) whose handler ran over 2 ms, and their longest run: the "ui routine" task's culprits.
	static constexpr int32_t kUiTimers = 40;
	uint16_t uiTimerSlow[kUiTimers] = {};
	uint32_t uiTimerMaxCounts[kUiTimers] = {};
};
extern RenderTiming renderTiming;

/// The audio engine's render of `numSamples`, which started at `start` (getSystemTicks()), has ended. Before it, the
/// window's song tick took `tickCounts` and its deferred note-ons and USB audio input `preCounts`.
void recordRender(uint32_t start, size_t numSamples, uint32_t tickCounts, uint32_t preCounts);
/// The routine found `drained` samples waiting before it doubled them.
void recordDrained(size_t drained);
/// A Cluster a voice needed wasn't loaded: `playing` (mid-sound, it cuts) or at the voice's start.
void clusterMissed(bool playing);
/// The audio routine starts, at entry to AudioEngine::routine() (the audio output's margin).
/// `dmaFrame`: the frame of the TX ring the DMA reads.
void audioRoutineEntered(uint32_t dmaFrame);
/// The audio routine returns, with `queuedSamples` (txSamplesQueued()) in the TX ring and the DMA at `dmaFrame`.
void audioRoutineLeft(uint32_t queuedSamples, uint32_t dmaFrame);
/// The scheduler starts task `name`, for the underruns' culprit: the task it runs inside (null at the top), to hand
/// back to taskRan().
const char* taskStarted(const char* name);
/// The scheduler's task `name` ran for `counts` (getSystemTicks()), and `caller` (taskStarted()) runs again.
void taskRan(const char* name, uint32_t counts, const char* caller);
/// UITimerManager ran UI timer `timer`'s handler for `counts` (getSystemTicks()).
void uiTimerRan(int32_t timer, uint32_t counts);
/// The audio engine culled one of `sound`'s voices for CPU.
void voiceCulled(const Sound& sound);

} // namespace TestPort

#endif
