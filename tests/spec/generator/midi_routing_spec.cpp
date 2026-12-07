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

// MIDI routing (spec §10.8): part-to-row mapping across every genre's roster, channel conversion, and the card file's
// XML round trip, all-OFF and parse failure cases.

#include "generative/core/genre.h"
#include "generative/core/midi_routing.h"
#include "generative/perform/menu_rows.h"

#include "cppspec.hpp"

#include <array>
#include <cstdio>
#include <string>

using namespace deluge::generative;

namespace {

/// Writes XML as stock XMLSerializer lays it out, matching XmlText in recipe_file_spec.cpp.
class MidiXmlText final : public MidiRoutingWriter {
public:
	MidiXmlText() { text = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"; }
	void openTag(const char* tag) override {
		indents();
		text += "<";
		text += tag;
		depth_++;
	}
	void attribute(const char* name, const char* value) override {
		text += "\n";
		indents();
		text += name;
		text += "=\"";
		text += value;
		text += "\"";
	}
	void endAttributes() override { text += ">\n"; }
	void closeEmptyTag() override {
		text += " />\n";
		depth_--;
	}
	void closeTag(const char* tag) override {
		depth_--;
		indents();
		text += "</";
		text += tag;
		text += ">\n";
	}
	std::string text;

private:
	void indents() { text.append(depth_, '\t'); }
	int32_t depth_ = 0;
};

/// A routing with a distinct channel (1..12) on every row, so each part's route identifies its exact row.
MidiRouting distinctRouting() {
	MidiRouting routing;
	for (int32_t r = 0; r < MidiRouting::kRows; r++) {
		routing.setRow(r, MidiRoute::channel(r + 1));
	}
	return routing;
}

} // namespace

// clang-format off
describe midi_routing("MIDI routing", $ {
	context("MidiRoute channel representation", _ {
		it("defaults to OFF and converts 1..16 to stock 0..15 only through stockChannel()", _ {
			MidiRoute def;
			expect(def.isOff()).to_be_true();
			expect(def.routed()).to_be_false();
			expect(def.uiChannel()).to_equal(uint8_t{0});
			expect(def.stockChannel()).to_equal(int32_t{-1});

			expect(MidiRoute::channel(0).isOff()).to_be_true();
			expect(MidiRoute::channel(-1).isOff()).to_be_true();
			expect(MidiRoute::channel(17).isOff()).to_be_true();

			for (int32_t ch = 1; ch <= 16; ch++) {
				MidiRoute route = MidiRoute::channel(ch);
				expect(route.routed()).to_be_true();
				expect(route.isOff()).to_be_false();
				expect(route.uiChannel()).to_equal(static_cast<uint8_t>(ch));
				expect(route.stockChannel()).to_equal(ch - 1);
			}
		});
	});

	context("row names", _ {
		it("maps all twelve rows round-trip and ignores case on lookup", _ {
			const char* expected[MidiRouting::kRows] = {
			    "drums", "bass", "chords", "pad", "lead", "fx",
			    "drums2", "bass2", "chords2", "pad2", "lead2", "fx2",
			};
			for (int32_t r = 0; r < MidiRouting::kRows; r++) {
				expect(std::string(midiRoutingRowName(r))).to_equal(std::string(expected[r]));
				expect(findMidiRoutingRow(expected[r])).to_equal(r);
			}
			expect(findMidiRoutingRow("DRUMS")).to_equal(int32_t{0});
			expect(findMidiRoutingRow("Pad2")).to_equal(int32_t{9});
			expect(findMidiRoutingRow("FX2")).to_equal(int32_t{11});
			expect(findMidiRoutingRow("")).to_equal(int32_t{-1});
			expect(findMidiRoutingRow("drums3")).to_equal(int32_t{-1});
			expect(findMidiRoutingRow("unknown")).to_equal(int32_t{-1});
			expect(std::string(midiRoutingRowName(-1))).to_equal(std::string(""));
			expect(std::string(midiRoutingRowName(MidiRouting::kRows))).to_equal(std::string(""));
		});
	});

	context("routeFor() and routesFor()", _ {
		it("maps every genre's roster: first of a role takes row 1, duplicate roles take row 2", _ {
			const MidiRouting routing = distinctRouting();

			for (const Genre* genre : allGenres()) {
				std::array<int32_t, kNumRoles> seen = {};
				const PartMidiRoutes snapshot = routing.routesFor(*genre);
				const int32_t count = partCount(*genre);

				for (int32_t p = 0; p < count; p++) {
					const Role role = genre->parts[p].role;
					const int32_t roleIdx = static_cast<int32_t>(role);
					const bool second = seen[roleIdx] >= 1;
					seen[roleIdx]++;

					const int32_t expectedRow = MidiRouting::rowIndex(role, second);
					expect(MidiRouting::rowFor(*genre, p)).to_equal(expectedRow);
					expect(routing.routeFor(*genre, p)).to_equal(MidiRoute::channel(expectedRow + 1));
					expect(snapshot[p]).to_equal(MidiRoute::channel(expectedRow + 1));
				}
				// Slots past the roster are OFF.
				for (int32_t p = count; p < kMaxParts; p++) {
					expect(MidiRouting::rowFor(*genre, p)).to_equal(int32_t{-1});
					expect(routing.routeFor(*genre, p).isOff()).to_be_true();
					expect(snapshot[p].isOff()).to_be_true();
				}
				expect(routing.routeFor(*genre, -1).isOff()).to_be_true();
			}
		});

		it("routes Ambient's second Pad to PAD 2 and Psytrance's second Lead to LEAD 2", _ {
			MidiRouting routing;
			routing.setRow(MidiRouting::rowIndex(Role::Pad, false), MidiRoute::channel(4));
			routing.setRow(MidiRouting::rowIndex(Role::Pad, true), MidiRoute::channel(14));
			routing.setRow(MidiRouting::rowIndex(Role::Lead, false), MidiRoute::channel(5));
			routing.setRow(MidiRouting::rowIndex(Role::Lead, true), MidiRoute::channel(15));
			routing.setRow(MidiRouting::rowIndex(Role::Bass, false), MidiRoute::channel(2));
			routing.setRow(MidiRouting::rowIndex(Role::Bass, true), MidiRoute::channel(12));

			// Ambient: Drums(0), Bass(1), Pad(2), Pad(3), Lead(4), FX(5)
			expect(routing.routeFor(genres::ambient, 2)).to_equal(MidiRoute::channel(4));
			expect(routing.routeFor(genres::ambient, 3)).to_equal(MidiRoute::channel(14));

			// Classic Psytrance: Drums(0), Bass(1), Pad(2), Lead(3), Lead(4), FX(5)
			expect(routing.routeFor(genres::psytranceClassic, 3)).to_equal(MidiRoute::channel(5));
			expect(routing.routeFor(genres::psytranceClassic, 4)).to_equal(MidiRoute::channel(15));

			// Goa Psytrance: second Lead takes LEAD 2 and second Bass takes BASS 2
			int32_t bassSeen = 0;
			int32_t leadSeen = 0;
			for (int32_t p = 0; p < partCount(genres::psytranceGoa); p++) {
				if (genres::psytranceGoa.parts[p].role == Role::Bass) {
					expect(routing.routeFor(genres::psytranceGoa, p))
					    .to_equal(MidiRoute::channel(bassSeen == 0 ? 2 : 12));
					bassSeen++;
				}
				if (genres::psytranceGoa.parts[p].role == Role::Lead) {
					expect(routing.routeFor(genres::psytranceGoa, p))
					    .to_equal(MidiRoute::channel(leadSeen == 0 ? 5 : 15));
					leadSeen++;
				}
			}
			expect(bassSeen).to_equal(int32_t{2});
			expect(leadSeen).to_equal(int32_t{2});
		});

		it("routes a third part of the same role to that role's second row too", _ {
			static constexpr PartSpec kThreeLeads[] = {
			    {.role = Role::Lead, .name = "LEAD A"},
			    {.role = Role::Lead, .name = "LEAD B"},
			    {.role = Role::Lead, .name = "LEAD C"},
			};
			Genre synthetic = genres::technoAcid;
			synthetic.parts = kThreeLeads;

			MidiRouting routing;
			routing.setRow(MidiRouting::rowIndex(Role::Lead, false), MidiRoute::channel(7));
			routing.setRow(MidiRouting::rowIndex(Role::Lead, true), MidiRoute::channel(8));

			expect(routing.routeFor(synthetic, 0)).to_equal(MidiRoute::channel(7));
			expect(routing.routeFor(synthetic, 1)).to_equal(MidiRoute::channel(8));
			expect(routing.routeFor(synthetic, 2)).to_equal(MidiRoute::channel(8));
		});
	});

	context("MIDI OUT row labels (spec §10.8)", _ {
		it("names Acid techno's ACID on BASS, and Goa's ACID on BASS 2 and ARP on LEAD 2", _ {
			std::array<char, 32> names{};
			const int32_t bass = MidiRouting::rowIndex(Role::Bass, false);
			const int32_t bass2 = MidiRouting::rowIndex(Role::Bass, true);
			const int32_t lead2 = MidiRouting::rowIndex(Role::Lead, true);

			midiRowPartNames(genres::technoAcid, bass, names);
			expect(std::string(names.data())).to_equal(std::string("ACID"));
			midiRowPartNames(genres::technoAcid, bass2, names);
			expect(std::string(names.data())).to_equal(std::string(""));

			midiRowPartNames(genres::psytranceGoa, bass, names);
			expect(std::string(names.data())).to_equal(std::string("")); // its part is named BASS
			midiRowPartNames(genres::psytranceGoa, bass2, names);
			expect(std::string(names.data())).to_equal(std::string("ACID"));
			midiRowPartNames(genres::psytranceGoa, lead2, names);
			expect(std::string(names.data())).to_equal(std::string("ARP"));
		});

		it("joins a third part of a role onto the second row, truncates to fit, and is empty out of range", _ {
			static constexpr PartSpec kThreeLeads[] = {
			    {.role = Role::Lead, .name = "LEAD"},
			    {.role = Role::Lead, .name = "ARP"},
			    {.role = Role::Lead, .name = "HOOK"},
			};
			Genre synthetic = genres::technoAcid;
			synthetic.parts = kThreeLeads;
			std::array<char, 32> names{};

			midiRowPartNames(synthetic, MidiRouting::rowIndex(Role::Lead, false), names);
			expect(std::string(names.data())).to_equal(std::string(""));
			midiRowPartNames(synthetic, MidiRouting::rowIndex(Role::Lead, true), names);
			expect(std::string(names.data())).to_equal(std::string("ARP+HOOK"));

			std::array<char, 4> small{};
			midiRowPartNames(synthetic, MidiRouting::rowIndex(Role::Lead, true), small);
			expect(std::string(small.data())).to_equal(std::string("ARP"));

			names[0] = 'x';
			midiRowPartNames(synthetic, -1, names);
			expect(std::string(names.data())).to_equal(std::string(""));
			names[0] = 'x';
			midiRowPartNames(synthetic, MidiRouting::kRows, names);
			expect(std::string(names.data())).to_equal(std::string(""));
		});

		it("fits every genre's row labels, `ROW (NAMES)`, on a menu row before a channel value", _ {
			// The English row names as the OLED draws them; the l10n strings are these in mixed case.
			constexpr const char* kShown[MidiRouting::kRows] = {
			    "DRUMS",   "BASS",   "CHORDS",   "PAD",   "LEAD",   "FX",
			    "DRUMS 2", "BASS 2", "CHORDS 2", "PAD 2", "LEAD 2", "FX 2",
			};
			for (const Genre* genre : allGenres()) {
				for (int32_t r = 0; r < MidiRouting::kRows; r++) {
					std::array<char, 64> names{};
					midiRowPartNames(*genre, r, names);
					std::string label = kShown[r];
					if (names[0] != '\0') {
						label += " (";
						label += names.data();
						label += ")";
					}
					if (static_cast<int32_t>(label.size()) > kMidiRowLabelMaxChars) {
						std::printf("%s: %s\n", genre->name, label.c_str());
					}
					expect(static_cast<int32_t>(label.size()) <= kMidiRowLabelMaxChars).to_be_true();
				}
			}
			// The longest label fits with "OFF", the widest channel value, at its right.
			expect(perform::menuRowFits(kMidiRowLabelMaxChars, 3, false)).to_be_true();
			expect(perform::menuRowFits(kMidiRowLabelMaxChars + 1, 3, false)).to_be_false();
		});
	});

	context("GENERATIVE/MIDI OUT.XML serialization and parsing", _ {
		it("round-trips a sparse routing with one element per non-OFF row", _ {
			MidiRouting original;
			original.setRow(MidiRouting::rowIndex(Role::Drums, false), MidiRoute::channel(10));
			original.setRow(MidiRouting::rowIndex(Role::Bass, false), MidiRoute::channel(1));
			original.setRow(MidiRouting::rowIndex(Role::Pad, true), MidiRoute::channel(16));

			MidiXmlText xml;
			writeMidiRouting(xml, original);

			// Only non-OFF rows are written, ending in kMidiRoutingFileEnd.
			expect(xml.text.find("row=\"drums\"") != std::string::npos).to_be_true();
			expect(xml.text.find("row=\"bass\"") != std::string::npos).to_be_true();
			expect(xml.text.find("row=\"pad2\"") != std::string::npos).to_be_true();
			expect(xml.text.find("row=\"chords\"") == std::string::npos).to_be_true();
			expect(xml.text.ends_with(kMidiRoutingFileEnd)).to_be_true();

			MidiRouting parsed;
			parsed.setRow(0, MidiRoute::channel(5)); // overwritten on parse
			expect(parseMidiRouting(xml.text, parsed)).to_be_true();
			expect(parsed == original).to_be_true();
		});

		it("round-trips all twelve rows", _ {
			MidiRouting original;
			for (int32_t r = 0; r < MidiRouting::kRows; r++) {
				original.setRow(r, MidiRoute::channel(r + 5)); // 5..16
			}
			MidiXmlText xml;
			writeMidiRouting(xml, original);

			MidiRouting parsed;
			expect(parseMidiRouting(xml.text, parsed)).to_be_true();
			expect(parsed == original).to_be_true();
		});

		it("writes a file with no rows when every row is OFF and parses it back as all OFF", _ {
			MidiRouting off;
			MidiXmlText xml;
			writeMidiRouting(xml, off);

			expect(xml.text.find("<route") == std::string::npos).to_be_true();
			expect(xml.text.ends_with(kMidiRoutingFileEnd)).to_be_true();

			MidiRouting parsed = distinctRouting();
			expect(parseMidiRouting(xml.text, parsed)).to_be_true();
			expect(parsed.anyRouted()).to_be_false();
			expect(parsed == off).to_be_true();
		});

		it("accepts a self-closing root, hand-written case, comments and unknown future elements", _ {
			MidiRouting parsed = distinctRouting();
			expect(parseMidiRouting("<midiOut/>", parsed)).to_be_true();
			expect(parsed.anyRouted()).to_be_false();

			const char* handWritten =
			    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
			    "<!-- player routing -->\n"
			    "<midiOut>\n"
			    "  <route row=\"DRUMS\" channel=\"10\"/>\n"
			    "  <future flag=\"1\"/>\n"
			    "  <route row=\"Lead2\" channel=\"3\"></route>\n"
			    "</midiOut>\n";
			expect(parseMidiRouting(handWritten, parsed)).to_be_true();
			expect(parsed.row(MidiRouting::rowIndex(Role::Drums, false))).to_equal(MidiRoute::channel(10));
			expect(parsed.row(MidiRouting::rowIndex(Role::Lead, true))).to_equal(MidiRoute::channel(3));
			expect(parsed.row(MidiRouting::rowIndex(Role::Bass, false)).isOff()).to_be_true();
		});

		it("fails and clears to all OFF on malformed XML, bad rows, bad channels or duplicates", _ {
			const char* badFiles[] = {
			    "",
			    "not xml",
			    "<palette></palette>",
			    "<midiOut><route row=\"drums\" channel=\"10\"/>", // unclosed root
			    "<midiOut><route row=\"drums\" channel=\"10\"/></other>", // mismatched close
			    "<midiOut><route row=\"drums\" channel=\"0\"/></midiOut>",
			    "<midiOut><route row=\"drums\" channel=\"17\"/></midiOut>",
			    "<midiOut><route row=\"drums\" channel=\"-1\"/></midiOut>",
			    "<midiOut><route row=\"drums\" channel=\"abc\"/></midiOut>",
			    "<midiOut><route row=\"drums\" channel=\"\"/></midiOut>",
			    "<midiOut><route row=\"drums\"/></midiOut>",
			    "<midiOut><route channel=\"10\"/></midiOut>",
			    "<midiOut><route row=\"nosuch\" channel=\"10\"/></midiOut>",
			    "<midiOut><route row=\"drums\" channel=\"10\"/><route row=\"DRUMS\" channel=\"2\"/></midiOut>",
			    "<midiOut></midiOut><midiOut></midiOut>",
			};
			for (const char* bad : badFiles) {
				MidiRouting parsed = distinctRouting();
				expect(parseMidiRouting(bad, parsed)).to_be_false();
				expect(parsed.anyRouted()).to_be_false();
			}
		});
	});

	context("Kit lane MIDI notes (spec §10.8)", _ {
		it("maps every Drums lane to the GM drum map and every FX lane to white keys from middle C", _ {
			expect(midiLaneNote(Lane::Kick)).to_equal(int32_t{36});
			expect(midiLaneNote(Lane::Rim)).to_equal(int32_t{37});
			expect(midiLaneNote(Lane::Snare)).to_equal(int32_t{38});
			expect(midiLaneNote(Lane::Clap)).to_equal(int32_t{39});
			expect(midiLaneNote(Lane::ClosedHat)).to_equal(int32_t{42});
			expect(midiLaneNote(Lane::OpenHat)).to_equal(int32_t{46});
			expect(midiLaneNote(Lane::Tom)).to_equal(int32_t{47});
			expect(midiLaneNote(Lane::Crash)).to_equal(int32_t{49});
			expect(midiLaneNote(Lane::Ride)).to_equal(int32_t{51});
			expect(midiLaneNote(Lane::Perc1)).to_equal(int32_t{63});
			expect(midiLaneNote(Lane::Perc2)).to_equal(int32_t{64});
			expect(midiLaneNote(Lane::Riser)).to_equal(int32_t{60});
			expect(midiLaneNote(Lane::Fall)).to_equal(int32_t{62});
			expect(midiLaneNote(Lane::Impact)).to_equal(int32_t{64});
			expect(midiLaneNote(Lane::Siren)).to_equal(int32_t{65});
			expect(midiLaneNote(Lane::None)).to_equal(int32_t{-1});
			for (int32_t i = 0; i < kNumLanes; i++) {
				const int32_t note = midiLaneNote(static_cast<Lane>(i));
				expect(note >= 0 && note <= 127).to_be_true();
			}
		});
	});

	context("sound-control CC map and XML codec (spec §10.8)", _ {
		it("defaults zero-initialized MidiCcMap to 74, 72, 76, 91, 1, 75 and validates 0..119 / OFF", _ {
			MidiCcMap map{};
			expect(map.isDefault()).to_be_true();
			expect(map.cc(SoundControl::Brightness)).to_equal(MidiCc::number(74));
			expect(map.cc(SoundControl::Decay)).to_equal(MidiCc::number(72));
			expect(map.cc(SoundControl::Drive)).to_equal(MidiCc::number(76));
			expect(map.cc(SoundControl::Space)).to_equal(MidiCc::number(91));
			expect(map.cc(SoundControl::Wobble)).to_equal(MidiCc::number(1));
			expect(map.cc(SoundControl::Thin)).to_equal(MidiCc::number(75));

			expect(MidiCc::off().isOff()).to_be_true();
			expect(MidiCc::off().menuValue()).to_equal(int32_t{-1});
			expect(MidiCc::fromMenuValue(-1).isOff()).to_be_true();
			expect(MidiCc::number(-1).isOff()).to_be_true();
			expect(MidiCc::number(120).isOff()).to_be_true();
			for (int32_t n = 0; n <= 119; n++) {
				const MidiCc cc = MidiCc::fromMenuValue(n);
				expect(cc.mapped()).to_be_true();
				expect(cc.ccNumber()).to_equal(static_cast<uint8_t>(n));
				expect(cc.menuValue()).to_equal(n);
			}

			// First mapped control owns a shared CC for Compose/Capture; OFF owns nothing.
			map.set(SoundControl::Decay, MidiCc::number(74));
			map.set(SoundControl::Drive, MidiCc::off());
			expect(map.ownsControl(SoundControl::Brightness)).to_be_true();
			expect(map.ownsControl(SoundControl::Decay)).to_be_false();
			expect(map.ownsControl(SoundControl::Drive)).to_be_false();
			expect(map.ownsControl(SoundControl::Space)).to_be_true();
		});

		it("maps control names round-trip and formats CC numbers 0..119 without stdio", _ {
			const char* expected[kNumSoundControls] = {"brightness", "decay", "drive", "space", "wobble", "thin"};
			for (int32_t c = 0; c < kNumSoundControls; c++) {
				expect(std::string(midiCcControlName(static_cast<SoundControl>(c)))).to_equal(std::string(expected[c]));
				expect(findMidiCcControl(expected[c])).to_equal(c);
			}
			expect(findMidiCcControl("BRIGHTNESS")).to_equal(int32_t{0});
			expect(findMidiCcControl("Thin")).to_equal(int32_t{5});
			expect(findMidiCcControl("unknown")).to_equal(int32_t{-1});

			char buf[4];
			formatMidiCcNumber(0, buf);
			expect(std::string(buf)).to_equal(std::string("0"));
			formatMidiCcNumber(74, buf);
			expect(std::string(buf)).to_equal(std::string("74"));
			formatMidiCcNumber(119, buf);
			expect(std::string(buf)).to_equal(std::string("119"));
		});

		it("keeps old files without <cc> elements readable with default CCs and round-trips edits", _ {
			MidiRouting oldParsed;
			oldParsed.ccs.set(SoundControl::Brightness, MidiCc::off());
			expect(parseMidiRouting("<midiOut><route row=\"bass\" channel=\"2\"/></midiOut>", oldParsed)).to_be_true();
			expect(oldParsed.row(MidiRouting::rowIndex(Role::Bass, false))).to_equal(MidiRoute::channel(2));
			expect(oldParsed.ccs.isDefault()).to_be_true();

			MidiRouting edited;
			edited.setRow(MidiRouting::rowIndex(Role::Bass, false), MidiRoute::channel(2));
			edited.ccs.set(SoundControl::Brightness, MidiCc::number(0));
			edited.ccs.set(SoundControl::Wobble, MidiCc::off());
			edited.ccs.set(SoundControl::Thin, MidiCc::number(119));
			MidiXmlText xml;
			writeMidiRouting(xml, edited);
			expect(xml.text.find("<cc") != std::string::npos).to_be_true();
			expect(xml.text.find("control=\"decay\"") == std::string::npos).to_be_true();
			MidiRouting reparsed;
			expect(parseMidiRouting(xml.text, reparsed)).to_be_true();
			expect(reparsed == edited).to_be_true();

			// Explicit default CC parses cleanly too.
			MidiRouting explicitDef;
			expect(parseMidiRouting("<midiOut><cc control=\"brightness\" number=\"74\"/></midiOut>", explicitDef))
			    .to_be_true();
			expect(explicitDef.ccs.isDefault()).to_be_true();
		});

		it("fails and resets to all OFF + default CCs on invalid <cc> elements", _ {
			const char* badFiles[] = {
			    "<midiOut><cc control=\"brightness\" number=\"120\"/></midiOut>",
			    "<midiOut><cc control=\"brightness\" number=\"-1\"/></midiOut>",
			    "<midiOut><cc control=\"brightness\" number=\"abc\"/></midiOut>",
			    "<midiOut><cc control=\"brightness\" number=\"\"/></midiOut>",
			    "<midiOut><cc control=\"brightness\"/></midiOut>",
			    "<midiOut><cc number=\"74\"/></midiOut>",
			    "<midiOut><cc control=\"nosuch\" number=\"74\"/></midiOut>",
			    "<midiOut><cc control=\"space\" number=\"91\"/><cc control=\"SPACE\" number=\"92\"/></midiOut>",
			};
			for (const char* bad : badFiles) {
				MidiRouting parsed = distinctRouting();
				parsed.ccs.set(SoundControl::Brightness, MidiCc::off());
				expect(parseMidiRouting(bad, parsed)).to_be_false();
				expect(parsed.anyRouted()).to_be_false();
				expect(parsed.ccs.isDefault()).to_be_true();
			}
		});
	});
});
// clang-format on

CPPSPEC_SPEC(midi_routing)
