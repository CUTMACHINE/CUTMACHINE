// DC3 -- docs/roadmap/DECOUPAGE-2026-10.md, step 4. What three of the
// window's commands decide (WindowCommands.h): the collected package's name
// and the summary its sheet shows, a SubRip file imported above every track,
// and the empty tracks removed as one undo step. Until DC3 they were written
// in the window's handlers, which the window test never runs. Portable: no
// AppKit, no FFmpeg.

#include "WindowCommands.h"

#include "EditLog.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <variant>
#include <vector>

#include "TestSupport.h"

namespace {

using namespace ui::window_commands;

const Ulid kRush = "01K60000000000000000000001";
const Ulid kV1 = "01K60000000000000000000010";
const Ulid kV2 = "01K60000000000000000000011";
const Ulid kA1 = "01K60000000000000000000012";
const Ulid kA2 = "01K60000000000000000000013";

// A shot on V1 and its sound on A2; V2 and A1 hold nothing. The indices
// leave a hole (0, 1, 3, 4): a new track goes above the highest.
Document CommandDocument() {
    Document document;
    document.sequence.frame_rate = {25, 1};
    LibraryMedia media;
    media.id = kRush;
    media.path = "rush.mov";
    media.filename = "rush.mov";
    media.has_video = true;
    media.has_audio = true;
    media.codec = "h264";
    media.width = 64;
    media.height = 36;
    media.orientation = "landscape";
    media.rate = {25, 1};
    media.duration = {500, 25};
    media.audio_rate = 48000;
    media.audio_channels = 2;
    media.metadata_complete = true;
    document.library = {media};
    document.sources = {{kRush, "rush.mov", {25, 1}, {500, 25}}};
    DocumentClip shot;
    shot.id = "01K60000000000000000000020";
    shot.source_id = kRush;
    shot.source_in = {0, 25};
    shot.duration = {100, 25};
    shot.timeline_in = {0, 25};
    shot.include_audio = false;
    DocumentClip sound = shot;
    sound.id = "01K60000000000000000000021";
    sound.include_audio = true;
    document.sequence.tracks = {
        {kV1, "video", 0, {shot}},
        {kV2, "video", 1, {}},
        {kA1, "audio", 3, {}},
        {kA2, "audio", 4, {sound}},
    };
    return document;
}

std::filesystem::path Scratch(const std::string& name) {
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() /
        ("cutmachine-window-commands-" + GenerateUlid());
    std::filesystem::create_directories(folder);
    return folder / name;
}

}  // namespace

int main() {
    Test("the collected package is named after the project", [] {
        Check(CollectedPackageName("Portrait — version longue") ==
                  "Portrait — version longue.cutmachine-project",
              "the project's name, then the package's extension");
    });

    Test("the collection's summary counts, then says where", [] {
        PortableProjectResult result;
        result.media_count = 1;
        result.media_bytes = 1250000000;
        Check(CollectionSummary(result,
                                "/Volumes/T7/Portrait.cutmachine-"
                                "project") ==
                  "1 média · 1.25 Go copiés\n"
                  "/Volumes/T7/Portrait.cutmachine-project",
              "one media, gigabytes to two decimals, the destination");
        result.media_count = 0;
        result.media_bytes = 0;
        Check(CollectionSummary(result, "/tmp/X") ==
                  "0 médias · 0.00 Go copiés\n/tmp/X",
              "zero takes the plural, as the sheet wrote it");
        result.media_count = 12;
        result.media_bytes = 37004999999;
        result.verbatim_histories = {"project"};
        Check(CollectionSummary(result, "/tmp/X") ==
                  "12 médias · 37.00 Go copiés\n/tmp/X\n1 historique copié "
                  "tel quel : y annuler peut ramener un fichier du projet "
                  "source.",
              "a journal copied as it was is said, in the singular");
        result.verbatim_histories = {"project", "01K60000000000000000000099"};
        const std::string two = CollectionSummary(result, "/tmp/X");
        Check(two.find("\n2 historiques copiés tel quel") != std::string::npos,
              "two, in the plural: " + two);
    });

    Test("a SubRip file is imported on a track above every other one", [] {
        const std::filesystem::path file = Scratch("sous-titres.srt");
        std::ofstream(file) << "1\n00:00:01,000 --> 00:00:02,500\nBonjour\n\n"
                               "2\n00:00:03,000 --> 00:00:04,000\nÀ demain\n";
        Document document = CommandDocument();
        SubtitleImport plan;
        std::string error;
        Check(PlanSubtitleImport(document, file.string(), plan, error),
              "the file reads: " + error);
        Check(plan.cues.size() == 2 && plan.cues[0].text == "Bonjour" &&
                  plan.cues[1].text == "À demain",
              "its two cues, in order");
        Check(plan.operation.index == 5 && plan.operation.clips.size() == 2,
              "one track at index 5, above the highest (4), one clip per "
              "cue");
        EditLog log;
        EditError failure = EditError::None;
        Check(log.Apply(document, Operation{plan.operation}, failure, error),
              "the track applies: " + error);
        Check(document.sequence.tracks.size() == 5 &&
                  document.sequence.tracks.back().clips.size() == 2,
              "the sequence holds the subtitle track");
        Check(SubtitlesImportedLine(plan.cues.size()) ==
                      "2 sous-titres importés" &&
                  SubtitlesImportedLine(1) == "1 sous-titre importé" &&
                  SubtitlesImportedLine(0) == "0 sous-titres importés",
              "the status line counts them");

        const std::filesystem::path broken = Scratch("cassé.srt");
        std::ofstream(broken) << "1\nce n'est pas un horodatage\nBonjour\n";
        SubtitleImport refused;
        refused.cues.push_back({});
        error.clear();
        Check(!PlanSubtitleImport(CommandDocument(), broken.string(), refused,
                                  error) &&
                  !error.empty() && refused.cues.empty(),
              "a file that does not read is refused, with LoadSrt's words, "
              "and nothing planned: " +
                  error);
        error.clear();
        Check(!PlanSubtitleImport(CommandDocument(),
                                  (file.parent_path() / "absent.srt").string(),
                                  refused, error) &&
                  !error.empty(),
              "a file that is not there is refused: " + error);
    });

    Test("the empty tracks go in one step, and come back in one", [] {
        Document document = CommandDocument();
        Check(EmptyTrackIds(document) == std::vector<Ulid>{kV2, kA1},
              "V2 and A1 are empty, in the sequence's order");
        const std::optional<BatchOperation> removal =
            RemoveEmptyTracksEdit(document);
        bool shaped = removal && removal->operations.size() == 2 &&
                      removal->label == "Supprimer les pistes vides";
        if (shaped) {
            const auto* first =
                std::get_if<RemoveTrackOperation>(&removal->operations[0]);
            const auto* second =
                std::get_if<RemoveTrackOperation>(&removal->operations[1]);
            shaped = first && second && first->track_id == kV2 &&
                     second->track_id == kA1;
        }
        Check(shaped, "one batch, one removal per empty track");
        if (!removal) return;

        const std::string before = document.SaveToString();
        EditLog log;
        EditError error = EditError::None;
        std::string message;
        Check(log.Apply(document, Operation{*removal}, error, message),
              "the removal applies: " + message);
        Check(document.sequence.tracks.size() == 2 && document.FindTrack(kV1) &&
                  document.FindTrack(kA2) && EmptyTrackIds(document).empty(),
              "the two tracks with a clip stay");
        Check(log.AppliedEntries().size() == 1,
              "the removal is one step of the history");
        Check(log.Undo(document, error, message) &&
                  document.SaveToString() == before,
              "one undo puts both tracks back, byte for byte: " + message);
        Document full = CommandDocument();
        full.sequence.tracks.erase(full.sequence.tracks.begin() + 1,
                                   full.sequence.tracks.begin() + 3);
        Check(!RemoveEmptyTracksEdit(full), "no empty track, no edit");
        Check(EmptyTracksRemovedLine(2) == "2 pistes vides supprimées" &&
                  EmptyTracksRemovedLine(1) == "1 piste vide supprimée",
              "the status line counts them");
    });

    if (failures != 0) {
        std::cerr << failures << " window command check(s) failed\n";
        return 1;
    }
    std::cout << "all window command tests passed\n";
    return 0;
}
