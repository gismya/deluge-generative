# 9. The Arc

Part of the [Generative mode spec](../spec.md). Section numbers are shared across all files.

### 9.1 Sections

The **Arc** is the Generator's movement through **Sections** around the Recipe's macro centre. There are five kinds: **Intro, Groove, Break, Build, Outro**. There are no others in v1, and genres differ through section rules, not new kinds.

- Intro, Groove, Break and Outro are whole phrases long, using the genre's phrase length. A Build is a set number of bars that ends on a phrase line ([§9.3](#93-section-lengths)). A Build shorter than a phrase takes the end of the phrase before it, so the phrase grid never moves.
- **Groove** is home, where the macros sit at the Recipe centre.
- A **Gap** isn't a Section. It is an optional Build ending (none, 1 beat or 1 bar, set by the genre) where the mix cuts out.
- A **Drop** isn't a Section. It is the event where a Build lands back in Groove: everything plays, and effective Energy and Density lift, then decay back to the centre over the genre's Drop decay ([§9.3](#93-section-lengths)). It is also the only place a variant set changes mid-piece: a set that changes at a Drop draws there, and a live switch waiting lands there ([§3.6](03-recipe.md#36-variant-sets)).

### 9.2 Automatic cycle

- The Arc runs on its own: **Groove → Break → Build → Drop → Groove**. A genre may also allow Groove → Build, weighted.
- A Start plays the genre's Intro first ([§13.2](13-perform.md#132-transport-start-and-end)). End plays its Outro ([§13.2](13-perform.md#132-transport-start-and-end)).

### 9.3 Section lengths

- **Groove length** starts from a base `b`, drawn (seeded) from a per-genre phrase range given at Motion 25. Motion scales how fast the Arc moves, not the length directly. The Groove ends at the first phrase line where phrases played × the Groove curve's multiple ≥ `b` ([§3.5](03-recipe.md#35-motion-curves)), in integer math. Phrases played count the one the Groove ends in, so a Groove plays at least one phrase, less the bars a following Build shorter than a phrase takes from it (Build placement, below). The multiple is 1/3 just above Motion 0 and 3 at Motion 50, so a Groove lasts from `b` ÷ 3 to 3 × `b` phrases: Techno's 4–8 is 30–44 s at Motion 50 and 3–6 min at Motion 1. Motion 0 means the Arc never moves on its own. The check reads the live Motion at every phrase line, so a Motion turn takes effect inside a Groove, and turning Motion up after a long low stretch ends the Groove at the next phrase line. When a Build shorter than a phrase follows the Groove, the check is made on the bar line where that Build would start, counting the phrase that Build ends.
- **No separate Arc-eagerness weight.** The genre's Groove range is its eagerness. In Perform, Hold keeps a Section as long as the player wants, so busy parts can play through long Sections.
- **Break length** is drawn from a per-genre range. Motion doesn't scale it.
- **Build length** is in bars: 1, 2, 4, 8, 16 or 32. It must divide the phrase or be a whole multiple of it, so the Drop lands on a phrase line. It is drawn (seeded) from a weighted list in the genre when the Build is scheduled or forced. A list with one entry is a fixed length. Motion doesn't scale it. `buildBarsValid()` checks every length against both rules, and each genre table `static_assert`s it.
- **Build placement.** A Build of a phrase or longer starts on a phrase line. A shorter one takes the last bars of the phrase before the Drop, so it shortens the Section before it: a 1-phrase Break followed by a 4-bar Build in an 8-bar phrase plays 4 bars of Break.
- **Drop decay** is a genre value in phrases, 1 by default. If the next Section starts before the decay ends, the lift stops there and that Section's offsets take over. A harness spec checks that the decay fits in the genre's shortest Groove at Motion 50. **Named exceptions:** Classic Psytrance's 4-phrase decay, so its Lead (gate 31) plays a Drop's first two phrases and leaves on the phrase line (#349, listening round 2 S2; its shortest Groove at Motion 50 is 1 phrase, where the lift stops at the next Section as above; a Psytrance spec shows that cut-off), and Goa trance's 2-phrase decay, so its Lead (gate 29) plays a Drop's first phrase and leaves on the phrase line (#458; its shortest Groove at Motion 50 is 1 phrase, 8 bars before an 8-bar Build).
- **Intro and Outro lengths** are fixed genre values in phrases, 1 by default.
- Example Groove ranges (*tuning*): Techno 4–8, Classic Psytrance 2–4, Goa trance 3–5, Ambient 4–8 phrases.
- Example Build and length values (*tuning*). Build keeps is the same as Break keeps in every genre:

| Genre | Build lengths (bars ×weight) | Build cut | Roll top stage | Drop decay (phrases) | Intro / Outro (phrases) |
|---|---|---|---|---|---|
| Techno | 8 ×2, 16 ×1 | Kick, last 1 bar | 32nds | 1 | 2 / 1 |
| House | 8 ×1 | none (`filter`: the Bass until the last bar, §3.6) | 16ths | 1 | 2 / 1 |
| Dub | 1 | none | 16ths | 1 | 1 / 1 |
| Classic Psytrance (16-bar phrase) | 8 ×2, 16 ×2, 32 ×1 | Kick and Bass, last 4 bars | 32nds | 4 | 2 / 1 |
| Goa trance (16-bar phrase) | 8 ×2, 16 ×1 | Kick and Bass, last 2 bars | 16ths | 2 | 2 / 2 |
| Ambient | 16 | none | no roll | 2 | 2 / 2 |

### 9.4 What the Arc moves

The Arc moves **only effective Energy and effective Density**, as offsets from the Recipe centre per Section kind. Each kind has its own Energy offset and its own Density offset. A genre that doesn't set the Density offset uses its Energy offset.

| Kind | Offset shape |
|---|---|
| Intro | rising curve from low (Density: from the Intro floor, below) |
| Groove | 0 |
| Break | a dip |
| Build | a ramp from the offset at the Build's start (the Break dip, or 0 after Groove → Build) to above the centre |
| Drop (event) | a lift that decays back to 0 over the Drop decay |
| Outro | falling curve (Density: to the Intro floor) |

Energy and Density each ramp from their own offset at the Build's start, so no Build jumps on its first step, whether it follows a Break or a Groove, or is forced during the Intro. So a genre can have a Break that thins but stays loud, or a Build that fills in before it brightens. In the Intro, parts enter through their Density gates as effective Density rises, and in the Outro they leave as it falls.

**Headroom.** Offsets are written as they should play when the centre leaves room for them. Each side of each macro is scaled down only as far as it needs to fit. A positive offset `o` plays as `o × min(room, maxPos) / maxPos`, where `room` = 50 − centre and `maxPos` is the largest positive offset the genre's section rules give that macro (usually the Build's top or the Drop lift). Negative offsets use `room` = centre and the genre's deepest negative offset in the same way. The math is integer and rounds toward zero. Offsets play unchanged wherever they fit, curves keep their shape and only get smaller, and the largest positive offset (`maxPos`, usually the Build's top or the Drop's peak) still reaches exactly 50. The other keeps its ratio to it, so a Drop that lifts above the Build's top still does. At centre 50 the Drop has no lift left, but it still reads as a Drop through the Break dip, the Build, Reset, the Phrase accent and the fresh pattern pick.


**Intro floor.** In an Intro, effective Density rises from the **Intro floor** to the centre, and in an Outro it falls from the centre to the floor. The floor is the lowest Density gate in the roster, so the first part sounds on the Intro's first step and the last part plays through the Outro's final step. A lane's gate counts as the higher of its own and its part's, and lanes and parts without a pool (which only section rules play) are left out, except a Sustain, which has no pool but plays by its gate: an Ambient Intro rises from its Drone's and Pad's 0, so the bells (10) come in about 6 bars in and the Bass (15) about 10, rather than the bells from the first step. A roster with a part or lane gated at 0 has a floor of 0, so nothing changes. If the centre is below the floor, Density stays at the centre through the Intro and the Outro. These Density curves aren't offsets, so headroom scaling doesn't apply to them. Energy's Intro and Outro curves are ordinary offsets.

### 9.5 Section rules

A genre's section rules (slot 9) hold everything else:

- Energy and Density offsets per kind, the Intro and Outro curves and lengths, and the Drop decay ([§9.3](#93-section-lengths)).
- **Break keeps**: which parts and lanes still play in a Break.
- **Build keeps**: which parts and lanes play in a Build, in the same form as Break keeps and by default the same set. It applies to every Build: after a Break, after Groove → Build, forced, and in a transition. The roll lane always plays, and the Riser lane unless the genre's `buildRiser` is false (a Build that rises by its filters alone, House's `filter`). Parts in the set still need their Density gate, so the ramp brings them in one at a time.
- **Build cut**: parts and lanes that stop for the last N bars before the Drop. The default set is Kick, and N = 0 means no cut. The Gap still silences everything at the very end, inside those bars. The roll lane can't be in the cut, and the cut and the Gap are each shorter than the genre's shortest Build and than its phrase, which `genreValid()` checks at compile time: the Arc plan counts a rolling lane as sounding and leaves the cut and the Gap out. Where the cut and the Gap start, the pitched notes they stop get note-offs, as a Rest's do ([§8.7](08-rhythm-and-expression.md#87-fill)); drum and FX tails ring out, so a Riser plays on to the Drop. A genre may turn the cut round (`buildCutLeads`): the set then stops from the Build's first step until its last N bars, and enters there, leading into the Drop (House's `filter` and `nokick` Builds bring the Bass in for their last bar). A leading cut leaves at least one bar and stays under the phrase in every Build length, which `genreValid()` checks too, so the Arc plan, which leaves the cut out, counts its parts as playing over a Build where they play at least its last bar.
- **Build**: the length list ([§9.3](#93-section-lengths)), the roll lane, the roll's top stage and stage fractions ([§8.3](08-rhythm-and-expression.md#83-the-build-roll)), and Gap length.
- Groove and Break length ranges, and the Groove → Build weight.
- **Transition entry**: how the genre wants to be entered in a transition ([§9.7](#97-transitions)), an Arc field (`transitionEntry`). Drop (the default) starts the Regenerate page's TRANSITION on DROP, and Intro on FADE. The page reads the incoming genre's, so a Regenerate on Ambient starts on FADE too, and a Recipe LOAD reads the file genre's. It is only the default: the player may still pick any style.
- **FX lanes.** Riser plays across a Build: the core places one note from the Build's first step to the Drop. A sample Riser shorter than the Build starts late, when the time left to the Drop equals its length, so the file ends on the Drop (pack risers are trimmed to land on it). The time left counts a planned tempo glide: one running when it's timed, or a transition's glide across its Build ([§9.7](#97-transitions)). Under an external clock nothing glides, so it's timed at the master's tempo alone. A change nobody planned once it's timed (a tap, a nudge, an external clock's drift) can move its end a little. A sample Riser longer than the Build would overshoot the Drop, and starting partway into the file isn't built (a Compose note can't do it). So the FX Kit loads a **fallback** beside a sample Riser: the longest pack short Riser shorter than it ([§10.5](10-sounds.md#105-fx-lanes)). In a Build the drawn sample is longer than, the Riser plays the fallback, timed the same way, if it fits; if neither fits, that Build has no Riser. The choice is made once, on the Build's first step, from the time planned to the Drop and the two lengths, with no draw, so Perform, Compose and Capture's replay pick alike wherever they plan the same tempo (a tap or nudge mid-Build can move a choice near the threshold): Compose writes the note on the fallback's row, or writes none. The Riser lane's sound controls, the player's edits to its row and its logged settings move the fallback's row too, so it plays as the lane does. A Build with no Drop ahead (one End cuts short) plays its Riser as placed. A genre's Riser lane may hold Risers longer than its shortest Build, as long as their fallback fits it ([§10.5](10-sounds.md#105-fx-lanes)). A forced Section or a jump that ends the Build before it starts means it never sounds; after it starts, it rings out like any FX note. A mute that lands while it waits doesn't stop it: the core counts it as sounding from the Build's first step, and a mute lets sounding notes play on ([§12.5](12-runtime.md#125-mute-gate-and-note-offs)), as a synth Riser's does. Perform's driver does the timing ([§10.5](10-sounds.md#105-fx-lanes)). A synth Riser holds one note over the Build and sweeps through its own row's sound controls ([§11.4](11-sound-controls.md#114-gestures)). Fall and Impact are one-shots that section rules place at a moment, so they need no special timing: the Fall plays on a Break's first step and the Impact on a Drop. The Fall's note spans the Break, from its first step to the next Section line, as the Riser's spans the Build: a Fall sample of 2 s or more plays in CUT mode ([§10.4](10-sounds.md#104-building-a-kit-in-code)), so a short note would cut it (every genre's Fall reads the 8 s factory Downers, #423). A Fall longer than its Break is still cut at the Break's end. The Fall plays only on a Break's first step and never enters late: if its gate is shut there, or closes and reopens during the Break, it stays silent for the rest of the Break. The Impact's note spans the Drop's phrase, from its first step to the phrase's end or the next Section line if one comes sooner, so its sample or preset plays out (#472). Like the Fall, it plays only on a Drop's first step and never enters late: a gate shut there, or closing and reopening in the phrase, keeps it silent for the rest of the phrase, since a late Impact would land mid-phrase. **Siren** is one held note starting on a Break's first step or on a Drop, lasting a genre-set number of bars (the lane's `heldBars`, 1 up to the phrase, which `genreValid()` checks; Dub: 2, *tuning*), with its pitch sweep from the preset's own LFO. Its release gets a Throw, always on ([§11.4](11-sound-controls.md#114-gestures)). Dub gates it at Density 30, so at its default macros it sounds on Drops, where the lift reaches 33, and whenever the player raises Density. Density gates FX lanes like any lane, and Complexity adds nothing to them. Break and Build keeps never remove them, except a genre's `buildRiser` false, which keeps the Riser out of every Build; the Build cut and the Gap still can. An FX note belongs to the Section that placed it: when a Section line cuts it, as when a forced Groove ends a Build early, it ends there and its tail rings out, never coming back by late entry.
- **Phrase accent.** The genre names one accent lane (usually Crash, maybe Ride or Open hat, or none). The accent is a single hit on that lane on a phrase's first step: always on a Drop, always after a fill that covered the phrase's last step ([§8.7](08-rhythm-and-expression.md#87-fill)), and on other Groove phrase starts with a seeded genre chance at Motion 25 that Motion scales along the fill's curve ([§3.5](03-recipe.md#35-motion-curves)), so accents fade out with the fills at low Motion. It follows the lane's Density gate and Replace pairs like any hit, so a genre may add "Crash replaces Closed hat". The Impact lane on a Drop is a separate rule.
- **Fills.** Automatic fills play only in Groove phrases and the Intro's last phrase, and give way to the Gap and the Build roll ([§8.7](08-rhythm-and-expression.md#87-fill)).
- **Drop-outs.** Drop-outs play only in Groove phrases ([§8.8](08-rhythm-and-expression.md#88-drop-out)). Breaks remain the long thinning.
- **Ambient** uses these rules to swell and recede without a heard drop: a slow, long Build with no Gap, no roll and every Throw switched off ([§11.4](11-sound-controls.md#114-gestures)), and a Drop lift near 0 with a long decay. No Impact lane. Three more rules keep the Drop unheard. Reset has no switch and snaps every gesture offset to 0 on the Drop and the first Groove after an Intro, so Ambient also switches off Close, Wash and Rise on every part: with no gesture offset, Reset has nothing to snap, and the sound moves through the macro layer, drift and Sweeps. And the Build's top offset equals the Drop lift, for Energy and for Density (both +5, *tuning*), so neither falls on the Drop's step and no gate closes on its bar line. Its Pad and Drone hold across Section lines ([§5.2](05-parts-and-lanes.md#52-flavours)), so the Drop's step re-strikes neither unless a pitch changes there; the Break dips (−10 Energy, −15 Density), the Build swells back, and the Drop is a plateau that settles home over 2 phrases. Ambient's identity spec asserts all three. Its transition entry is Intro, so a change into Ambient fades through by default instead of building into a Drop it wouldn't play. Its pads swell by adding voices as Density rises ([§8.1](08-rhythm-and-expression.md#81-onsets-and-density)), not by level.

### 9.6 Force and hold

- **Force** a Section: it starts at the next phrase line. A forced Build draws its length when forced and starts at the earliest bar line still ahead that lets it end on a phrase line, so the Drop lands on one. A 4-bar Build forced in bar 6 of an 8-bar phrase starts at bar 13. Pressing the force again cancels it while queued.
- **Hold** keeps the current Section until released. A held Section plays on at its last step's offsets. A Build always runs to its Drop, which its length places on a phrase line, so a hold pressed during a Build applies to the Groove it lands on.
- Forcing works during a hold: the forced Section plays, then the hold applies wherever the Arc lands.

### 9.7 Transitions

**Genre change, Regenerate and Recipe LOAD** are all played as a **transition**. The player picks one of three styles in the Regenerate page's TRANSITION row ([§13.6](13-perform.md#136-perform-menu)), shown DROP, FADE and CUT:

- **BUILD INTO A DROP**: the outgoing genre plays a Build, and the new roster lands on a **Drop**.
- **FADE THROUGH**: the outgoing genre plays its **Outro**, and the new roster starts with its own **Intro**. The point where one ends and the other begins is the **seam**.
- **HARD CUT AT PHRASE**: no Build and no Outro. The new roster starts in Groove on the next phrase line.

The page starts on the incoming genre's **transition entry**, a section rule ([§9.5](#95-section-rules)): Drop (BUILD INTO A DROP, the default) or Intro (FADE THROUGH). In v1 only Ambient's is Intro, because it never drops. Hard cut is never a default.

A transition plays like this:

1. The incoming roster is preloaded into fresh Outputs in task context while the old genre keeps playing ([§10.7](10-sounds.md#107-when-sounds-load)).
2. Once loading finishes, the outgoing genre plays its Build, placed like a forced Build so that it ends on a phrase line, or its Outro, starting on the next phrase line, with its Close and Wash and with parts leaving through their gates. A slow load delays either by a phrase. A hard cut waits for the next phrase line.
3. The new roster starts on the Drop, at the seam with its Intro, or on the cut line. The new key and scale take effect there.
4. Outgoing parts get **Throw** on their last hit, unless their genre switches Throw off ([§11.4](11-sound-controls.md#114-gestures)), then release. Their Outputs are freed once their tails finish, at most one phrase after the new roster starts ([§12.9](12-runtime.md#129-instances-and-the-transition)).

**Tempo and swing.**

- **Tempo always glides**, so the new tempo arrives where the new roster starts. A short Build glides fast: leaving Dub, whose only Build is a bar, for Psytrance glides 75 → 142 BPM in about 3 s, a deliberate slam; FADE THROUGH is the gentle way. It glides across the Build in BUILD INTO A DROP and across the Outro in FADE THROUGH, whatever the size of the change, so Psytrance into Dub is a Build that slows from 142 to 75. In a hard cut it glides over the Perform **Glide** setting ([§13.3](13-perform.md#133-perform-settings)), timed to end on the cut line. A Glide of Instant jumps on the cut line.
- **Swing switches** on the Drop, the seam or the cut line, in one step. It never glides during a transition, because a swing glide under a Build roll smears the roll. Ordinary swing steering still glides ([§3.4](03-recipe.md#34-steering-grain)).
- Under an external clock the master owns tempo and nothing glides ([§12.7](12-runtime.md#127-tempo-and-swing-glide)).

**Rolling the incoming facts.**

- A **genre change** resets the facts from the new genre (default or roll), rolls the sound picks for the new roster, draws a new seed and resets every take. It keeps the macros.
- **Regenerate** is a genre change to the same genre: rolled facts, every sound pick and the seed are rolled again, every take resets to 0, and the macros are kept. It never picks a sound a part or lane already has, as long as its list has another entry. The Drums kit's machine is rolled by its weights and may stay ([§10.2](10-sounds.md#102-drums-assembled-per-lane)).
- **Key lean.** When a genre change or Regenerate rolls the key, the scale is rolled first from the genre's list. Then every root whose key would share 6 or 7 of its 7 notes with the playing key (the key playing when the preload rolls it) is a **related root**. The related roots split 65% of the root roll (*tuning*) evenly, and the rest is spread evenly over all 12 roots. So A Minor into Dub (Minor only) favours A, D and E Minor. If the genre has a fixed key, the lean doesn't apply. The lean uses the same fresh entropy as every fact roll ([§3.2](03-recipe.md#32-musical-facts)).
- The tempo roll is plain, with no lean towards the playing tempo.
- A **Recipe LOAD** mid-set uses the file's seed, takes, facts and macros instead of rolling, so no lean applies. It offers the same three styles, highlighting the file genre's transition entry, so the file starts at a Drop, an Intro or on a cut line ([§16.5](16-recipe-files.md#165-load)).

Further rules (the full lifecycle, with what each action does meanwhile, is [§12.9](12-runtime.md#129-instances-and-the-transition)):

- A queued change can be cancelled until its Build or Outro starts, or until its cut line for a hard cut. After that, cancelling is refused.
- If the Arc is held, the change still plays its Build or Outro (and the new Intro), and the hold resumes in the new genre's Groove. The hold as it stands at the start step carries over, so a hold pressed or released after the confirm counts.
- The incoming roster always gets **fresh Outputs**, even when a pick matches a playing one. Two rosters fit in memory ([§20](20-budgets.md#20-budgets-and-measured-facts)). They must also get **unique names** before Perform's song can be saved, because two Outputs with the same preset name and folder break clip matching when the song is saved and loaded again. That part is not built yet: Perform's song is never saved until Capture ([§17](17-capture.md)) designs how its Outputs are named.
- Fade through plays the two rosters one after the other, never at once. A crossfade through parallel Outputs is out of scope ([§1.2](01-scope.md#12-out-of-scope-for-v1)).

**Key or scale change on its own** takes effect at the next phrase line, with no Build or Drop. If one is pending when an Arc Drop lands, it takes effect on the Drop.

Sources: [Perform interaction model][t15], [Density as a fourth macro][t24], [Automation][t14], [Sound generation][t13], [Perform control layout][t38], [Recipe files][t40], [Generative pack contents][t42], [Building Generator Kits in code][t28], [Measure memory and load times on a Deluge][t37], [Genre model][t11], [Fill kinds and phrase-end events][t65], [Dub's drop-outs and delay throws][t67], [Build shape and Section lengths][t68], [Arc headroom, gestures per Section, and Motion][t72], [How a transition sounds between two genres][t69], [How Motion scales Groove length, fills and drop-outs][t81].

[t11]: https://github.com/gismya/deluge-generative/issues/11
[t13]: https://github.com/gismya/deluge-generative/issues/13
[t14]: https://github.com/gismya/deluge-generative/issues/14
[t15]: https://github.com/gismya/deluge-generative/issues/15
[t24]: https://github.com/gismya/deluge-generative/issues/24
[t28]: https://github.com/gismya/deluge-generative/issues/28
[t37]: https://github.com/gismya/deluge-generative/issues/37
[t38]: https://github.com/gismya/deluge-generative/issues/38
[t40]: https://github.com/gismya/deluge-generative/issues/40
[t42]: https://github.com/gismya/deluge-generative/issues/42
[t65]: https://github.com/gismya/deluge-generative/issues/65
[t67]: https://github.com/gismya/deluge-generative/issues/67
[t68]: https://github.com/gismya/deluge-generative/issues/68
[t69]: https://github.com/gismya/deluge-generative/issues/69
[t72]: https://github.com/gismya/deluge-generative/issues/72
[t81]: https://github.com/gismya/deluge-generative/issues/81
