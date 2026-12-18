# Extension points a mode like Generative needs

This is input for upstream's 2.0 work (the `next` branch). It lists the edits this fork had to make to stock firmware
files to add Generative mode, groups them into the extension points that would have made those edits unnecessary, and
maps each one to what `next` has today. The bug fixes found along the way are in
[upstream-candidates.md](upstream-candidates.md) and aren't repeated here.

Generative mode is a new root view (Perform) with its own pads, OLED pages and menus. A generator decides each 16th
step inside the audio tick and plays notes and param moves straight into the song's Outputs. A second path (Compose)
writes a normal song with clips and automation. It is built on `v1.3.0`. `next` was read at `8a6cf7f1f` (2026-11-25).

## What we had to touch

Most of the mode lives in new files: `src/deluge/generative/`, the Perform view, its menus and browsers. The edits to
stock files are what this document is about. Leaving out bug fixes and 64-bit and clang portability, they come to:

- 31 `rootUIIsGenerativePerform()` checks in 10 stock files. `playback_handler.cpp` has 9, `midi_follow.cpp` 5,
  `sound_editor.cpp` 4, and `ui.cpp`, `action_logger.cpp`, `encoder_input.cpp`, `buttons.cpp`, `view.cpp` and
  `auto_param.cpp` the rest. Each one is a place where stock code assumes the root view is a clip view and Perform has
  to take the input, block it or redirect it.
- One call into the generator from `Session::doTickForward()`.
- A live param ramp added to `AutoParam`, and a call on every param edit.
- 5 new `UIType` values, an entry combo in `session_view.cpp`, and l10n strings.
- About 26 test-port hooks in 8 files (input injection, render timing, voice culls, task timing, cluster misses), all
  under `ENABLE_SYSEX_TEST`.
- A few private members made public or split out for reuse: `Song::setBPMInner()`, the swing popup, MIDI follow's
  feedback helpers, `ledStates`, the sample browser's preview volume.

Some things needed no core edit, and they are worth keeping as they are. The task scheduler (`addOnceTask` with
`RESOURCE_SD | RESOURCE_SD_ROUTINE`) carried all our card loading as cancellable background jobs. Stock `Submenu` and
`MenuItem` carried every menu. `RootUI::playbackEnded()` told us about stops. The preview voice
(`AudioEngine::previewSample()`) played our browser previews.

## Summary

| # | Extension point | Stock edits it replaces | On `next` today |
|---|---|---|---|
| 1 | A song-level note source on the sequencer tick | `session.cpp` tick hook | Absent. `PluginKind` is instrument and effect only. Note devices are per-chain and planned, not built |
| 2 | The root view owns transport intents | 9 checks in `playback_handler.cpp`, `buttons.cpp`, `encoder_input.cpp` | `GlobalControls` service, fixed behaviour |
| 3 | The root view filters external MIDI | `playback_handler.cpp`, `midi_follow.cpp` | Absent |
| 4 | The root view says where the gold knobs and MIDI follow point | `midi_follow.cpp`, `view.cpp`, `ui.cpp` | `controls::Sink` and `follow.h` are a good base. The target lookup is fixed |
| 5 | Param writes: an observer and a ramp | `auto_param.cpp/.h` | `Sink::write_param` is the single write path. No observer, no ramp |
| 6 | Edit context passed in, not read from "the current Clip" | `song.cpp` getters, 4 checks in `sound_editor.cpp` | `ParamAddress`/`OwnerId` should help. Not yet used by the editor |
| 7 | Stock overlays hosted over a custom root view | `sound_editor.cpp`, `ui.cpp` | Absent |
| 8 | Open registries for views, menus, entry combos, strings | `definitions_cxx.hpp`, `session_view.cpp`, `context_menu.h`, l10n | Fixed tables: `SceneKind` slots, 63 custom menu nodes, closed `MenuAction` and `BrowserId` |
| 9 | Undo policy per mode | `action_logger.cpp` | Planned command and undo gate. No per-mode policy |
| 10 | Songs built and swapped from code | `song.h`, workarounds in our code | Project model planned as the source of truth. No builder or load-into-track API |
| 11 | Reusable browsers | `sample_browser.cpp/.h`, `save_song_ui.cpp` | Descriptor-driven browser, closed `BrowserId` |
| 12 | Scripted control and trace points | 26 test-port hooks, `hid_sysex.cpp` | `./dbt sim --headless` scripts. The sysex dispatch is a fixed switch. Flight recorder planned |

## 1. A song-level note source on the sequencer tick

The generator decides 12 ticks ahead and sends notes, note-offs and param moves straight to each part's Output. It
needs to run once per tick, after the arpeggiators, in the same context as clip playback. Today that is one call in
`Session::doTickForward()`, which also lowers `playbackHandler.swungTicksTilNextEvent` to the generator's next event.

We tried the two obvious alternatives first (ADR 0002 in `docs/adr/`). Writing notes into clips a step ahead means
`NoteVector` inserts inside the audio routine, where `allocMaxSpeed` returns null while its lock is held, and clips
that grow without bound. A per-Output hook like `Output::doTickForwardForArp` runs each part on its own, which breaks
the order between parts: the bass has to hear what the kick decided on the same step.

What would replace the edit:

- A source registered with the sequencer, called once per tick with the swung and unswung tick, returning ticks until
  its next event.
- It sends note-on and note-off to any Output in the song, and param writes (see 5), with no allocation.
- It hears start, stop, restart, a song position pointer, a clock scale change and a tempo change, as events, not by
  polling.
- It runs in arranger playback too. `Arrangement::doTickForward` has no hook, so Perform keeps the song in session
  playback (`lastClipInstanceEnteredStartPos = -1`).

On `next` the planned note devices (`docs/dev/song_topology.md`) sit in one chain in front of one instrument, and
sit in the audio layer, which can't see `project` or `host`. A song-level source that plays several Outputs in a set
order is a different shape. It fits the open "component interface catalog" and the deferred `deluge-seq` library
(`docs/dev/target_architecture.md` §10.3) better than the plugin kinds.

## 2. The root view owns transport intents

Perform changes what PLAY, RECORD, TAP and the tempo encoder do: PLAY always starts from the beginning, X+PLAY is
Perform's restart, SHIFT+PLAY starts in a given section, RECORD marks a piece for Capture instead of recording, TAP and
the tempo encoder set the generator's tempo (with a glide), and under an external clock the clock owns tempo. Every
one of these is a `rootUIIsGenerativePerform()` check inside `PlaybackHandler`, `Buttons::buttonAction()` or the
encoder code. MIDI-learned PLAY and RECORD reach `PlaybackHandler` by another route, so each check had to go where
both routes meet.

Suggestion: turn the buttons, encoders and learned MIDI commands into transport intents (Play, Restart, Record, Tap,
TempoTurn, SongPosition) and offer each to the root scene before the stock handler. The scene claims it or lets stock
run. On `next` this belongs in the `GlobalControls` service.

## 3. The root view filters external MIDI

Perform drops external notes, pitch bend, mod wheel, MPE and aftertouch, because they would play the generator's
Outputs past its note-off table and mute gates. It takes some global MIDI commands (TRANSPOSE moves the generator's
key). Learned params still move. That is 5 checks in `PlaybackHandler`'s MIDI receive functions and 3 in
`midi_follow.cpp`.

Suggestion: a per-message-kind filter the root scene sets (notes, bend, CC to instruments, aftertouch, each global
command), checked once where MIDI comes in.

## 4. The root view says where the knobs point

Stock decides the gold knobs' target from the current Clip, and MIDI follow decides it from the current UI with a
`switch` on `UIType`. Perform has no current Clip: the knobs point at a focused part's Clip, at the song, or at
Perform's own macros, and CCs 114 to 117 steer the macros. The knob rings show Perform's values, and MIDI follow's
feedback sends them. We edited `midi_follow.cpp` (the target, the CC claim, feedback), `view.cpp` (the rings and the
feedback; upstream's #5320 since reads the popup's Output from the knobs too), `ui.cpp` (knobs and mod buttons go to Perform under any overlay), and made
`ledStates` and MIDI follow's feedback helpers public.

On `next`, `ui::controls::Sink::write_param()` is already the single write path for knobs, learned MIDI and MIDI
follow, and `src/ui/controls/follow.h` holds the lookup. Suggestion: let the root scene provide the knob binding (an
owner and param per knob, or a virtual control the scene implements, such as a macro), and use the same binding for
MIDI follow, the rings and feedback. Then no code has to ask which view is showing.

## 5. Param writes: an observer and a ramp

Two changes to `AutoParam`:

- A call on every param edit, from knobs, MIDI, the sound editor and the stock Performance view, so Perform can move
  the "home" of a sound control when the player edits the param it moves. It went into `AutoParam` because that is
  the one place every route passes through.
- `setLiveRamp(target, ticks)`, which glides an integer param to a value over a number of ticks with no automation
  nodes. The generator moves many params every step, and writing through
  `setCurrentValueInResponseToUserInput()` resets the interpolation, and with RECORD armed writes automation nodes.

Suggestion for `Sink::write_param()`: a subscription with the write's source (knob, learned MIDI, follow, menu,
program), and a ramp write that takes a length. Programmatic writes should be told apart from user writes, so they
don't count as edits or land in undo.

## 6. Edit context passed in, not read from the current Clip

Much of stock reads "the current Clip" as global context: `getCurrentInstrumentClip()`, `getCurrentOutput()`,
`getCurrentOutputType()`, the sound editor's model stack, MIDI learn's F page. With no current Clip these dereference
null. We made the getters return null and added `editingClip()` to the sound editor, which is clip-level in a clip
view, or in Perform while the editor is open on a part. Session view gets away with it today because it always has a
current Clip, which is often the wrong one to ask: the gold-knob popup named a CC from the wrong Output.

Suggestion: the sound editor and the menus take their target (owner, param set, clip-level or song-level) from the
scene that opens them, as `ParamAddress` and `OwnerId` already describe a param on `next`. The current Clip then
becomes one scene's way of choosing a target, not a global.

## 7. Stock overlays hosted over a custom root view

Perform opens the stock sound editor and its own menus (stock `Submenu`s opened with `soundEditor.setup(nullptr,
&menu)`), and its pads stay live under them. That needed edits in the sound editor: pads go to the root view unless
they are the editor's shortcuts, SONG and SYNC-SCALING go to Perform, SAVE and LOAD on the Compose screen save and
load our recipe files, and the shortcut overlay and model stack work at song level. `ui.cpp` sends the knobs to the
root view (see 4).

Suggestion: the root scene declares which inputs fall through an overlay to it (pads, some buttons, knobs), and a menu
node can handle SAVE and LOAD. The stock Performance view also lives inside Perform as a page, so a scene that hosts
another scene is a case worth designing for.

## 8. Open registries

Each new kind of thing needed an edit to a fixed list: 5 `UIType` values and their names, SHIFT+SONG in
`SessionView::buttonAction()` to open our menu, a protected `ContextMenu::uiModeAllowsActions()`, and l10n entries in
`strings.h`, `english.json` and `g_english.cpp`. These edits are small, but they are where a fork's rebase conflicts
come from.

`next` keeps the same shape: `SceneKind` slots in a hard-coded table in `src/ui/scenes/registry.cpp`, a limit of 63
custom menu nodes that only grows by editing two constants, closed `MenuAction` and `BrowserId` enums, and the sysex
dispatch switch. Suggestion: a registration point for each, with a reserved range or a registration call that an
out-of-tree feature makes from its own file. Entry combos (a button chord that opens a scene) could be registered the
same way.

## 9. Undo policy per mode

Perform keeps the undo log empty, so no Action holds one of its Outputs while the generator swaps them, and it blocks
revert, which casts the current UI to `TimelineView*`. Both are checks in `action_logger.cpp`. Suggestion: the root
scene states its undo policy (none, stock, or its own). On `next` this would sit at the command and undo gate.

## 10. Songs built and swapped from code

Perform plays a private song that it builds while the user's song is still current, and Compose builds a song and
swaps it in. Doing that on `v1.3.0` meant working around globals:

- Drum, arpeggiator and sidechain constructors take sync defaults from `preLoadedSong` or `currentSong`, not from
  the song they belong to.
- `doSongSwap()` leaves `currentUIMode` and the loading animation set, so every swap has to clear them.
- Loading a preset into a song that isn't current hits `currentSong` in `loadInstrumentFromFile()` (a bug, listed in
  upstream-candidates).
- `Song::setBPMInner()` had to go public to set tempo without writing tempo automation.
- A Sound's patcher works out its levels when its clip becomes active, and a later setup write to a patched param
  doesn't tell it.

Suggestion: a builder for a song that isn't current (add an Output, load a preset into it, set params and tempo) that
reads nothing global, and a swap with stated postconditions. If the project model on `next` is the source of truth,
"load this preset into this owner" as a command would cover most of it.

## 11. Reusable browsers

Perform's preset and lane browsers needed the sample browser's preview volume, which we split out into
`previewVolumeFor()`. The save-song UI needed to offer a song's own name when the song has no file. We wrote our own
`SlotBrowser` for presets, and recipe files (our own file type) have their own load and save UIs.

`next` has a `Descriptor` per browser (extensions, default folder, an accept hook), which is the right shape.
Suggestion: open `BrowserId` so a feature adds a descriptor of its own, and give the descriptor a preview hook.

## 12. Scripted control and trace points

We test every change in delugemu and on the Deluge with the same scripts, over a sysex test port. The hooks it needed
are spread over 8 stock files:

- Input injection. `readButtonsAndPads()` takes injected pad and button edges through the same path as the PIC's, and
  the encoder code takes injected turns. Doing it there means a script presses exactly what a hand would.
- State queries and command dispatch through `hid_sysex.cpp`, and UI names in non-debug builds.
- Trace points: render time per audio window, the output ring's margin, voice culls, time per scheduler task and per
  UI timer, and sample cluster misses. These find underrun culprits on hardware.

`next` has `./dbt sim --headless` with pad, button, encoder and MIDI steps, and plans a flight recorder and
command-script tests. Suggestion: the same script language on the device over sysex, a registration call for sysex
commands, and named trace points compiled into test builds. Then one script runs in the emulator, in CI and on
hardware, and a feature adds its own test commands without editing the dispatch.

## Already covered on `next`

Our host build (deluge-engine) needed an allocator query in `String::set()`, 64-bit pointer hygiene, and clang
fixes. `next`'s host platform (`src/platform/host`) and its allocator crate cover that ground, so we don't propose
anything there. The individual fixes are in upstream-candidates.
