// Audit of 22 November 2026 (P1) -- an export never replaces a rush. The
// guard compared the destination and each source as written: a folder
// reached through a symbolic link, a name in another case on a volume that
// ignores case, or a hard link passed for another file, and an export with
// `overwrite` replaced the rush. The plan is built without rendering, and
// with complete metadata the rushes are never probed: empty files stand for
// them. Portable: no AppKit, no FFmpeg run.

#include "Export.h"
#include "MotionVideo.h"
#include "Ulid.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include "TestSupport.h"

namespace {

namespace fs = std::filesystem;

const Ulid kRush = "01KAUD00000000000000000001";
const char* kGuard = "export destination cannot replace source media";

LibraryMedia Media(const std::string& path) {
    LibraryMedia media;
    media.id = kRush;
    media.path = path;
    media.filename = fs::path(path).filename().string();
    media.codec = "h264";
    media.width = 1920;
    media.height = 1080;
    media.orientation = "landscape";
    media.rate = {25, 1};
    media.duration = {50, 25};
    media.has_video = true;
    media.has_audio = true;
    media.audio_rate = 48000;
    media.audio_channels = 2;
    media.metadata_complete = true;
    return media;
}

// One rush, stored as `storedPath`, one second of it on V1.
Document Film(const std::string& storedPath) {
    Document document;
    document.sequence.width = 1920;
    document.sequence.height = 1080;
    document.sequence.frame_rate = {25, 1};
    document.library = {Media(storedPath)};
    document.sources = {{kRush, storedPath, {25, 1}, {50, 25}}};
    DocumentClip clip;
    clip.id = "01KAUD00000000000000000002";
    clip.source_id = kRush;
    clip.source_in = {0, 25};
    clip.duration = {25, 25};
    clip.timeline_in = {0, 25};
    document.sequence.tracks = {
        {"01KAUD00000000000000000003", "video", 0, {clip}}};
    return document;
}

struct Outcome {
    bool planned = false;
    std::string error;
};

Outcome Plan(const Document& document, const fs::path& project,
             const fs::path& destination) {
    ExportSettings settings = Exporter::H264Preset(destination.string());
    settings.width = 320;
    settings.height = 180;
    settings.frame_rate = {25, 1};
    settings.ffmpeg_path = "ffmpeg";
    settings.overwrite = true;
    Outcome outcome;
    ExportPlan plan;
    outcome.planned = Exporter::BuildPlan(document, project.string(), settings,
                                          plan, outcome.error);
    return outcome;
}

bool Refused(const Outcome& outcome) {
    return !outcome.planned && outcome.error == kGuard;
}

}  // namespace

int main() {
    const fs::path root = fs::temp_directory_path() /
                          ("cutmachine-export-dest-" + GenerateUlid());
    const fs::path rushes = root / "rushes";
    const fs::path rush = rushes / "clip.mp4";
    const fs::path project = root / "film" / "project.cutmachine.json";
    fs::create_directories(rushes);
    fs::create_directories(project.parent_path());
    std::ofstream(rush, std::ios::binary).put('\0');
    const Document film = Film(rush.string());

    Test("a destination elsewhere is planned", [&] {
        const Outcome outcome = Plan(film, project, root / "film" / "out.mp4");
        Check(outcome.planned, "the export is planned: " + outcome.error);
    });

    Test("the rush's own path is refused", [&] {
        Check(Refused(Plan(film, project, rush)), "the same path");
        Check(Refused(Plan(film, project, rushes / "." / "clip.mp4")),
              "the same path, with a dot");
    });

    Test("the rush reached through a linked folder is refused", [&] {
        const fs::path link = root / "linked";
        std::error_code error;
        fs::create_directory_symlink(rushes, link, error);
        Check(!error, "the link is made: " + error.message());
        Check(Refused(Plan(film, project, link / "clip.mp4")),
              "the destination goes through a link to the rushes' folder");
        // And the other way round: the rush stored through the link, the
        // destination named directly.
        Check(Refused(Plan(Film((link / "clip.mp4").string()), project, rush)),
              "the rush is stored through the link");
    });

    Test("a hard link to the rush is refused", [&] {
        const fs::path hard = root / "film" / "hard.mp4";
        std::error_code error;
        fs::create_hard_link(rush, hard, error);
        Check(!error, "the hard link is made: " + error.message());
        Check(Refused(Plan(film, project, hard)),
              "another name for the same file");
    });

    Test("the rush's name in another case is refused where case is ignored",
         [&] {
             const fs::path upper = rushes / "CLIP.mp4";
             std::error_code error;
             if (!fs::equivalent(upper, rush, error) || error) {
                 // A volume that tells case apart: CLIP.mp4 is another file.
                 Check(Plan(film, project, upper).planned,
                       "another file is planned");
                 return;
             }
             Check(Refused(Plan(film, project, upper)),
                   "CLIP.mp4 is clip.mp4 on this volume");
         });

    Test("motion outputs protect resolved inputs and every batch item", [&] {
        const auto refused = [&](const fs::path& destination,
                                 const MotionFrame& frame,
                                 const MotionReach& reach = MotionReach{}) {
            std::vector<MotionVideoItem> items(2);
            items[0].output_path = (root / "safe.mov").string();
            items[1].output_path = destination.string();
            MotionVideoSourceGuard guard(items, rushes.string(), reach);
            MotionError error;
            return !guard.Check(frame, error) && error.code == "InvalidExport";
        };
        MotionFrame frame;
        frame.root.media.src = "clip.mp4";
        Check(refused(rush, frame), "a literal relative video source");
        Check(refused(root / "linked" / "clip.mp4", frame),
              "a source through a symbolic link");
        Check(refused(root / "film" / "hard.mp4", frame),
              "a hard link to a source");
        MotionFrame nested;
        nested.root.instance_root.push_back(frame.root);
        Check(refused(rush, nested), "a video inside a precomposition");
        MotionFrame shutter;
        shutter.motion_blur.push_back(frame.root);
        Check(refused(rush, shutter), "an input in a shutter sample");
        MotionFrame image;
        image.root.image_source = rush.string();
        Check(refused(rush, image), "an image input");
        MotionReach reach;
        reach.media_paths[kRush] = rush.string();
        Check(refused(rush, MotionFrame{}, reach),
              "project media not used in this frame remain protected");
        std::vector<MotionVideoItem> items(1);
        items[0].output_path = (root / "out.mov").string();
        MotionVideoSourceGuard guard(items, rushes.string(), reach);
        MotionError error;
        Check(guard.Check(nested, error), "an unrelated output is accepted");
    });

    std::error_code ignored;
    fs::remove_all(root, ignored);
    return failures == 0 ? 0 : 1;
}
