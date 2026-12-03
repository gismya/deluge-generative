// Pitch in the event stream (spec §7, §9.7, §12.8): every scale, Degree sets, the home chord, and key and scale
// changes landing on the next phrase line or an Arc Drop, with KeyScale events and note-offs.

#include "harness.h"

#include "cppspec.hpp"
#include <cstdlib>

#include <map>
#include <tuple>
#include <utility>
#include <vector>

using namespace harness;

namespace {

constexpr int32_t kPhraseSteps = 8 * kStepsPerBar; // Techno's phrase is 8 bars

Command keyChange(uint8_t root, Scale scale) {
	return {CommandKind::SetKey, root, static_cast<int32_t>(scale)};
}

std::vector<Event> pitchedNoteOns(const std::vector<Event>& events) {
	std::vector<Event> out;
	for (const Event& e : only(events, EventKind::NoteOn)) {
		if (e.lane == Lane::None) {
			out.push_back(e);
		}
	}
	return out;
}

/// A Loop Lead that lands on every degree, with notes long enough to sound across the next step.
constexpr Pattern kEveryStep[] = {{"XXXXXXXXXXXXXXXX", "................", 0}};
constexpr LineWeight kEveryDegree[] = {{0, 1}, {1, 1}, {2, 1}, {3, 1}, {4, 1}, {5, 1}, {6, 1}};
constexpr PartSpec kPentatonicLead[] = {{
    .role = Role::Lead,
    .flavour = Flavour::Loop,
    .name = "LEAD",
    .pool = kEveryStep,
    .degreeSet = DegreeSet::Pentatonic,
    .loop = {.degrees = kEveryDegree,
             .draws = {.octaveUp = 300, .octaveDown = 300},
             .slide = 0,
             .gateTicks = 2 * kTicksPerStep},
}};
constexpr Genre kPentatonic{.name = "pentatonic", .parts = kPentatonicLead};

/// The same Lead playing every degree, in a genre with a 4-bar Build, which takes the end of the phrase before its
/// Drop.
constexpr PartSpec kFullLead[] = {{
    .role = Role::Lead,
    .flavour = Flavour::Loop,
    .name = "LEAD",
    .pool = kEveryStep,
    .loop = {.degrees = kEveryDegree, .slide = 0, .gateTicks = 2 * kTicksPerStep},
}};
constexpr WeightedBars kShortBuild[] = {{4, 1}};
constexpr Genre kShortBuild4{
    .name = "shortbuild",
    .parts = kFullLead,
    .arc = {.introPhrases = 1, .groovePhrases = {1, 1}, .breakPhrases = {1, 1}, .buildBars = kShortBuild},
};

int32_t firstTickOf(const std::vector<Event>& events, EventKind kind, int32_t from = 0) {
	for (const Event& e : events) {
		if (e.kind == kind && e.tick >= from) {
			return e.tick;
		}
	}
	return -1;
}

} // namespace

// clang-format off
describe pitch_stream("Pitch in the event stream", $ {
	it("plays every pitched note in the key's scale and in its Register, in all 13 scales", _ {
		for (int32_t s = 0; s < kNumScales; s++) {
			for (uint8_t root : {uint8_t{0}, uint8_t{6}, uint8_t{11}}) {
				Run run;
				run.recipe = acidRecipe();
				run.recipe.scale = static_cast<Scale>(s);
				run.recipe.keyRoot = root;
				run.recipe.macros.set(Macro::Complexity, kMacroFull);
				run.recipe.macros.set(Macro::Motion, kMacroFull);
				run.seed = static_cast<uint32_t>(s * 12 + root);
				Result result = play(run, 32);
				std::vector<Event> notes = pitchedNoteOns(result.events);
				expect(notes.empty()).to_be_false();
				for (const Event& e : notes) {
					Register reg = genres::technoAcid.parts[e.part].registerOrDefault();
					int32_t tonic = tonicNote(reg, root);
					expect(inScale(e.pitch, root, run.recipe.scale)).to_be_true();
					expect(static_cast<int32_t>(e.pitch)).to_be_between(tonic + reg.spanLow, tonic + reg.spanHigh);
				}
			}
		}
	});

	it("keeps a Pentatonic part on its Degree set's notes, where a Full part strays off them", _ {
		for (Scale scale : {Scale::Minor, Scale::Major, Scale::HungarianMinor, Scale::PhrygianDominant}) {
			auto outsideSet = [scale](const Event& e) {
				int32_t pitchClass = (e.pitch - 9 + 12) % 12; // acidRecipe() is in A
				for (int32_t degree = 0; degree < kDegreesPerScale; degree++) {
					if (kScaleSemitones[static_cast<int32_t>(scale)][degree] == pitchClass) {
						return snap(degree, DegreeSet::Pentatonic, scale, 0) != degree;
					}
				}
				return true;
			};
			for (const Genre* genre : {&kPentatonic, &kShortBuild4}) {
				Run run;
				run.recipe = acidRecipe();
				run.recipe.genre = genre;
				run.recipe.scale = scale;
				std::map<uint8_t, int32_t> pitchClasses;
				int32_t outside = 0;
				for (const Event& e : pitchedNoteOns(play(run, 16).events)) {
					pitchClasses[e.pitch % 12]++;
					outside += outsideSet(e) ? 1 : 0;
				}
				expect(pitchClasses.size()).to_be_greater_than(size_t{2});
				if (genre == &kPentatonic) {
					expect(outside).to_equal(0);
				}
				else {
					expect(outside).to_be_greater_than(0);
				}
			}
		}
	});

	it("sends the key and scale once, on step 0, while nothing changes them", _ {
		Run run;
		run.recipe = acidRecipe();
		std::vector<Event> keys = only(play(run, 16).events, EventKind::KeyScale);
		expect(keys.size()).to_equal(size_t{1});
		expect(keys[0].tick).to_equal(0);
		expect(keys[0].keyRoot()).to_equal(uint8_t{9});
		expect(keys[0].scale).to_equal(Scale::Minor);
	});

	it("lands a queued key change on the next phrase line, and changes the notes from there", _ {
		Run run;
		run.recipe = acidRecipe(); // A Minor
		run.steer = at(20, keyChange(2, Scale::Phrygian));
		Result result = play(run, 24);
		std::vector<Event> keys = only(result.events, EventKind::KeyScale);
		expect(keys.size()).to_equal(size_t{2});
		const int32_t line = stepTick(kPhraseSteps);
		expect(keys[1].tick).to_equal(line);
		expect(keys[1].keyRoot()).to_equal(uint8_t{2});
		expect(keys[1].scale).to_equal(Scale::Phrygian);
		const std::vector<Event> notes = pitchedNoteOns(result.events);
		// Each pitched part's Register window moves with its tonic, here by at most 6 semitones (A to D) (spec §7.3).
		std::map<int32_t, std::pair<int32_t, int32_t>> tonics; // part → its tonic in A, then in D
		for (const Event& e : notes) {
			if (tonics.contains(e.part)) {
				continue;
			}
			const Register reg = genres::technoAcid.parts[e.part].registerOrDefault();
			const int32_t tonicBefore = tonicNote(reg, 9);
			const int32_t tonicAfter = tonicNote(reg, 2);
			tonics[e.part] = {tonicBefore, tonicAfter};
			expect(std::abs(tonicAfter - tonicBefore)).to_be_less_than(7);
			expect(tonicAfter != tonicBefore).to_be_true();
		}
		int32_t before = 0;
		int32_t after = 0;
		for (const Event& e : notes) {
			// The notes stay in the window of the key that plays them.
			const Register reg = genres::technoAcid.parts[e.part].registerOrDefault();
			const int32_t tonic = e.tick < line ? tonics[e.part].first : tonics[e.part].second;
			expect(static_cast<int32_t>(e.pitch)).to_be_between(tonic + reg.spanLow, tonic + reg.spanHigh);
			if (e.tick < line) {
				expect(inScale(e.pitch, 9, Scale::Minor)).to_be_true();
				before++;
			}
			else {
				expect(inScale(e.pitch, 2, Scale::Phrygian)).to_be_true();
				after++;
			}
		}
		expect(before).to_be_greater_than(0);
		expect(after).to_be_greater_than(0);
		expect(result.generator->recipe().keyRoot).to_equal(uint8_t{2});
		expect(result.generator->recipe().scale).to_equal(Scale::Phrygian);
	});

	it("keeps every key's Register window within 6 semitones of the anchor's, the lower on a tie (spec §7.3)", _ {
		// Two keys' windows can be 11 apart (F# a tritone under the anchor, F 5 above it); each is within 6 of the
		// anchor's, so a part never leaves its range.
		for (const Role role : {Role::Bass, Role::Chords, Role::Pad, Role::Lead}) {
			const Register reg = defaultRegister(role);
			for (uint8_t root = 0; root < 12; root++) {
				const int32_t offset = tonicNote(reg, root) - reg.anchor;
				expect(offset).to_be_between(-6, 5);
				expect(((offset % 12) + 12) % 12).to_equal(((root - reg.anchor) % 12 + 12) % 12);
			}
		}
	});

	it("lands a change queued at a phrase line's decision on that line, and a later one on the next", _ {
		Run onTime;
		onTime.recipe = acidRecipe();
		onTime.steer = at(kPhraseSteps, keyChange(4, Scale::Minor));
		expect(only(play(onTime, 24).events, EventKind::KeyScale)[1].tick).to_equal(stepTick(kPhraseSteps));
		Run late;
		late.recipe = acidRecipe();
		late.steer = at(kPhraseSteps + 1, keyChange(4, Scale::Minor));
		expect(only(play(late, 24).events, EventKind::KeyScale)[1].tick).to_equal(stepTick(2 * kPhraseSteps));
	});

	it("lands a key change queued during a Build on its Drop", _ {
		// Intro, Groove and Break are a phrase each and the Build is 4 bars. It takes the end of the Break's phrase,
		// so the Drop is on the phrase line at step 384 (spec §9.3), and a change queued in the Build lands there.
		Run run;
		run.recipe = acidRecipe();
		run.recipe.genre = &kShortBuild4;
		run.steer = at(3 * kPhraseSteps - 2 * kStepsPerBar, keyChange(0, Scale::Dorian));
		Result result = play(run, 40);
		int32_t drop = -1;
		for (const Event& e : only(result.events, EventKind::Section)) {
			if (e.section == SectionKind::Groove && e.occurrence == 1) {
				drop = e.tick;
			}
		}
		expect(drop).to_equal(stepTick(3 * kPhraseSteps));
		std::vector<Event> keys = only(result.events, EventKind::KeyScale);
		expect(keys.size()).to_equal(size_t{2});
		expect(keys[1].tick).to_equal(drop);
	});

	it("ends every held pitched note where the key changes, and plays the new key's notes fresh", _ {
		Run run;
		run.recipe = acidRecipe();
		run.recipe.genre = &kShortBuild4; // every note is held into the next step
		run.steer = at(20, keyChange(2, Scale::Minor));
		Result result = play(run, 16);
		const int32_t line = stepTick(kPhraseSteps);
		expect(firstTickOf(result.events, EventKind::KeyScale, 1)).to_equal(line);
		std::map<uint8_t, int32_t> sounding; // pitch → note-on tick
		int32_t endedAtLine = 0;
		for (const Event& e : result.events) {
			if (e.kind == EventKind::NoteOn) {
				sounding[e.pitch] = e.tick;
			}
			else if (e.kind == EventKind::NoteOff) {
				auto found = sounding.find(e.pitch);
				expect(found != sounding.end()).to_be_true();
				if (found != sounding.end()) {
					bool startedBefore = found->second < line;
					expect(!startedBefore || e.tick <= line).to_be_true();
					endedAtLine += startedBefore && e.tick == line ? 1 : 0;
					sounding.erase(found);
				}
			}
		}
		expect(endedAtLine).to_be_greater_than(0);
	});

	it("keeps one pending key change: C, then D, then C before the line lands C once", _ {
		TestLog entries(8);
		SteeringLog& log = entries.log;
		Run run;
		run.recipe = acidRecipe(); // A Minor
		run.log = &log;
		run.steer = steerAt({{kPhraseSteps + 10, keyChange(0, Scale::Minor)},
		                     {kPhraseSteps + 20, keyChange(2, Scale::Minor)},
		                     {kPhraseSteps + 30, keyChange(0, Scale::Minor)}});
		Result result = play(run, 40);
		std::vector<Event> keys = only(result.events, EventKind::KeyScale);
		expect(keys.size()).to_equal(size_t{2}); // the starting key, then C on the line
		expect(keys.back().tick).to_equal(stepTick(2 * kPhraseSteps));
		expect(keys.back().keyRoot()).to_equal(uint8_t{0});
		expect(logSize(log)).to_equal(1);
		expect(logAt(log, 0).step).to_equal(2 * kPhraseSteps);
		expect(logAt(log, 0).command.target).to_equal(uint8_t{0});
		expect(result.generator->recipe().keyRoot).to_equal(uint8_t{0});
		expect(result.refusedSteering).to_equal(0U);
	});

	it("lands two key changes before a line as the second alone: one KeyScale, one log entry", _ {
		TestLog entries(8);
		SteeringLog& log = entries.log;
		Run run;
		run.recipe = acidRecipe(); // A Minor
		run.log = &log;
		run.steer = steerAt({{kPhraseSteps + 10, keyChange(0, Scale::Dorian)},
		                     {kPhraseSteps + 20, keyChange(2, Scale::Phrygian)}});
		Result result = play(run, 40);
		std::vector<Event> keys = only(result.events, EventKind::KeyScale);
		expect(keys.size()).to_equal(size_t{2}); // the starting key, then D Phrygian on the line
		expect(keys.back().tick).to_equal(stepTick(2 * kPhraseSteps));
		expect(keys.back().keyRoot()).to_equal(uint8_t{2});
		expect(keys.back().scale).to_equal(Scale::Phrygian);
		expect(logSize(log)).to_equal(1);
		expect(logAt(log, 0).step).to_equal(2 * kPhraseSteps);
		expect(logAt(log, 0).command.target).to_equal(uint8_t{2});
		expect(logAt(log, 0).command.value).to_equal(static_cast<int32_t>(Scale::Phrygian));
		expect(result.generator->recipe().keyRoot).to_equal(uint8_t{2});
		expect(result.generator->recipe().scale).to_equal(Scale::Phrygian);
		expect(result.refusedSteering).to_equal(0U);
	});

	it("shows a key change pending until it lands, and logs it at the step where it lands", _ {
		StepwisePiece<> piece{{.logEntries = 4}};
		piece.push(keyChange(5, Scale::Dorian));
		piece.decideBefore(kPhraseSteps + 1);
		expect(logSize(piece.log)).to_equal(1);
		expect(logAt(piece.log, 0).step).to_equal(0); // step 0 is a phrase line too
		piece.restart();
		piece.decideBefore(1);
		piece.push(keyChange(5, Scale::Dorian));
		expect(piece.generator.keyChangePending()).to_be_false(); // still in the queue
		piece.decideBefore(2);
		expect(piece.generator.keyChangePending()).to_be_true();
		piece.decideBefore(kPhraseSteps + 1);
		expect(piece.generator.keyChangePending()).to_be_false();
		expect(logSize(piece.log)).to_equal(1);
		expect(logAt(piece.log, 0).step).to_equal(kPhraseSteps);
	});

	it("cancels a waiting key change when the key that plays is chosen again, logging nothing", _ {
		TestLog entries(4);
		SteeringLog& log = entries.log;
		Run run;
		run.recipe = acidRecipe(); // A Minor
		run.log = &log;
		run.steer = steerAt({{kPhraseSteps + 10, keyChange(2, Scale::Minor)},
		                     {kPhraseSteps + 20, keyChange(9, Scale::Minor)}});
		Result result = play(run, 40);
		expect(only(result.events, EventKind::KeyScale).size()).to_equal(size_t{1}); // the starting key only
		expect(logSize(log)).to_equal(0);
		expect(result.generator->recipe().keyRoot).to_equal(uint8_t{9});
	});

	it("reads the key ahead: the waiting change's key, or else the key that plays", _ {
		StepwisePiece<> piece; // A Minor
		piece.decideBefore(1);
		expect(piece.generator.keyAhead() == Key{9, Scale::Minor}).to_be_true();
		piece.push(keyChange(2, Scale::Dorian));
		piece.decideBefore(2);
		expect(piece.generator.keyAhead() == Key{2, Scale::Dorian}).to_be_true();
		piece.push(keyChange(9, Scale::Minor)); // the key that plays: cancels the waiting change
		piece.decideBefore(3);
		expect(piece.generator.keyChangePending()).to_be_false();
		expect(piece.generator.keyAhead() == Key{9, Scale::Minor}).to_be_true();
	});

	it("drops an invalid key change unlogged, leaving a valid pending one waiting", _ {
		StepwisePiece<> piece{{.logEntries = 4}};
		piece.decideBefore(1);
		piece.push(keyChange(5, Scale::Dorian));
		piece.push({CommandKind::SetKey, 12, static_cast<int32_t>(Scale::Minor)}); // no such root
		piece.push({CommandKind::SetKey, 0, kNumScales});                         // no such scale
		piece.decideBefore(2);
		expect(piece.generator.keyChangePending()).to_be_true();
		piece.decideBefore(kPhraseSteps + 1);
		expect(logSize(piece.log)).to_equal(1);
		expect(logAt(piece.log, 0).command == keyChange(5, Scale::Dorian)).to_be_true();
		expect(piece.generator.recipe().keyRoot).to_equal(uint8_t{5});
	});

	it("plays the home chord with as many Extensions as Complexity and the genre allow", _ {
		Run plain;
		plain.recipe = acidRecipe();
		plain.recipe.macros.set(Macro::Complexity, 0);
		Chord triad = play(plain, 1).generator->chord();
		expect(triad.size).to_equal(uint8_t{3});
		expect(triad.steps[0]).to_equal(int8_t{0});
		Run rich;
		rich.recipe = acidRecipe();
		rich.recipe.macros.set(Macro::Complexity, kMacroFull);
		Chord ninth = play(rich, 1).generator->chord();
		expect(ninth.size).to_equal(uint8_t{4});
		expect(ninth.steps[0]).to_equal(int8_t{0});
		expect(ninth.steps[3]).to_equal(int8_t{8}); // A Minor i at level 2: R ♭3 ♭7 9
	});
});

CPPSPEC_SPEC(pitch_stream)
