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

// Perform (spec §13): the root UI while the Generator plays live. It has PLAY and SHIFT+PLAY, the Recipe-level gold
// knobs (F8 = Energy / Density, F8 again = Complexity / Motion; F1–F7 stay stock song FX), the tempo encoder and TAP
// for the Recipe tempo and swing (F4), the sidebar (part mute and solo, force, hold and End, spec §13.5), the OLED
// status line with a SELECT-turn peek at QUEUE and RECIPE, BACK tap to cancel the newest queued action, and the
// leave menu on BACK hold. The SONG grid page is the Arc map, with part focus on its rows and the ARC page on the OLED.
// The CLIP grid page shows the last part focused (spec §13.5): its takes on row 1, FREEZE and NEW SOUND on row 2, and
// its six sound controls as faders on rows 3–8, with the OLED's PART page showing its sound, take and controls. A
// focused part's F7 pressed again puts Thin / Drive on the gold knobs. SYNTH or KIT re-rolls the focused part's sound
// (SHIFT: its previous one), SYNTH on a synth part opening the preset browser and KIT on a Drums or FX part the lane
// list instead, CROSS-SCREEN freezes it, and Y steps through its takes (Y push: key, scale and seed).
// SELECT push opens the Perform menu and SCALE its key and scale editor (spec §13.6), stock menus over Perform; SCALE
// blinks while a key change waits. The KEYBOARD grid page has the four macros as faders (tap = new centre, hold =
// a value that springs back), the phrase position and FILL pads, with the OLED's MACROS page. SHIFT + a main pad, or
// the CLIP page's SOUND EDITOR pad, opens a part's sound editor (the song FX with nothing focused) over Perform, its
// pads still live (spec §13.7).

#pragma once

#include "generative/core/arc_plan.h"
#include "generative/core/genre.h"
#include "generative/core/recipe.h"
#include "generative/core/types.h"
#include "generative/perform/arc_map.h"
#include "generative/perform/clip_page.h"
#include "generative/perform/grid_page.h"
#include "generative/perform/keyboard_page.h"
#include "generative/perform/oled_page.h"
#include "generative/perform/sound_browser.h"
#include "gui/colour/rgb.h"
#include "gui/ui/root_ui.h"
#include "hid/button.h"
#include <cstdint>

class MenuItem;
namespace deluge::generative::firmware {
struct PartOutput;
enum class ReleaseAnswer : uint8_t;
} // namespace deluge::generative::firmware
class ModelStackWithAutoParam;

class PerformView final : public RootUI {
public:
	bool opened() override;
	void focusRegained() override;
	ActionResult buttonAction(deluge::hid::Button b, bool on, bool inCardRoutine) override;
	/// BACK held: the leave menu, while playback continues (spec §13.8).
	ActionResult exitUI() override;
	void modButtonAction(uint8_t whichButton, bool on) override;
	void modEncoderAction(int32_t whichModEncoder, int32_t offset) override;
	ActionResult padAction(int32_t x, int32_t y, int32_t velocity) override;
	/// X turn: scrolls the Arc map over what played and what the Arc plans (spec §13.5).
	ActionResult horizontalEncoderAction(int32_t offset) override;
	/// Y turn: the focused part's take back or forward; forward past the newest makes a new take (spec §13.5).
	ActionResult verticalEncoderAction(int32_t offset, bool inCardRoutine) override;
	/// SHIFT + Y turn: the focused part's octave shift one down or up, with a popup (spec §13.5).
	void octaveTurn(int32_t part, int32_t offset);
	/// A SHIFT + Y or OCTAVES ▸ turn `direction` past `part`'s octave range: shows `BASS OCT -1 LOWEST` (or HIGHEST)
	/// and returns true; the turn is refused. False, and nothing shown, inside the range.
	static bool octaveEdgePopup(int32_t part, int32_t direction);
	/// F4: the tempo encoder while Perform is the root UI, under any overlay too (spec §13.5, §13.7). Turn = Recipe
	/// tempo, SHIFT = swing, TAP held = swing interval, X held = stock sync nudge; LEARN+turn is swallowed. Under an
	/// external clock a tempo turn shows the tempo marked EXT and changes nothing.
	void tempoEncoderAction(int8_t offset, bool encoderButtonPressed, bool shiftButtonPressed);
	/// F4: TAP, from the panel or as a MIDI command: stock counts the taps, and their mean gap, `samplesPerQuarter`,
	/// becomes the Recipe tempo, gliding (spec §13.7). Its caller, stock's tapTempoButtonPress(), calls it only while
	/// Perform is the root UI and no external clock runs; it doesn't check either.
	void tapTempo(uint32_t samplesPerQuarter);
	/// A macro CC on a MIDI-follow channel (CCs 114–117, spec §13.7): steers the macro's centre as a gold knob does,
	/// with stock's MIDI-follow popup when its DISPLAY PARAM setting is on.
	void steerMacroFromMidi(deluge::generative::Macro macro, int32_t units);
	/// SELECT turn: a 4 s peek at QUEUE or RECIPE below the status line (spec §13.5).
	void selectEncoderAction(int8_t offset) override;
	void graphicsRoutine() override;
	void notifyPlaybackBegun() override;
	void playbackEnded() override;
	bool renderMainPads(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                    uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth], bool drawUndefinedArea) override;
	bool renderSidebar(uint32_t whichRows, RGB image[][kDisplayWidth + kSideBarWidth],
	                   uint8_t occupancyMask[][kDisplayWidth + kSideBarWidth]) override;
	void renderOLED(deluge::hid::display::oled_canvas::Canvas& canvas) override;
	UIType getUIType() override { return UIType::GENERATIVE_PERFORM; }

	/// A leave menu choice (spec §13.8): stops, tears Perform down, and Capture builds what `keep` keeps.
	void leave(deluge::generative::perform::LeaveOption keep);
	UIModControllableContext getUIModControllableContext() override { return UIModControllableContext::SONG; }
	bool getAffectEntire() override { return true; }

	/// The part on the gold knobs: the one held, or else the one locked; -1 for the Recipe level (spec §13.5).
	[[nodiscard]] int32_t focusedPart() const { return heldPart_ >= 0 ? heldPart_ : lockedPart_; }
	/// F15 (spec §13.5): while a focused part is on Thin / Drive, or the knobs are on F8's macros (under overlays too,
	/// F16), sets the knob rings to Thin and Drive's params or the macros' centres and returns true: Perform takes the
	/// rings, so stock's own refresh (View::setKnobIndicatorLevels) leaves them.
	bool takeKnobRings();
	/// The last part held or locked, which the CLIP page shows. -1 before any.
	[[nodiscard]] int32_t lastFocusedPart() const { return lastFocusedPart_; }
	/// The part the CLIP page shows: the last part focused, if it is in the playing roster; otherwise -1.
	[[nodiscard]] int32_t shownPart() const;
	/// The preset browser's choice for `part` (spec §13.5): it preloads as a re-roll does, with the working animation,
	/// or is refused with a popup.
	void chooseSound(int32_t part, const deluge::generative::SoundChoice& choice);
	/// The lane list's RE-ROLL ALL: `part`'s new sound, as NEW SOUND (spec §13.5).
	void reRollPart(int32_t part) { soundPress(part, false); }
	/// A lane of the lane list, or its SAMPLE / SYNTH PRESET (spec §13.5): opens the lane browser of `kind` over the
	/// list, on `part`'s `lane`, refused with a re-roll's popups as the preset browser is.
	void openLaneBrowser(int32_t part, deluge::generative::Lane lane, deluge::generative::perform::BrowseKind kind);

private:
	/// Opens a Perform menu over Perform (spec §13.6), stock style, as an overlay: `name` is its test-port name.
	ActionResult openMenu(MenuItem* menu, const char* name, bool inCardRoutine);
	/// SHIFT + main pad (`x`, `y`): the sound editor over Perform (spec §13.7) at the pad's printed param, on `part`'s
	/// Sound (a Kit part's whole Kit) or, with `part` -1, the song FX. Opens it, or moves it there.
	ActionResult openSoundEditorAtPad(int32_t part, int32_t x, int32_t y);
	/// The CLIP page's SOUND EDITOR: the sound editor over Perform at `part`'s root menu (spec §13.7).
	ActionResult openSoundEditorRootMenu(int32_t part);
	/// The two above: `openEditor(clip)` opens the stock editor, with `part`'s clip current (nullptr for the song FX).
	template <typename Open>
	ActionResult openSoundEditor(int32_t part, Open openEditor);
	/// Roster part `part`'s clip, or nullptr: `part` -1 or past the roster, or its Output not built.
	[[nodiscard]] static InstrumentClip* partClip(int32_t part);
	/// Closes a sound editor open on a part whose clip has left the roster (a sound swap, a new roster), once it is on
	/// top (spec §12.9, §13.7). A display reaction: releaseOutput() is what keeps the editor off a freed Output.
	void closeEditorOnRetiredPart();
	/// Closes the sound editor, on top and open on a part whose Output is going, with its test-port event.
	void closeRetiredEditor();
	/// The pump's question before `output` goes to the free job (generative/firmware/pump.h): moves the gold knobs
	/// off it, closes a sound editor open on it if the editor is on top, and answers Held while a UI sits over that
	/// editor.
	deluge::generative::firmware::ReleaseAnswer releaseOutput(const deluge::generative::firmware::PartOutput& output);
	/// Whether the sound editor over Perform is one Perform opened on a Sound or the song FX (openSoundEditor()), not a
	/// Perform menu: its pads stay live, where a menu closes on a pad press (spec §13.6).
	bool editorOpen_ = false;
	/// Every frame, under overlays too: puts back what a stock refresh changed (a menu's setModLedStates and its own
	/// LED setup), writing only LEDs that differ. The page LEDs and CROSS-SCREEN (assertPageLeds()); SCALE blinks while
	/// a key change waits (spec §13.5), F7 while Thin / Drive is on and F8 while Complexity / Motion is.
	void assertLeds();
	/// The RECORD LED from the Capture marks, every frame (spec §13.5).
	void assertRecordLed();
	bool scaleBlinkShown_ = false; ///< The SCALE blink last reported (test builds) or started.
	/// The RECORD LED's Capture state last reported (test builds); the marks last reported (gen_capture).
	uint8_t recordLedShown_ = 0xFF;
	deluge::generative::perform::CaptureStatus captureShown_{.markedPieces = -1};
#if ENABLE_SYSEX_TEST
	char shownPageLeds_[48] = {}; ///< The last gen_page_leds text.
#endif
	/// The grid page (spec §13.5): SONG, CLIP and KEYBOARD switch it; KEYBOARD again flips to stock Performance view.
	using Page = deluge::generative::perform::GridPage;
	/// A punch-in pad on the KEYBOARD page (spec §8.9, §13.5): the 300 ms rule, a tap latching and a second tap or a
	/// hold letting go. `lane` is the Drums lane a LaneMute pad stands for.
	void punchPadAction(deluge::generative::PunchIn punch, deluge::generative::Lane lane, bool on);
	/// Updates the stock OLED popup for a punch-in pad press or release (spec §13.5).
	void showPunchPopup(deluge::generative::PunchIn punch, deluge::generative::Lane lane,
	                    deluge::generative::perform::PunchPopup action);
	/// Clears an active punch-in popup if a general popup is still showing.
	void cancelPunchPopup();
	/// Dismisses punch-in popup ownership and cancels the OLED popup if one was owned (overlays, leave, new roster).
	void dismissPunchPopup();
	/// The Drums part's lanes in its order, as the KEYBOARD page lays its mute pads out; the count, 0 with none.
	int32_t drumLanes(deluge::generative::Lane (&lanes)[deluge::generative::kMaxLanesPerPart]) const;
	/// KEYBOARD's second page (spec §13.5): stock PerformanceView's song FX pads, its layout and logic hosted over
	/// Perform (perform_view_performance.cpp). Loads the layout the first time in an entry.
	void enterPerformancePage();
	/// A main pad on the stock Performance view page, or a release of one pressed there whatever the page is now.
	void performancePadAction(int32_t x, int32_t y, bool on);
	/// Whether main pad (`x`, `y`) was pressed on the stock Performance view page and not let go yet.
	[[nodiscard]] bool performancePadHeld(int32_t x, int32_t y) const { return (stockHeld_[x] >> y & 1) != 0; }
	/// Renders stock PerformanceView's pads into the main pad cache, redrawing the rows that changed. On a press,
	/// and a few times a second for a knob or MIDI turn of a column's param.
	void refreshPerformancePage();
	/// A main pad on the KEYBOARD page (spec §13.5): a macro fader's tap sets its centre and a hold plays its value
	/// until let go; a FILL pad holds FILL.
	void keyboardPadAction(int32_t x, int32_t y, bool on);
	/// Composes the KEYBOARD page (generative/perform/keyboard_page.h: the macro faders, the phrase position, FILL),
	/// turns its cells into colours and redraws the rows that changed. Every frame: the Arc's values move step by
	/// step. Test builds report a changed page as gen_keyboard.
	void refreshKeyboardPage();
	/// A macro fader's pad let go: a tap keeps its value as the centre, a hold springs back (spec §13.5).
	void releaseMacroPad(deluge::generative::Macro macro, int32_t pad);
	/// Lets go of the KEYBOARD pads and SYNC-SCALING an overlay swallowed the releases of.
	void releaseLostHolds();
	/// Whether main pad (`x`, `y`) holds a KEYBOARD fader or FILL.
	[[nodiscard]] bool keyboardPadHeld(int32_t x, int32_t y) const;
	/// A macro's popup, as its gold knob shows it: its name and `units` in points.
	static void showMacroPopup(deluge::generative::Macro macro, int32_t units);
	/// With a part focused: the macro's name, the part's biased value `units` and its bias `bias`, in points
	/// (`ENERGY 38 +13`, spec §13.5).
	static void showBiasPopup(deluge::generative::Macro macro, int32_t units, int32_t bias);
	/// A main pad on the CLIP page (spec §13.5): row 1 queues a take, row 2 is FREEZE, NEW SOUND (SHIFT: the
	/// previous sound) and SOUND EDITOR, and a tap on rows 3–8 sets that control's home.
	ActionResult clipPadAction(int32_t x, int32_t y, bool on);
	/// NEW SOUND, SYNTH or KIT on `part`, with `previous` (SHIFT) its previous sound: the preload starts with the
	/// working animation, or the press is refused with a popup (spec §10.7, §12.10).
	void soundPress(int32_t part, bool previous);
	/// SYNTH on a synth part (spec §13.5): cancels its sound still preloading or waiting, as NEW SOUND does, or else
	/// opens the preset browser on its pick, refused with a re-roll's popups.
	void openPresetBrowser(int32_t part);
	/// KIT on a Drums or FX part (spec §13.5): cancels its sound still preloading or waiting, as NEW SOUND does, or
	/// else opens the lane list, refused with a re-roll's popups.
	void openLaneList(int32_t part);
	/// FREEZE or CROSS-SCREEN on `part`: it freezes or thaws on the next undecided step (spec §6.7).
	void freezePress(int32_t part);
	/// Y push: the key, scale and seed code as a popup (spec §6.5).
	void showKeyAndSeed();
	/// Whether a part is frozen in the piece playing (spec §6.7).
	[[nodiscard]] static bool partFrozen(int32_t part);
	/// Composes the CLIP page (generative/perform/clip_page.h: takes, FREEZE, NEW SOUND and the faders as last read),
	/// turns its cells into colours and redraws the rows that changed. Every frame, so a queued take and a waiting
	/// sound blink. Test builds report a changed page as gen_clip, and with `reportFaders` its faders as gen_faders.
	void refreshClipPage(bool reportFaders = false);
	/// The param `control`'s fader and Thin / Drive knob set on `part` (spec §13.5), built in `memory`; nullptr if the
	/// part has none (an FX part, or a preset that doesn't use the control).
	[[nodiscard]] static ModelStackWithAutoParam* leadParam(int32_t part, deluge::generative::SoundControl control,
	                                                        char* memory);
	using ControlLevel = deluge::generative::perform::ControlLevel;
	/// `part`'s six controls, indexed by SoundControl.
	static void readControls(int32_t part, ControlLevel levels[deluge::generative::kNumSoundControls]);
	/// Reads the CLIP page's part's controls for its faders and the PART page, then redraws the CLIP page.
	void refreshFaders();
	/// Asks to redraw the main pad rows where `pads` differs from what they show.
	void showMainPads(const RGB pads[kDisplayHeight][kDisplayWidth]);
	/// A macro knob's ring level: its macro's centre (spec §13.5).
	[[nodiscard]] int32_t macroRing(int32_t whichModEncoder) const;
	/// A Thin / Drive knob's ring level (0–128): its lead param's value, or 0 where the part has none.
	[[nodiscard]] int32_t thinDriveRing(int32_t whichModEncoder) const;
#if ENABLE_SYSEX_TEST
	/// Test builds: reports whether the knob rings show Thin and Drive while that set is on, or the macros on F8,
	/// overlays included (gen_rings [macros ]ok, or stale if stock's levels came back).
	void checkKnobRings();
	char shownRings_[48] = {}; ///< The last gen_rings text, so only changes are reported.
	char shownFaders_[deluge::generative::perform::kClipTextChars + 1] = {};       ///< The last gen_faders text.
	char shownClip_[deluge::generative::perform::kClipTextChars + 1] = {};         ///< The last gen_clip text.
	char shownKeyboard_[deluge::generative::perform::kKeyboardTextChars + 1] = {}; ///< The last gen_keyboard text.
	char shownPunches_[deluge::generative::perform::kPunchTextChars + 1] = {};     ///< The last gen_punch text.
#endif
	/// A gold knob on the Thin / Drive set: the upper turns Thin's param, the lower Drive's, as stock knobs do.
	void thinDriveTurn(int32_t whichModEncoder, int32_t offset);
	/// Sets a lead param to `knobPos` with the stock popup: as its home (a CLIP fader tap) or as its value (a knob
	/// turn, whose home follows). Either way F3 sees a player edit.
	void setLeadParam(ModelStackWithAutoParam& stack, int32_t knobPos, bool asHome);
	/// A main pad on the SONG page: holding a part's row (rows 1–6) focuses it, a double tap locks it.
	void songPadAction(int32_t y, bool on);
	/// Puts the gold knobs on the focused part's Output, or the song (spec §13.5), and re-asserts the page LEDs.
	void bindKnobs();
	/// A FILL holder (SYNC-SCALING or a KEYBOARD FILL pad) down or up: while any is held, the song's fill mode and
	/// the SYNC-SCALING LED are on, with SHIFT latched as the first goes down (spec §8.7, §13.5).
	void holdFill(int32_t holder, bool on);
	/// Locks `part`'s focus, replacing any other lock, or unlocks it if it is the one locked; a hold ends, and the CLIP
	/// page shows `part`. A double tap's lock, and AFFECT ENTIRE's on the CLIP page (spec §13.5).
	void toggleLock(int32_t part);
	/// Unlocks the locked part, if any: the knobs go back to what is held, or the Recipe level.
	void unlock();
	/// Lets go of a held part row, if any; a locked part stays focused.
	void letGoOfHeldPart();
	/// An overlay that takes the sidebar opens: a held part row and a held End pad let go (spec §13.5).
	void letGoForOverlay();
	/// Forgets the focus, held and locked: on stop, since focus is performance state (spec §13.1).
	void dropFocus();
	/// SONG, CLIP or KEYBOARD lit for the page that's on, AFFECT ENTIRE lit at the Recipe level.
	/// View::setModLedStates (from the stock calls Perform makes) sets them its own way, so every such call is followed
	/// by this (§19).
	void assertPageLeds();
	/// The SONG page's input as it stands.
	[[nodiscard]] deluge::generative::perform::ArcMapInput arcMapInput() const;
	/// Has arc_ work the Arc plan out again if what it depends on changed (spec §2.8), kArcPlanStepsPerFrame steps a
	/// frame. Test builds report each plan done as gen_arcplan.
	void refreshPlan();
	/// The Arc plan's steps a frame (#454): about 0.7 ms on the Deluge, so Psytrance's 16 phrases of 16 bars take 8
	/// frames (120 ms), Techno's 4.
	static constexpr int32_t kArcPlanStepsPerFrame = 512;
	/// Every frame: has arc_ follow the clock, and when something reads the Arc map (the SONG page; in test builds
	/// the gen_arcmap and gen_arcrow texts, on every page) composes it and asks to redraw only the pad rows whose
	/// colours changed (spec §13.5).
	void refreshArcMap();
	/// An Arc map cell's colour now, blinking included.
	[[nodiscard]] RGB arcMapColour(const deluge::generative::perform::ArcMapCell& cell, bool blinkOff) const;

	/// Whether `part` in the playing roster is routed to MIDI (spec §10.8).
	[[nodiscard]] static bool partIsMidi(int32_t part);
	/// Whether the gold knobs are on F8, Perform's macro page.
	[[nodiscard]] bool onMacroPage() const;
	/// The macro a gold knob turns on F8's current set: the upper knob Energy or Complexity, the lower Density or
	/// Motion (spec §13.5).
	[[nodiscard]] deluge::generative::Macro knobMacro(int32_t whichModEncoder) const;
	/// Sets the knob rings for what the knobs turn: Thin / Drive, the macros, or stock's.
	void updateKnobIndicators();
	/// Whether the gold knobs are on a focused part's Thin / Drive set: its F7 pressed again (spec §13.5).
	[[nodiscard]] bool onThinDrivePage() const;
	/// The control a gold knob turns on the Thin / Drive set: the upper Thin, the lower Drive.
	static deluge::generative::SoundControl thinDriveControl(int32_t whichModEncoder);
	void setRecipeTempo(int32_t tempo);
	void showTempo();
	void showSwing();
	/// A pad in the sidebar (spec §13.5): MUTE/LAUNCH rows 1–6 mute or (X held) solo the parts, SHIFT at once;
	/// AUDITION/SECTION rows 1–3 force Groove, Break or Build, row 5 holds, row 8 is End.
	void sidebarPadAction(int32_t x, int32_t y, bool on);
	/// Composes the sidebar (generative/perform/sidebar.h), turns its cells into colours and asks to redraw only the
	/// rows that changed (spec §13.5). Test builds report a changed sidebar as gen_sidebar, unless `report` is false.
	void refreshSidebar(bool report = true);
	/// Forgets a hold on the End pad without arming or cancelling anything.
	void releaseEndPad();
	/// From graphicsRoutine(), every 15 ms: arms End once its pad has been held 0.6 s, while endPadActs(). Not the
	/// shared UI_SPECIFIC timer, which goes to whichever UI is current.
	void checkEndHold();
	/// Whether End's pad acts: only while Perform is on top (spec §13.5). Under an overlay that hands sidebar presses
	/// on (the preset browser, the sound editor) a press doesn't hold End, a hold doesn't arm and a release isn't a
	/// tap, since the overlay may have taken the other half of the press; a release still lets go of the hold, and
	/// focusRegained() lets go of one whose release the overlay kept.
	[[nodiscard]] bool endPadActs() const;
	/// Whether Perform's own screen shows on the OLED: it is the current UI, or every UI over it shows the one
	/// underneath (a context menu such as LEAVE PERFORM?), as doAnyPendingOLEDRendering() draws them.
	[[nodiscard]] static bool screenShows();

	/// The End pad is held, and whether this hold has armed End yet (spec §13.5).
	bool endHeld_ = false;
	bool endArmedThisHold_ = false;
	uint32_t endPressedAt_ = 0; ///< AudioEngine::audioSampleTimer at the press.

	/// BACK went down in this view, and its hold has opened the leave menu since: only a release of a press this view
	/// saw, without a hold, is a tap.
	bool backDown_ = false;
	bool backHeld_ = false;

	/// Part focus (spec §13.5): the part whose row is held, the locked one, -1 for none.
	int32_t heldPart_ = -1;
	/// The column of the pad holding heldPart_'s row: its release ends the hold on any page.
	int32_t heldX_ = -1;
	int32_t lockedPart_ = -1;
	int32_t lastFocusedPart_ = -1;
	/// The last press on a part row, for the double tap: its part and audioSampleTimer.
	int32_t lastTapPart_ = -1;
	uint32_t lastTapAt_ = 0;

	/// X since it went down: turned, or used for a solo or a clock nudge, so its release doesn't return the map to now.
	bool xUsed_ = false;
	/// X went down in this view: only a release of a press this view saw is a tap.
	bool xDown_ = false;
	/// What holds FILL: SYNC-SCALING and the KEYBOARD page's FILL pads, pressed in Perform with their releases not back
	/// here yet. An overlay opened over one may swallow its release, so focusRegained() lets go of those up by then.
	deluge::generative::perform::FillHolds fillHolds_;
	/// The KEYBOARD page's macro faders held, and since when (audioSampleTimer).
	deluge::generative::perform::MacroFaderHolds macroHolds_;
	/// The KEYBOARD page's punch-in pads: which are on, latched or held (spec §13.5).
	deluge::generative::perform::PunchHolds punchHolds_;
	/// Per column, a bit per row (firmware y) of the stock Performance view's pads pressed and not let go: their
	/// releases go to it on any page, as a KEYBOARD pad's do.
	uint8_t stockHeld_[kDisplayWidth] = {};
	/// Stock PerformanceView's layout has been loaded in this entry (enterPerformancePage()).
	bool stockLayoutLoaded_ = false;
	/// Stock's stutter as last logged (spec §17.2).
	bool stutterLogged_ = false;
	/// When the stock Performance view page was last rendered (audioSampleTimer).
	uint32_t performanceAt_ = 0;
	/// soundSwaps.swaps() when the view last reacted to a swap: the gold knobs follow the part's new clip.
	uint32_t seenSwaps_ = 0;
	/// transitions.starts() when the view last reacted to a new roster: it drops the focus.
	uint32_t seenStarts_ = 0;
	/// The restarts seen (PerformAdapter::restarts()): the Arc map goes back to now when one lands.
	uint32_t seenRestarts_ = 0;
	/// What the SONG page keeps between frames (generative/perform/arc_map.h): the Arc plan and the queue as last
	/// worked out, the X scroll and the now column's flash window.
	deluge::generative::perform::ArcMapState arc_;
	/// The main pads as last asked to render, so only changed rows redraw.
	RGB mainPads_[kDisplayHeight][kDisplayWidth] = {};
	/// Main pad redraws asked for since the heard phrase began (test builds report them at each phrase line, spec
	/// §13.5), and that phrase.
	uint32_t mainRedraws_ = 0;
	int32_t redrawsPhrase_ = -1;
	int32_t planSlices_ = 0;      ///< The frames the plan under way has taken so far (gen_arcplan slices=)
	uint32_t planSliceMaxUs_ = 0; ///< and its slowest one (gen_arcplan us=)

	/// The sidebar as last asked to render, per row and column, so only changed rows redraw.
	RGB sidebar_[kDisplayHeight][kSideBarWidth] = {};
	/// The Section last seen playing and its length in phrases, for the status line's count.
	deluge::generative::perform::SectionCount sectionCount_;

	/// F8's two sets: false = Energy / Density, true = Complexity / Motion.
	bool secondMacroSet_ = false;
	/// The part whose F7 was pressed again, so its knobs are on Thin / Drive while it's focused on F7; -1 for none.
	int32_t thinDrivePart_ = -1;
	/// A focused MIDI part on F8 (Part bias, spec §10.8): activeModControllableModelStack stays unbound so knobMode()
	/// is null, and this tracks F8 for that part; -1 when not on F8 or not on a MIDI part.
	int32_t midiMacroPart_ = -1;

	Page page_ = Page::Song;
	/// When the CLIP page's faders were last composed (audioSampleTimer): the live values move with every ramp, so
	/// they are read a few times a second.
	uint32_t fadersAt_ = 0;
	/// The CLIP page's part's controls as refreshFaders() last read them; the PART page draws these.
	ControlLevel faderLevels_[deluge::generative::kNumSoundControls] = {};

	/// The SELECT-turn peek below the status line (spec §13.5), and until when (audioSampleTimer).
	using Peek = deluge::generative::perform::OledPeek;
	Peek peek_ = Peek::None;
	uint32_t peekUntil_ = 0;

	/// What the OLED shows (generative/perform/oled_page.h), composed as text so graphicsRoutine() redraws only on a
	/// change.
	using Screen = deluge::generative::perform::OledScreen;
	/// Fills the OLED's input, composes the screen and applies the blink phase to the ARC page's queued boxes.
	void compose(Screen& screen);
	/// Composes the screen and, if anything changed, redraws the OLED. Test builds report what changed as gen_status,
	/// gen_peek, gen_arcpage, gen_macropage and gen_partpage.
	void refreshScreen();
	Screen screen_;
};

extern PerformView performView;
