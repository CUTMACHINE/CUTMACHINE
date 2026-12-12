// DC3 -- docs/roadmap/DECOUPAGE-2026-10.md, step 5. What the window's menus
// decide (MenuRules.h): which of the two histories Cmd+Z and Cmd+Shift+Z
// take, the shot a cut splits, the shot a grade is copied from, and the
// colour input the selected media read as. Until DC3 they were written in
// the window, each rule twice (the menu item's validation and its handler).
// Portable: no AppKit, no FFmpeg.

#include "MenuRules.h"

#include "MediaPanelModel.h"

#include <cstdint>
#include <iostream>
#include <optional>
#include <string>
#include <vector>

#include "TestSupport.h"

namespace {

using namespace ui::menu_rules;

const Ulid kRush = "01K61000000000000000000001";
const Ulid kSoundRush = "01K61000000000000000000002";
const Ulid kUnprobed = "01K61000000000000000000003";
const Ulid kShot = "01K61000000000000000000020";
const Ulid kSecondShot = "01K61000000000000000000021";
const Ulid kSound = "01K61000000000000000000022";

LibraryMedia Media(const Ulid& id, bool video, bool probed) {
    LibraryMedia media;
    media.id = id;
    media.path = id + ".mov";
    media.filename = id + ".mov";
    media.has_video = video;
    media.has_audio = true;
    media.codec = video ? "h264" : "pcm_s16le";
    media.width = video ? 64 : 0;
    media.height = video ? 36 : 0;
    media.rate = {25, 1};
    media.duration = {500, 25};
    media.audio_rate = 48000;
    media.audio_channels = 2;
    media.metadata_complete = probed;
    return media;
}

// Two shots on V1, [0, 4 s) and [4 s, 6 s), and a sound on A1 from a rush
// with no picture. A third rush is not probed yet.
Document MenuDocument() {
    Document document;
    document.sequence.frame_rate = {25, 1};
    document.library = {Media(kRush, true, true),
                        Media(kSoundRush, false, true),
                        Media(kUnprobed, true, false)};
    document.sources = {{kRush, kRush + ".mov", {25, 1}, {500, 25}},
                        {kSoundRush, kSoundRush + ".mov", {25, 1}, {500, 25}}};
    DocumentClip shot;
    shot.id = kShot;
    shot.source_id = kRush;
    shot.source_in = {0, 25};
    shot.duration = {100, 25};
    shot.timeline_in = {0, 25};
    shot.include_audio = false;
    DocumentClip second = shot;
    second.id = kSecondShot;
    second.timeline_in = {100, 25};
    second.duration = {50, 25};
    DocumentClip sound = shot;
    sound.id = kSound;
    sound.source_id = kSoundRush;
    sound.include_audio = true;
    document.sequence.tracks = {
        {"01K61000000000000000000010", "video", 0, {shot, second}},
        {"01K61000000000000000000011", "audio", 1, {sound}},
    };
    return document;
}

}  // namespace

int main() {
    Test("an undo takes the history last edited while it has an entry", [] {
        Check(UndoHistory(History::Timeline, 3, 2) == History::Timeline,
              "the timeline last edited, with entries: the timeline");
        Check(UndoHistory(History::Project, 3, 2) == History::Project,
              "the project last edited, with entries: the project");
        Check(UndoHistory(History::Project, 3, 0) == History::Timeline,
              "the project last edited but empty: the timeline");
        Check(UndoHistory(History::Timeline, 0, 2) == History::Project,
              "the timeline last edited but empty: the project");
        Check(!UndoHistory(History::Timeline, 0, 0) &&
                  !UndoHistory(History::Project, 0, 0),
              "neither has an entry: nothing to undo, the item greyed");
    });

    Test("a redo follows the same rule over the entries undone", [] {
        Check(RedoHistory(History::Timeline, 1, 1) == History::Timeline,
              "the timeline last edited: its redo first");
        Check(RedoHistory(History::Project, 1, 1) == History::Project,
              "the project last edited: its redo first");
        Check(RedoHistory(History::Project, 1, 0) == History::Timeline &&
                  RedoHistory(History::Timeline, 0, 1) == History::Project,
              "otherwise the one that has an entry undone");
        Check(!RedoHistory(History::Project, 0, 0),
              "nothing undone: nothing to redo");
    });

    Test("the two histories hold no common order", [] {
        // A timeline edit, a project edit, then a timeline edit: each undo
        // asks the rule again, the window recording the history it took.
        size_t timeline = 2;
        size_t project = 1;
        History last = History::Timeline;
        std::vector<History> taken;
        while (const std::optional<History> history =
                   UndoHistory(last, timeline, project)) {
            taken.push_back(*history);
            (*history == History::Timeline ? timeline : project) -= 1;
            last = *history;
        }
        Check(
            taken == std::vector<History>{History::Timeline, History::Timeline,
                                          History::Project},
            "both timeline edits are undone before the project edit made "
            "between them");
    });

    Test("a cut splits a shot only strictly inside it", [] {
        const Document document = MenuDocument();
        const DocumentClip* shot = document.FindClip(kShot);
        Check(shot != nullptr && CutsInside(*shot, {50, 25}) &&
                  CutsInside(*shot, {1, 25}) && CutsInside(*shot, {99, 25}),
              "inside the shot, one frame from either edge included");
        Check(shot != nullptr && !CutsInside(*shot, {0, 25}) &&
                  !CutsInside(*shot, {100, 25}) &&
                  !CutsInside(*shot, {120, 25}),
              "on either edge or past it, nothing is split");
        Check(shot != nullptr && CutsInside(*shot, {1, 50}) &&
                  !CutsInside(*shot, {8, 2}),
              "a position at another rate is compared exactly");
        Check(ClipToCutAt(document, kShot, {50, 25}) == shot,
              "« Couper au curseur » splits the selected shot");
        Check(ClipToCutAt(document, kShot, {100, 25}) == nullptr &&
                  ClipToCutAt(document, kSecondShot, {100, 25}) == nullptr,
              "the playhead on the cut between two shots splits neither");
        Check(ClipToCutAt(document, "", {50, 25}) == nullptr &&
                  ClipToCutAt(document, "01K61000000000000000000099",
                              {50, 25}) == nullptr,
              "no selection, or a clip that is gone, splits nothing");
    });

    Test("a grade is copied from the one selected shot that carries one", [] {
        const Document document = MenuDocument();
        Check(GradeSourceClip(document, {kShot}) == document.FindClip(kShot),
              "one shot on a video track");
        Check(GradeSourceClip(document, {}) == nullptr &&
                  GradeSourceClip(document, {kShot, kSecondShot}) == nullptr,
              "none or two selected: nothing to copy from");
        Check(GradeSourceClip(document, {kSound}) == nullptr,
              "a sound carries no grade");
        Check(GradeSourceClip(document, {"01K61000000000000000000099"}) ==
                  nullptr,
              "a clip that is gone");
    });

    Test("the colour input menu counts the selected pictures", [] {
        Document document = MenuDocument();
        const LibraryMedia* sound = document.FindLibraryMedia(kSoundRush);
        const LibraryMedia* unprobed = document.FindLibraryMedia(kUnprobed);
        Check(sound != nullptr && !MayHavePicture(*sound) &&
                  unprobed != nullptr && MayHavePicture(*unprobed),
              "a rush probed without video has no picture; one not yet "
              "probed may have one");

        const std::vector<Ulid> all = {kRush, kSoundRush, kUnprobed,
                                       "01K61000000000000000000099"};
        ColorInputCount count = CountColorInput(document, all, 0);
        Check(count.pictures == 2 && count.matching == 2,
              "two pictures, both reading as the project's (choice 0); the "
              "sound and the missing id are skipped");
        Check(ColorInputMark(count) == CheckMark::On, "every picture: checked");

        const size_t slog3 = 1;  // Sony S-Log3 / S-Gamut3.Cine
        document.library[0].color_input =
            ui::media_panel::ColorInputChoices()[slog3].input;
        count = CountColorInput(document, all, slog3);
        Check(count.pictures == 2 && count.matching == 1 &&
                  ColorInputMark(count) == CheckMark::Mixed,
              "one of two pictures declared S-Log3: mixed");
        count = CountColorInput(document, all, 3);
        Check(count.matching == 0 && ColorInputMark(count) == CheckMark::Off,
              "none reads as Rec.709: off");
        Check(CountColorInput(document, all, SIZE_MAX).matching == 0,
              "a choice that is not in the list matches nothing");
        count = CountColorInput(document, {kSoundRush}, 0);
        Check(count.pictures == 0 && ColorInputMark(count) == CheckMark::Off,
              "a sound alone: no picture, the item greyed");
    });

    if (failures != 0) {
        std::cerr << failures << " menu rule check(s) failed\n";
        return 1;
    }
    std::cout << "all menu rule tests passed\n";
    return 0;
}
