// Convert to mono (storage/audio/mono_converter, model/song/song_sample_holders, the menus' items): what needs no card.
// Writing the mono file does, so it's the emulator's to check; here, with Samples made in memory as the audio file
// manager makes them (no clusters: nothing is read), the song's holders repointed to the mono copy, the checks Replace
// file makes on what's in memory, and the menu items' relevance and permissions.
#include "CppUTest/TestHarness.h"
#include "firmware_host.h"
#include "gui/context_menu/confirm_convert_to_mono.h"
#include "gui/menu_item/audio_clip/convert_to_mono.h"
#include "gui/menu_item/horizontal_menu_group.h"
#include "gui/menu_item/multi_range.h"
#include "gui/menu_item/sample/convert_to_mono.h"
#include "gui/menu_item/submenu.h"
#include "gui/menu_item/submenu/actual_source.h"
#include "gui/ui/menus.h"
#include "gui/ui/sound_editor.h"
#include "gui/ui/ui.h"
#include "gui/views/instrument_clip_view.h"
#include "gui/views/view.h"
#include "hid/button.h"
#include "hid/buttons.h"
#include "instruments.h"
#include "memory/general_memory_allocator.h"
#include "model/sample/sample.h"
#include "model/settings/runtime_feature_settings.h"
#include "model/song/song_sample_holders.h"
#include "storage/audio/audio_file_manager.h"
#include "storage/audio/mono_converter.h"
#include "storage/multi_range/multisample_range.h"
#include <algorithm>
#include <array>
#include <initializer_list>
#include <new>
#include <string_view>
#include <utility>

// OSC 1's page and its MONO item, which menus.cpp defines without declaring
namespace deluge::gui {
// NOLINTBEGIN(readability-identifier-naming,cppcoreguidelines-avoid-non-const-global-variables)
extern menu_item::submenu::ActualSource source0Menu;
extern menu_item::sample::ConvertToMono sample0ConvertToMonoMenu;
// NOLINTEND(readability-identifier-naming,cppcoreguidelines-avoid-non-const-global-variables)
} // namespace deluge::gui

namespace mono_converter = deluge::mono_converter;
namespace song_sample_holders = deluge::song_sample_holders;
using deluge::gui::MenuItem;
using deluge::gui::menu_item::multiRangeMenu;
using deluge::gui::menu_item::Submenu;
namespace audio_clip_item = deluge::gui::menu_item::audio_clip;
namespace sample_item = deluge::gui::menu_item::sample;

namespace {
constexpr uint32_t kFrames = 1000;

// A Sample in the audio file manager's list, as loading a file puts one there (AudioFileManager::
// getAudioFileFromFilename()), but with no clusters: nothing reads the card. Holds a reason of the test's for as long
// as it's there, which is longer than the song that holds it: make it before the song (Instruments).
class InMemorySample {
public:
	explicit InMemorySample(char const* path, int32_t channels = 2, char const* readFrom = nullptr) {
		void* memory = GeneralMemoryAllocator::get().allocStealable<AudioFile>(sizeof(Sample));
		CHECK(memory != nullptr);
		// NOLINTNEXTLINE(cppcoreguidelines-owning-memory): the audio file manager's, freed by deleting it from there
		sample = new (memory) Sample;
		sample->addReason();
		// What Sample::initialize() sets, with no clusters (it inserts at least one)
		sample->unloadable = false;
		sample->unplayable = false;
		CHECK(sample->filePath.set(path) == Error::NONE);
		if (readFrom != nullptr) {
			CHECK(sample->loadedFromAlternatePath.set(readFrom) == Error::NONE);
		}
		sample->numChannels = channels;
		sample->byteDepth = 2;
		sample->sampleRate = 44100;
		sample->lengthInSamples = kFrames;
		sample->audioDataStartPosBytes = 44;
		sample->audioDataLengthBytes = kFrames * 2 * channels;
		CHECK(audioFileManager.audioFiles.insertElement(sample) == Error::NONE);
	}
	// Deleted with the test's reason still on it: an AudioFile left with none goes in the allocator's queue of memory
	// it can steal, which the tests don't build
	~InMemorySample() { audioFileManager.deleteUnusedAudioFileFromMemoryIndexUnknown(*sample); }
	InMemorySample(const InMemorySample&) = delete;
	InMemorySample& operator=(const InMemorySample&) = delete;
	InMemorySample(InMemorySample&&) = delete;
	InMemorySample& operator=(InMemorySample&&) = delete;

	Sample* sample = nullptr;
};

void hold(SampleHolder& holder, Sample& sample, uint32_t start = 0, uint32_t end = kFrames) {
	holder.filePath.set(&sample.filePath);
	holder.startPos = start;
	holder.endPos = end;
	holder.setAudioFile(&sample, false, false);
}

// The oscillator's first zone, an oscillator of type SAMPLE as the sample browser leaves it
MultisampleRange& sampleZone(Sound& sound, int32_t source = 0) {
	sound.sources[source].setOscType(OscType::SAMPLE);
	auto* zone = static_cast<MultisampleRange*>(sound.sources[source].getOrCreateFirstRange());
	CHECK(zone != nullptr);
	return *zone;
}

// The oscillator's two zones, up to note 60 and above, as a multisample's. Taken after both are made: the array of
// zones moves its elements when one is inserted.
std::pair<MultisampleRange*, MultisampleRange*> twoZones(Sound& sound, int32_t source = 0) {
	sampleZone(sound, source).topNote = 60;
	auto& ranges = sound.sources[source].ranges;
	CHECK(ranges.insertMultiRange(1) != nullptr);
	return {static_cast<MultisampleRange*>(ranges.getElement(0)), static_cast<MultisampleRange*>(ranges.getElement(1))};
}

// A variant slot (1 to 3) of a zone, as loading a file into a slot's FILE makes it
SampleHolderForVoice& variantSlot(MultisampleRange& zone, uint8_t slot) {
	SampleHolderForVoice* holder = zone.ensureAlternateHolder(slot - 1);
	CHECK(holder != nullptr);
	zone.rrCount = std::max(zone.rrCount, slot);
	return *holder;
}

bool holds(SampleHolder const& holder, Sample& sample) {
	return holder.audioFile == &sample && std::string_view(holder.filePath.get()) == sample.filePath.get();
}

// The sound editor as it is with no menu open
void closeSoundEditor() {
	firmware_host::showNoUI();
	soundEditor.currentSound = nullptr;
	soundEditor.currentModControllable = nullptr;
	soundEditor.currentParamManager = nullptr;
	soundEditor.currentSource = nullptr;
	soundEditor.currentSourceIndex = 0;
	soundEditor.currentMultiRange = nullptr;
	soundEditor.menuItemNavigationRecord[0] = nullptr;
	soundEditor.navigationDepth = 0;
	multiRangeMenu.menuItemHeadingTo = nullptr;
}

// The sound editor on a synth or a kit row, as SHIFT + a pad of its oscillator's opens it: no zone held
void editSound(Sound& sound, int32_t source) {
	soundEditor.currentSound = &sound;
	soundEditor.currentModControllable = &sound;
	soundEditor.setCurrentSource(source);
	soundEditor.currentMultiRange = nullptr;
}
} // namespace

TEST_GROUP(ConvertToMonoTests){void teardown() override{closeSoundEditor();
}
}
;

// Every holder of the stereo Sample in the song gets the mono one, with its markers: an audio clip's, a synth's zones
// and variant slots, a kit row's, an oscillator switched from SAMPLE to SAW (which keeps its zones), and a hibernating
// synth's (kept by the song while no clip uses it). A holder of another Sample stays.
TEST(ConvertToMonoTests, RepointGivesEveryHolderOfTheSampleTheMonoOne) {
	InMemorySample stereo("SAMPLES/TAKES/ST.WAV");
	InMemorySample mono("SAMPLES/TAKES/ST_MONO.WAV", 1);
	InMemorySample other("SAMPLES/TAKES/OTHER.WAV");
	Instruments world;
	Song& song = *world.song;

	hold(world.audio_clip->sampleHolder, *stereo.sample, 100, 900);
	auto [lowerZone, upperZone] = twoZones(*world.synth);
	MultisampleRange& lower = *lowerZone;
	MultisampleRange& upper = *upperZone;
	hold(lower.sampleHolder, *stereo.sample, 200, 800);
	hold(upper.sampleHolder, *other.sample);
	hold(variantSlot(upper, 1), *stereo.sample, 300, 700);
	MultisampleRange& switchedOff = sampleZone(*world.synth, 1);
	hold(switchedOff.sampleHolder, *stereo.sample);
	world.synth->sources[1].setOscType(OscType::SAW);
	hold(sampleZone(*world.drum).sampleHolder, *stereo.sample);

	ParamManagerForTimeline params;
	auto* hibernating = static_cast<SoundInstrument*>(StorageManager::createNewInstrument(OutputType::SYNTH, &params));
	CHECK(hibernating != nullptr);
	hibernating->setupAsBlankSynth(&params);
	song.backUpParamManager(hibernating, nullptr, &params, true);
	song.addOutput(hibernating);
	song.moveInstrumentToHibernationList(hibernating);
	MultisampleRange& asleep = sampleZone(*hibernating);
	hold(asleep.sampleHolder, *stereo.sample);

	song_sample_holders::repoint(song, *stereo.sample, *mono.sample);

	CHECK(holds(world.audio_clip->sampleHolder, *mono.sample));
	CHECK_EQUAL(100, world.audio_clip->sampleHolder.startPos);
	CHECK_EQUAL(900, world.audio_clip->sampleHolder.endPos);
	CHECK(holds(lower.sampleHolder, *mono.sample));
	CHECK_EQUAL(200, lower.sampleHolder.startPos);
	CHECK_EQUAL(800, lower.sampleHolder.endPos);
	CHECK(holds(upper.sampleHolder, *other.sample));
	CHECK(holds(*upper.getVariantHolder(1), *mono.sample));
	CHECK_EQUAL(300, upper.getVariantHolder(1)->startPos);
	CHECK(holds(switchedOff.sampleHolder, *mono.sample));
	CHECK(
	    holds(static_cast<MultisampleRange*>(world.drum->sources[0].ranges.getElement(0))->sampleHolder, *mono.sample));
	CHECK(holds(asleep.sampleHolder, *mono.sample));
	// Nothing holds the stereo Sample but the test
	CHECK_EQUAL(1, stereo.sample->numReasonsToBeLoaded);
}

// A holder whose file wasn't loaded (no Sample), naming the stereo file, gets the mono file's name too
TEST(ConvertToMonoTests, RepointRenamesAHolderNamingTheFileWithoutItsSample) {
	InMemorySample stereo("SAMPLES/TAKES/ST.WAV");
	InMemorySample mono("SAMPLES/TAKES/ST_MONO.WAV", 1);
	Instruments world;
	MultisampleRange& zone = sampleZone(*world.synth);
	CHECK(zone.sampleHolder.filePath.set("samples/takes/st.wav") == Error::NONE);

	song_sample_holders::repoint(*world.song, *stereo.sample, *mono.sample);

	CHECK(zone.sampleHolder.audioFile == nullptr);
	STRCMP_EQUAL("SAMPLES/TAKES/ST_MONO.WAV", zone.sampleHolder.filePath.get());
	CHECK(world.synth->editedByUser);
}

// New file: each synth and kit whose file changed no longer matches its preset, so it's marked edited (and kept,
// hibernating, if its clip changes preset). One that didn't hold the Sample isn't.
TEST(ConvertToMonoTests, NewFileMarksEachInstrumentItChangesEdited) {
	InMemorySample stereo("SAMPLES/TAKES/ST.WAV");
	InMemorySample mono("SAMPLES/TAKES/ST_MONO.WAV", 1);
	InMemorySample other("SAMPLES/TAKES/OTHER.WAV");
	Instruments world;
	hold(sampleZone(*world.synth).sampleHolder, *other.sample);
	hold(sampleZone(*world.drum).sampleHolder, *stereo.sample);

	song_sample_holders::repoint(*world.song, *stereo.sample, *mono.sample);

	CHECK(world.kit->editedByUser);
	CHECK_FALSE(world.synth->editedByUser);
}

// Replace file: the mono Sample has the original's name, so the preset on the card already plays it: nothing is marked
// edited, whatever case the holder names the file in
TEST(ConvertToMonoTests, ReplaceFileMarksNothingEdited) {
	InMemorySample stereo("SAMPLES/TAKES/ST.WAV");
	InMemorySample mono("SAMPLES/TAKES/ST.WAV", 1);
	Instruments world;
	hold(sampleZone(*world.synth).sampleHolder, *stereo.sample);
	MultisampleRange& drumZone = sampleZone(*world.drum);
	hold(drumZone.sampleHolder, *stereo.sample);
	CHECK(drumZone.sampleHolder.filePath.set("samples/takes/St.wav") == Error::NONE);

	song_sample_holders::repoint(*world.song, *stereo.sample, *mono.sample);

	CHECK(static_cast<MultisampleRange*>(world.synth->sources[0].ranges.getElement(0))->sampleHolder.audioFile
	      == mono.sample);
	CHECK(drumZone.sampleHolder.audioFile == mono.sample);
	CHECK_FALSE(world.synth->editedByUser);
	CHECK_FALSE(world.kit->editedByUser);
}

// Replace file refuses when another Sample reads the file it would replace. A song saved with its media collected
// reads its files from its own folder (loadedFromAlternatePath), so either Sample may be the one converted: the one
// naming the copy, or the one reading it as its alternate.
TEST(ConvertToMonoTests, ASampleReadingTheSameFileByAnotherNameIsFound) {
	char const* copy = "SONGS/SONG/TAKES_KICK.WAV";
	InMemorySample collected("SAMPLES/TAKES/KICK.WAV", 2, copy); // The song's own, read from its folder
	InMemorySample direct(copy);                                 // Loaded from the browser, by the copy's name

	CHECK(mono_converter::isLoadedTwice(copy, *collected.sample));
	CHECK(mono_converter::isLoadedTwice(copy, *direct.sample));
	CHECK(mono_converter::isLoadedTwice("songs/song/takes_kick.wav", *direct.sample));
}

// A Sample named as the file but read from elsewhere doesn't read it; nor does one of another file
TEST(ConvertToMonoTests, ASampleOnlyNamedAsTheFileIsNotFound) {
	InMemorySample original("SAMPLES/TAKES/KICK.WAV");
	InMemorySample collected("SAMPLES/TAKES/KICK.WAV", 2, "SONGS/SONG/TAKES_KICK.WAV");
	InMemorySample other("SAMPLES/TAKES/SNARE.WAV");

	CHECK_FALSE(mono_converter::isLoadedTwice("SAMPLES/TAKES/KICK.WAV", *original.sample));
	CHECK_FALSE(mono_converter::isLoadedTwice("SAMPLES/TAKES/SNARE.WAV", *other.sample));
}

// A recording being written to the file reads it too
TEST(ConvertToMonoTests, ARecordingWrittenToTheFileIsFound) {
	InMemorySample original("SAMPLES/CLIPS/REC_001.WAV");
	InMemorySample recording("SAMPLES/CLIPS/REC_002.WAV");
	CHECK(recording.sample->tempFilePathForRecording.set("SAMPLES/CLIPS/REC_001.WAV") == Error::NONE);

	CHECK(mono_converter::isLoadedTwice("SAMPLES/CLIPS/REC_001.WAV", *original.sample));
}

// Only a loaded stereo Sample whose length is known can be converted; an unsaved recording's file can't be replaced
TEST(ConvertToMonoTests, WhatCanBeConvertedAndReplaced) {
	InMemorySample stereo("SAMPLES/ST.WAV");
	InMemorySample mono("SAMPLES/MONO.WAV", 1);
	CHECK(mono_converter::isConvertible(stereo.sample));
	CHECK_FALSE(mono_converter::isConvertible(mono.sample));
	CHECK_FALSE(mono_converter::isConvertible(nullptr));

	stereo.sample->audioDataLengthBytes = Sample::kLengthUnknown;
	CHECK_FALSE(mono_converter::isConvertible(stereo.sample));
	stereo.sample->audioDataLengthBytes = kFrames * 4;
	stereo.sample->unloadable = true;
	CHECK_FALSE(mono_converter::isConvertible(stereo.sample));
	stereo.sample->unloadable = false;

	CHECK(mono_converter::canReplaceOriginal(*stereo.sample));
	CHECK(stereo.sample->tempFilePathForRecording.set("SAMPLES/CLIPS/TEMP/REC_001.WAV") == Error::NONE);
	CHECK_FALSE(mono_converter::canReplaceOriginal(*stereo.sample));
}

// The oscillator's item is there while any of its zones is stereo, and not on an oscillator using variants (each slot
// has its own) or in an audio clip
TEST(ConvertToMonoTests, TheOscillatorsItemIsThereWhileAZoneIsStereo) {
	InMemorySample stereo("SAMPLES/ST.WAV");
	InMemorySample mono("SAMPLES/MONO.WAV", 1);
	Instruments world;
	world.song->setCurrentClip(world.synth_clip);
	sample_item::ConvertToMono item{l10n::String::STRING_FOR_CONVERT_TO_MONO, l10n::String::STRING_FOR_MAKE_MONO, 0};
	auto [lower, upper] = twoZones(*world.synth);
	hold(lower->sampleHolder, *mono.sample);
	CHECK_FALSE(item.isRelevant(world.synth, 0));

	hold(upper->sampleHolder, *stereo.sample);
	CHECK(item.isRelevant(world.synth, 0));

	hold(variantSlot(*lower, 1), *stereo.sample);
	CHECK_FALSE(item.isRelevant(world.synth, 0));

	world.song->setCurrentClip(world.audio_clip);
	CHECK_FALSE(item.isRelevant(world.synth, 0));
}

// The audio clip's item is there while the clip's sample is stereo
TEST(ConvertToMonoTests, TheAudioClipsItemIsThereWhileItsSampleIsStereo) {
	InMemorySample stereo("SAMPLES/ST.WAV");
	InMemorySample mono("SAMPLES/MONO.WAV", 1);
	Instruments world;
	world.song->setCurrentClip(world.audio_clip);
	audio_clip_item::ConvertToMono item{l10n::String::STRING_FOR_CONVERT_TO_MONO, l10n::String::STRING_FOR_MAKE_MONO};
	CHECK_FALSE(item.isRelevant(world.audio, 0));
	hold(world.audio_clip->sampleHolder, *stereo.sample);
	CHECK(item.isRelevant(world.audio, 0));
	hold(world.audio_clip->sampleHolder, *mono.sample);
	CHECK_FALSE(item.isRelevant(world.audio, 0));
}

// Entered as a picker (the audio clip's, a list's, the 7SEG's), SELECT checks again that nothing plays before it asks
// to confirm: playback may have started since the picker opened
TEST(ConvertToMonoTests, SelectOnTheModeRefusesWhilePlaying) {
	InMemorySample stereo("SAMPLES/ST.WAV");
	Instruments world;
	world.song->setCurrentClip(world.audio_clip);
	hold(world.audio_clip->sampleHolder, *stereo.sample);
	audio_clip_item::ConvertToMono item{l10n::String::STRING_FOR_CONVERT_TO_MONO, l10n::String::STRING_FOR_MAKE_MONO};
	firmware_host::popupTextShown().clear();
	{
		firmware_host::Playing playing(*world.song);
		CHECK(item.selectButtonPress() == NO_NAVIGATION);
	}
	STRCMP_EQUAL("Stop playback first", firmware_host::popupTextShown().c_str());
	CHECK(deluge::gui::getCurrentUI() != &deluge::gui::context_menu::getConfirmConvertToMono());
}

// OSC 2's item asks for one of OSC 2's zones, whichever oscillator the sound editor was on: a column press enters the
// zone picker without asking the item's source, and the picker shows the sound editor's. The item sets it as its page
// closes for the picker (parentMenuClosed()), not when it's only asked whether it can begin, which changes nothing.
TEST(ConvertToMonoTests, OSC2sItemPicksAZoneOfOSC2) {
	InMemorySample lower("SAMPLES/LO.WAV");
	InMemorySample higher("SAMPLES/HI.WAV");
	Instruments world;
	world.song->setCurrentClip(world.synth_clip);
	auto [lowerZone, upperZone] = twoZones(*world.synth, 1);
	hold(lowerZone->sampleHolder, *lower.sample);
	hold(upperZone->sampleHolder, *higher.sample);
	sample_item::ConvertToMono item{l10n::String::STRING_FOR_CONVERT_TO_MONO, l10n::String::STRING_FOR_MAKE_MONO, 1};
	editSound(*world.synth, 0); // OSC 1, a SAW
	CHECK_EQUAL(0, world.synth->sources[0].ranges.getNumElements());

	MenuPermission permission = item.checkPermissionToBeginSession(world.synth, 1, &soundEditor.currentMultiRange);
	CHECK(permission == MenuPermission::MUST_SELECT_RANGE);
	CHECK_EQUAL(0, soundEditor.currentSourceIndex);

	// The page closes for the picker, as a column press opens it (HorizontalMenu::handleItemAction())
	soundEditor.currentMultiRange = nullptr;
	multiRangeMenu.menuItemHeadingTo = &item;
	item.parentMenuClosed();

	CHECK_EQUAL(1, soundEditor.currentSourceIndex);
	CHECK(soundEditor.currentSource == &world.synth->sources[1]);
	CHECK(soundEditor.currentMultiRange == nullptr);
	CHECK_EQUAL(0, world.synth->sources[0].ranges.getNumElements()); // OSC 1 wasn't given a zone
}

// Highlighting OSC 1's item, as CROSS SCREEN onto its page does, keeps the zone held on OSC 2 (picked for another
// column there)
TEST(ConvertToMonoTests, HighlightingTheItemKeepsAnotherOscillatorsZone) {
	InMemorySample lower("SAMPLES/LO.WAV");
	InMemorySample higher("SAMPLES/HI.WAV");
	Instruments world;
	world.song->setCurrentClip(world.synth_clip);
	auto [lower1, upper1] = twoZones(*world.synth, 0);
	hold(lower1->sampleHolder, *lower.sample);
	hold(upper1->sampleHolder, *higher.sample);
	auto [lower2, upper2] = twoZones(*world.synth, 1);
	hold(lower2->sampleHolder, *lower.sample);
	hold(upper2->sampleHolder, *higher.sample);
	sample_item::ConvertToMono item{l10n::String::STRING_FOR_CONVERT_TO_MONO, l10n::String::STRING_FOR_MAKE_MONO, 0};
	editSound(*world.synth, 1);
	soundEditor.currentMultiRange = upper2;

	MenuPermission permission = item.checkPermissionToBeginSession(world.synth, 0, &soundEditor.currentMultiRange);

	CHECK(permission == MenuPermission::MUST_SELECT_RANGE);
	CHECK_EQUAL(1, soundEditor.currentSourceIndex);
	CHECK(soundEditor.currentMultiRange == upper2);
}

namespace {
using deluge::gui::soundEditorRootMenu;
using deluge::gui::source0Menu;
using deluge::gui::sourceMenuGroup;
using deluge::gui::menu_item::HorizontalMenu;
// NOLINTNEXTLINE(cppcoreguidelines-interfaces-global-init): the menus' items, made before main()
MenuItem* const kPicker = &multiRangeMenu;
MenuItem* const kItem = &deluge::gui::sample0ConvertToMonoMenu;

void press(deluge::hid::Button button) {
	Buttons::buttonAction(button, true, false);
	Buttons::buttonAction(button, false, false);
}

// The synth's OSC 1 with two zones, the lower mono and the upper as given, in the sound editor opened in its clip,
// holding the upper zone, its levels `record` (the last shown), as converting OSC 1's last stereo zone (MONO, on the
// last level or on a page there) found them, reached in a list or on horizontal menu pages. Then MONO says it's
// converted, and BACK is pressed. Returns where BACK goes: the menu then shown, nullptr if it left the sound editor.
class BackAfterConverting {
public:
	BackAfterConverting(bool horizontalMenus, Sample& upperSample) {
		world_.song->setCurrentClip(world_.synth_clip);
		auto [lower, upper] = twoZones(*world_.synth);
		hold(lower->sampleHolder, *mono_.sample);
		hold(upper->sampleHolder, upperSample);
		upper_ = upper;
		deluge::gui::setRootUILowLevel(&instrumentClipView);
		view.setActiveModControllableTimelineCounter(world_.synth_clip);
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::HorizontalMenus,
		                           horizontalMenus ? RuntimeFeatureStateToggle::On : RuntimeFeatureStateToggle::Off);
	}
	BackAfterConverting(const BackAfterConverting&) = delete;
	BackAfterConverting& operator=(const BackAfterConverting&) = delete;
	BackAfterConverting(BackAfterConverting&&) = delete;
	BackAfterConverting& operator=(BackAfterConverting&&) = delete;
	~BackAfterConverting() {
		for (int32_t i = 0; i < 8 && deluge::gui::getCurrentUI() == &soundEditor; ++i) {
			press(deluge::hid::button::BACK);
		}
		runtimeFeatureSettings.set(RuntimeFeatureSettingType::HorizontalMenus, horizontalMenus_);
		view.setActiveModControllableTimelineCounter(nullptr);
		world_.song->setCurrentClip(nullptr);
	}

	MenuItem* back(std::initializer_list<MenuItem*> record) {
		press(deluge::hid::button::SELECT_ENC); // Opens the sound editor
		CHECK(deluge::gui::getCurrentUI() == &soundEditor);
		soundEditor.setCurrentSource(0);
		soundEditor.currentMultiRange = upper_;
		std::ranges::copy(record, soundEditor.menuItemNavigationRecord);
		soundEditor.navigationDepth = record.size() - 1;
		multiRangeMenu.menuItemHeadingTo = kItem;
		soundEditor.getCurrentMenuItem()->beginSession(nullptr);

		static_cast<deluge::gui::menu_item::ConvertToMono*>(kItem)->converted();
		press(deluge::hid::button::BACK);

		return (deluge::gui::getCurrentUI() == &soundEditor) ? soundEditor.getCurrentMenuItem() : nullptr;
	}

private:
	InMemorySample mono_{"SAMPLES/MONO.WAV", 1};
	Instruments world_;
	MultisampleRange* upper_ = nullptr;
	uint32_t horizontalMenus_ = runtimeFeatureSettings.get(RuntimeFeatureSettingType::HorizontalMenus);
};
} // namespace

// Once the last stereo zone is converted, the zone pickers that led to the item are left out of the way back, which
// goes on as if the zone had been held all along. In a list (Horizontal Menus off, or the 7SEG), BACK from the item
// goes to the list it was entered from.
TEST(ConvertToMonoTests, AfterTheLastZoneBackFromTheItemGoesToItsList) {
	InMemorySample upper("SAMPLES/UP.WAV", 1);
	BackAfterConverting converting(false, *upper.sample);
	CHECK(converting.back({&soundEditorRootMenu, &source0Menu, kPicker, kItem}) == &source0Menu);
}

// In place, opened from the clip view (SHIFT + a pad of the oscillator's): its page, the zone picker and its page
// again become the page; BACK leaves the sound editor
TEST(ConvertToMonoTests, AfterTheLastZoneBackFromThePageLeaves) {
	InMemorySample upper("SAMPLES/UP.WAV", 1);
	BackAfterConverting converting(true, *upper.sample);
	CHECK(converting.back({&sourceMenuGroup, kPicker, &sourceMenuGroup}) == nullptr);
}

// The oscillator's page entered from the SOUND list: a zone picked there leads to the group of pages holding the item,
// not the page entered. BACK goes from the group to that page.
TEST(ConvertToMonoTests, AfterTheLastZoneBackFromTheGroupGoesToThePageEntered) {
	InMemorySample upper("SAMPLES/UP.WAV", 1);
	BackAfterConverting converting(true, *upper.sample);
	CHECK(converting.back({&soundEditorRootMenu, &source0Menu, kPicker, &sourceMenuGroup}) == &source0Menu);
}

// A shortcut pad (OSC 1's TRANSPOSE) opens the zone picker first, at the root: a zone picked there for another column,
// then MONO's own picker. Both go; BACK leaves the sound editor.
TEST(ConvertToMonoTests, AfterTheLastZoneBackLeavesWhenAPickerWasTheRoot) {
	InMemorySample upper("SAMPLES/UP.WAV", 1);
	BackAfterConverting converting(true, *upper.sample);
	CHECK(converting.back({kPicker, &sourceMenuGroup}) == nullptr);
}

TEST(ConvertToMonoTests, AfterTheLastZoneBackLeavesWhenPickersWereStacked) {
	InMemorySample upper("SAMPLES/UP.WAV", 1);
	BackAfterConverting converting(true, *upper.sample);
	CHECK(converting.back({kPicker, &sourceMenuGroup, kPicker, &sourceMenuGroup}) == nullptr);
}

// While a zone is still stereo, the way back keeps the zone picker, for converting it next
TEST(ConvertToMonoTests, WhileAZoneIsStereoBackGoesToTheZonePicker) {
	InMemorySample upper("SAMPLES/UP.WAV");
	BackAfterConverting converting(false, *upper.sample);
	CHECK(converting.back({&soundEditorRootMenu, &source0Menu, kPicker, kItem}) == kPicker);
	CHECK(multiRangeMenu.menuItemHeadingTo == kItem);
}
