// Goa trance (spec §4.5, #458): a subgenre of Psytrance, seven parts (Drums, Bass, Drone, Lead, Arp, Acid, FX),
// Phrygian Dominant (2:1) and Phrygian, 138–148 BPM, flatter Arc with one-layer-per-8-bar-block Intro entries, short
// Builds with a 2-bar cut and 16th snare roll, small Drop lift, moving rolling Bass, 909 kit first, and a 7th ACID
// Loop part outside arplead under both Arp and Lead.

#include "core_walk.h"
#include "fake_card.h"
#include "generative/core/palette.h"
#include "generative/core/sound_settings.h"
#include "generative/core/variants.h"
#include "harness.h"
#include "palette_helpers.h"
#include "stream_helpers.h"

#include "cppspec.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

using namespace harness;

namespace {

const Genre& goaGenre = genres::psytranceGoa;

constexpr int32_t kDrumsPart = 0;
constexpr int32_t kBassPart = 1;
constexpr int32_t kDronePart = 2;
constexpr int32_t kLeadPart = 3;
constexpr int32_t kArpPart = 4;
constexpr int32_t kAcidPart = 5;
constexpr int32_t kFxPart = 6;

constexpr int32_t kPhraseSteps = 16 * kStepsPerBar;

int32_t stepAt(const Event& e) {
	return e.tick / kTicksPerStep;
}

/// `recipe` with every variant set pinned to its first variant (the genre as written).
Recipe asWritten(const Recipe& recipe) {
	return withVariants(
	    recipe, {"figure=sequence", "break=arp", "arplead=dropboth", "lead=drops", "accents=anywhere", "hats=closed"});
}

} // namespace

// clang-format off
describe goa("Goa trance", $ {
	it("is a Psytrance subgenre with identity, parent, 7-part roster and Goa palette (spec §4.4, §4.5, #458)", _ {
		expect(std::string(goaGenre.name)).to_equal(std::string("psytrance-goa"));
		expect(std::string(goaGenre.oledName)).to_equal(std::string("GOA TRANCE"));
		expect(std::string(goaGenre.shortName)).to_equal(std::string("GOA"));
		expect(goaGenre.version).to_equal(1);
		expect(findGenre("psytrance-goa") == &goaGenre).to_be_true();
		expect(goaGenre.parent != nullptr).to_be_true();
		expect(goaGenre.parent == genres::psytranceClassic.parent).to_be_true();
		expect(goaGenre.palette == &genres::psytranceGoaPalette).to_be_true();
		expect(partCount(goaGenre)).to_equal(7);

		const std::vector<std::tuple<Role, Flavour, std::string>> roster = {
		    {Role::Drums, Flavour::None, "DRUMS"},  {Role::Bass, Flavour::Loop, "BASS"},
		    {Role::Pad, Flavour::Sustain, "DRONE"}, {Role::Lead, Flavour::Loop, "LEAD"},
		    {Role::Lead, Flavour::Loop, "ARP"},     {Role::Bass, Flavour::Loop, "ACID"},
		    {Role::FX, Flavour::None, "FX"}};
		for (size_t p = 0; p < roster.size(); p++) {
			const PartSpec& part = goaGenre.parts[p];
			expect(part.role == std::get<0>(roster[p])).to_be_true();
			expect(part.flavour == std::get<1>(roster[p])).to_be_true();
			expect(std::string(part.name)).to_equal(std::get<2>(roster[p]));
		}
	});

	it("rolls 138–148 BPM and Phrygian Dominant (weighted higher) or Phrygian, never Harmonic Minor", _ {
		expect(goaGenre.facts.tempoLowBpm).to_equal(138);
		expect(goaGenre.facts.tempoHighBpm).to_equal(148);
		expect(goaGenre.facts.swingLow).to_equal(int8_t{0});
		expect(goaGenre.facts.swingHigh).to_equal(int8_t{0});
		int32_t phrygDom = 0;
		int32_t phrygian = 0;
		for (uint32_t entropy = 0; entropy < 300; entropy++) {
			const Recipe recipe = newRecipe(goaGenre, entropy);
			expect(recipe.tempo).to_be_between(13800, 14800);
			expect(recipe.scale == Scale::PhrygianDominant || recipe.scale == Scale::Phrygian).to_be_true();
			phrygDom += recipe.scale == Scale::PhrygianDominant ? 1 : 0;
			phrygian += recipe.scale == Scale::Phrygian ? 1 : 0;
		}
		expect(phrygDom).to_be_greater_than(phrygian);
		expect(phrygian).to_be_greater_than(50);
	});

	it("brings layers into the 32-bar Intro one per 8-bar block by staggered Density gates", _ {
		// Intro ramps linearly 0→25 over 32 bars: Drone+Drums bar 0 (gate 0), Bass bar 8 (gate 6), Acid bar 16
		// (gate 12), Arp+OpenHat bar 24 (gate 18).
		const Recipe recipe = asWritten(newRecipe(goaGenre, 1));
		const Walked walked = walk(recipe, 1, 2 * kPhraseSteps, {}, false);
		auto firstBarOf = [&](int32_t part) {
			for (const Event& e : walked.noteOns) {
				if (e.part == part) {
					return stepAt(e) / kStepsPerBar;
				}
			}
			return -1;
		};
		expect(firstBarOf(kDrumsPart)).to_equal(0);
		expect(firstBarOf(kDronePart)).to_equal(0);
		expect(firstBarOf(kBassPart)).to_equal(8);
		expect(firstBarOf(kAcidPart)).to_equal(16);
		expect(firstBarOf(kArpPart)).to_equal(24);
	});

	it("plays a moving rolling Bass that avoids the Kick, keeps & anchors on root, and uses a 24-tick gate", _ {
		expect(goaGenre.parts[kBassPart].loop.gateTicks).to_equal(uint8_t{24});
		expect(goaGenre.parts[kBassPart].loop.rootOnAnchors).to_be_true();
		std::set<int32_t> intervals;
		int32_t anchorCount = 0;
		for (uint32_t seed = 1; seed <= 12; seed++) {
			Recipe recipe = asWritten(newRecipe(goaGenre, seed));
			recipe.scale = Scale::PhrygianDominant;
			recipe.keyRoot = 0;
			const Walked walked = walk(recipe, seed, 2 * kPhraseSteps, {}, true);
			std::set<int32_t> kickSteps;
			for (const Event& e : walked.noteOns) {
				if (e.part == kDrumsPart && e.lane == Lane::Kick) {
					kickSteps.insert(stepAt(e));
				}
			}
			for (const Event& e : walked.noteOns) {
				if (e.part != kBassPart) {
					continue;
				}
				const int32_t step = stepAt(e);
				expect(kickSteps.count(step)).to_equal(size_t{0});
				const int32_t pc = e.pitch % 12;
				intervals.insert(pc);
				if (step % 4 == 2) {
					expect(pc).to_equal(0); // & anchors stay on the root
					anchorCount++;
				}
			}
		}
		expect(anchorCount).to_be_greater_than(100);
		// Phrygian Dominant: root (0), ♭2 (1), 5th (7), ♭7 (10).
		expect(intervals.count(0)).to_equal(size_t{1});
		expect(intervals.count(1)).to_equal(size_t{1});
		expect(intervals.count(7)).to_equal(size_t{1});
		expect(intervals.count(10)).to_equal(size_t{1});
	});

	it("plays the 7th ACID part with slides and accents through Grooves and Drops, outside arplead", _ {
		expect(goaGenre.parts[kAcidPart].yield.part).to_equal(int8_t{-1});
		expect(goaGenre.parts[kAcidPart].loop.slide.at(0)).to_equal(120);
		expect(goaGenre.parts[kAcidPart].loop.slide.at(kMacroFull)).to_equal(280);
		expect(goaGenre.parts[kAcidPart].loop.draws.accent).to_equal(int16_t{250});

		int32_t grooveNotes = 0;
		int32_t dropNotes = 0;
		int32_t overlaps = 0;
		int32_t underTurnsWithLead = 0;
		for (uint32_t seed = 1; seed <= 8; seed++) {
			Recipe recipe = withVariants(newRecipe(goaGenre, seed),
			                             {"figure=sequence", "break=arp", "arplead=turns", "lead=drops",
			                              "accents=anywhere", "hats=closed"});
			recipe.macros.set(Macro::Motion, macroPoints(40));
			const Walked walked = walk(recipe, seed, 8 * kPhraseSteps, {}, true);
			std::set<int32_t> leadBars;
			for (const Event& e : walked.noteOns) {
				if (e.part == kLeadPart) {
					leadBars.insert(stepAt(e) / kStepsPerBar);
				}
			}
			bool inDrop = false;
			std::map<int32_t, bool> barInDrop;
			for (size_t n = 0; n < walked.steps.size(); n++) {
				if (walked.steps[n].sectionStart) {
					inDrop = walked.steps[n].drop;
				}
				if (n % kStepsPerBar == 0) {
					barInDrop[static_cast<int32_t>(n / kStepsPerBar)] =
					    inDrop && walked.steps[n].section == SectionKind::Groove;
				}
			}
			int32_t soundingAcid = 0;
			for (const Event& e : walked.notes) {
				if (e.part != kAcidPart) {
					continue;
				}
				if (e.kind == EventKind::NoteOn) {
					if (soundingAcid > 0) {
						overlaps++; // a slide overlaps the next note's onset (spec §8.6)
					}
					soundingAcid++;
					const int32_t bar = stepAt(e) / kStepsPerBar;
					const SectionKind sec = walked.steps[std::min<size_t>(stepAt(e), walked.steps.size() - 1)].section;
					if (sec == SectionKind::Groove) {
						grooveNotes++;
						if (barInDrop[bar]) {
							dropNotes++;
						}
						if (leadBars.count(bar)) {
							underTurnsWithLead++;
						}
					}
				}
				else if (e.kind == EventKind::NoteOff && soundingAcid > 0) {
					soundingAcid--;
				}
			}
		}
		expect(grooveNotes).to_be_greater_than(100);
		expect(dropNotes).to_be_greater_than(50);
		expect(overlaps).to_be_greater_than(10);
		expect(underTurnsWithLead).to_be_greater_than(20); // ACID plays under Lead even when arplead=turns
	});

	it("has a flatter Arc: short Builds (8/16 bars), 16th snare roll, small +4 Drop lift, drumless Break, 2-phrase Outro", _ {
		expect(goaGenre.arc.introPhrases).to_equal(uint8_t{2});
		expect(goaGenre.arc.outroPhrases).to_equal(uint8_t{2});
		expect(goaGenre.arc.groovePhrases.low).to_equal(int16_t{3});
		expect(goaGenre.arc.groovePhrases.high).to_equal(int16_t{5});
		expect(goaGenre.arc.grooveToBuild).to_equal(int16_t{700});
		expect(goaGenre.arc.buildCutBars).to_equal(uint8_t{2});
		expect(goaGenre.arc.dropLiftEnergy).to_equal(macroPoints(4));
		expect(goaGenre.arc.dropDecayPhrases).to_equal(uint8_t{2});
		expect(goaGenre.arc.roll.top == RollStage::Sixteenth).to_be_true();
		expect(goaGenre.arc.breakKeeps.lanes).to_equal(uint16_t{0}); // no drums in Break
		expect(goaGenre.arc.buildBars.size()).to_equal(size_t{2});
		expect(goaGenre.arc.buildBars[0].bars).to_equal(uint8_t{8});
		expect(goaGenre.arc.buildBars[1].bars).to_equal(uint8_t{16});

		// Lead opens on a Drop (25+4 = 29 >= 29) and plays the Drop's first phrase.
		int32_t leadDropNotes = 0;
		for (uint32_t seed = 1; seed <= 6; seed++) {
			Recipe recipe = asWritten(newRecipe(goaGenre, seed));
			recipe.macros.set(Macro::Motion, macroPoints(40));
			const Walked walked = walk(recipe, seed, 8 * kPhraseSteps, {}, true);
			for (const Event& e : walked.noteOns) {
				if (e.part == kLeadPart) {
					leadDropNotes++;
				}
			}
		}
		expect(leadDropNotes).to_be_greater_than(20);
	});

	it("rolls the 909 kit first (3:1 over the Psy set) and loads every pitched part from the card and pack", _ {
		FakeCard card = harness::factoryCardWithPack();
		int32_t kit909 = 0;
		int32_t kitPsy = 0;
		for (uint32_t entropy = 0; entropy < 200; entropy++) {
			SoundPicks picks;
			rollSounds(goaGenre, *goaGenre.palette, picks, entropy, card);
			for (int32_t p = 1; p < kFxPart; p++) {
				expect(picks.part[p].empty()).to_be_false();
			}
			const std::string kick = picks.lane[static_cast<int32_t>(Lane::Kick)].c_str();
			if (kick.find("909") != std::string::npos) {
				kit909++;
			}
			else if (kick.find("PSYKICK") != std::string::npos) {
				kitPsy++;
			}
		}
		expect(kit909).to_be_greater_than(kitPsy * 2);
		expect(kitPsy).to_be_greater_than(20);
	});

	it("loses no events and evicts no notes at every corner of the macros and scales", _ {
		const harness::Lost lost = harness::lostAtEveryCorner(goaGenre, goaGenre.facts.scales);
		expect(lost.dropped).to_equal(0);
		expect(lost.evicted).to_equal(0);
	});
});

CPPSPEC_SPEC(goa)
