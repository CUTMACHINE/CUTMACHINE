// DC3 -- docs/roadmap/DECOUPAGE-2026-10.md. A relink's probe, folder search
// and stale caches (MediaRelink.h), and the automatic proxy rule (Proxy.h):
// until DC3 they were written in the window's relink handlers, which the
// window test never runs. The media are generated with FFmpeg's own
// encoders (MPEG-4 Part 2, PCM), so no external codec library is needed.

#include "Ingest.h"
#include "MediaRelink.h"
#include "MediaTaskManager.h"
#include "Proxy.h"
#include "Ulid.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "TestSupport.h"

namespace {

const Ulid kA = "01K00000000000000000000001";
const Ulid kB = "01K00000000000000000000002";
const Ulid kC = "01K00000000000000000000003";
const Ulid kD = "01K00000000000000000000004";
const Ulid kNotInProject = "01K00000000000000000000009";

std::string Quote(const std::filesystem::path& path) {
    std::string result = "'";
    for (char character : path.string())
        result += character == '\'' ? "'\\''" : std::string(1, character);
    return result + "'";
}

// Four seconds of picture and sound at `rate` frames per second.
bool GenerateRush(const std::filesystem::path& path, int rate) {
    std::filesystem::create_directories(path.parent_path());
    const std::string command =
        Quote(FFMPEG_EXECUTABLE) +
        " -hide_banner -loglevel error -f lavfi -i "
        "'testsrc2=size=64x32:rate=" +
        std::to_string(rate) +
        ":duration=4' -f lavfi -i "
        "'sine=frequency=440:sample_rate=48000:duration=4' "
        "-c:v mpeg4 -c:a pcm_s16le -shortest -y " +
        Quote(path);
    return std::system(command.c_str()) == 0;
}

void Touch(const std::filesystem::path& path, const std::string& bytes = {}) {
    std::filesystem::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << bytes;
}

// A rush of two seconds at 25 frames per second, offline: its file is not
// where the project says.
LibraryMedia OfflineRush(const Ulid& id, const std::string& filename) {
    LibraryMedia media;
    media.id = id;
    media.path = "offline/" + filename;
    media.filename = filename;
    media.codec = "h264";
    media.width = 1920;
    media.height = 1080;
    media.rate = {25, 1};
    media.duration = {50, 25};
    media.orientation = "landscape";
    media.has_video = true;
    media.has_audio = true;
    media.audio_rate = 48000;
    media.audio_channels = 2;
    media.metadata_complete = true;
    return media;
}

// The rushes, each with its source; the first one's sound is on the
// timeline, so its replacement must have sound.
Document Snapshot(const std::vector<LibraryMedia>& rushes) {
    Document document;
    for (const LibraryMedia& media : rushes) {
        document.library.push_back(media);
        document.sources.push_back(
            {media.id, media.path, media.rate, media.duration});
    }
    DocumentTrack audio;
    audio.id = "01K0000000000000000000000T";
    audio.kind = "audio";
    audio.clips.push_back({"01K0000000000000000000000C",
                           rushes.front().id,
                           {0, 25},
                           {50, 25},
                           {0, 25},
                           false});
    document.sequence.tracks.push_back(audio);
    return document;
}

struct SearchRun {
    bool returned = false;
    std::string error;
    BatchRelinkResult result;
};

// Runs the search as the window does, as a media task.
SearchRun Search(const Document& snapshot, const std::vector<Ulid>& offline,
                 const std::filesystem::path& folder,
                 const std::filesystem::path& projectDirectory) {
    SearchRun run;
    MediaTaskManager manager;
    manager.Enqueue(MediaTaskKind::Relink, "relink search",
                    [&](MediaTaskContext& context, std::string& error) {
                        run.returned = SearchRelinkFolder(
                            snapshot, offline, folder, projectDirectory,
                            context, run.result, error);
                        run.error = error;
                        return run.returned;
                    });
    Check(manager.WaitForIdle(60000), "the relink search finishes");
    return run;
}

}  // namespace

int main() {
    const std::filesystem::path root = std::filesystem::temp_directory_path() /
                                       (GenerateUlid() + "-media-relink");
    const std::filesystem::path project = root / "film";

    Test("a relink makes the old file's caches stale", [] {
        const std::filesystem::path base = "/projects/film";
        const std::filesystem::path cache = base / ".cutmachine";
        const std::vector<std::filesystem::path> stale = {
            cache / "proxies" / (kA + ".mov"),
            cache / "waveforms" / (kA + ".waveform"),
            cache / "thumbnails" / (kA + ".png"),
            cache / "transcripts" / (kA + ".json"),
            cache / "word-alignments" / kA,
            cache / "speechonset" / (kA + ".json"),
            cache / "speakers" / (kA + ".json"),
            cache / "beats" / (kA + ".beats"),
            cache / "shotquality" / (kA + ".json")};
        Check(StaleRelinkCaches(base, kA) == stale,
              "the proxy, waveform, thumbnail and transcript, in that order");
        Check(StaleRelinkCaches(base, kA).front() == MediaProxyPath(base, kA),
              "the proxy is the cache the monitor reads (#338)");
    });

    Test("the rushes an automatic proxy is made for", [] {
        LibraryMedia media;
        media.codec = "h264";
        media.width = 3840;
        Check(WantsAutomaticProxy(media), "wider than 1920 px");
        media.width = 1920;
        Check(!WantsAutomaticProxy(media), "1920 px of H.264: no proxy");
        for (const char* codec : {"hevc", "HEVC", "h265", "av1", "AV1"}) {
            media.codec = codec;
            Check(WantsAutomaticProxy(media),
                  std::string(codec) + " at 1920 px, whatever the case");
        }
        media.codec = "prores";
        media.width = 1280;
        Check(!WantsAutomaticProxy(media), "ProRes at 1280 px: no proxy");
    });

    Test("a replacement is read from its file, its reading kept", [&] {
        const std::filesystem::path file = root / "rushes" / "A.mov";
        Check(GenerateRush(file, 25), "FFmpeg generates the replacement");
        LibraryMedia rush = OfflineRush(kA, "a.mov");
        rush.white_balance_kelvin = 3200;
        const Document snapshot = Snapshot({rush});
        LibraryMedia replacement;
        std::string error;
        Check(ReadRelinkReplacement(snapshot, kA, file, "../rushes/A.mov",
                                    replacement, error),
              "the file is read: " + error);
        Check(replacement.id == kA, "the rush keeps its ULID");
        Check(replacement.path == "../rushes/A.mov",
              "the stored path is the one given");
        Check(replacement.filename == "A.mov", "the filename is the file's");
        Check(replacement.width == 64 && replacement.height == 32 &&
                  replacement.rate.num == 25 && replacement.rate.den == 1 &&
                  replacement.has_audio && replacement.metadata_complete,
              "what the file says about itself comes from the probe");
        Check(replacement.white_balance_kelvin == 3200,
              "how the project reads its picture stays the rush's");
        std::string refusal;
        Check(ValidateRelinkCandidate(snapshot, kA, replacement, refusal),
              "and the replacement is accepted: " + refusal);

        const std::filesystem::path notes = root / "rushes" / "notes.mov";
        Touch(notes, "not a movie");
        LibraryMedia unreadable;
        std::string reason;
        Check(!ReadRelinkReplacement(snapshot, kA, notes, "notes.mov",
                                     unreadable, reason) &&
                  !reason.empty(),
              "a file that is not a movie is refused with a reason");
    });

    Test("a folder is searched for the offline rushes", [&] {
        const std::filesystem::path found = root / "found";
        // A: once, its name in capitals.
        Check(GenerateRush(found / "Day1" / "A.MOV", 25), "FFmpeg generates A");
        // A again, in a volume's system folder: never looked into, so A is
        // not ambiguous.
        Touch(found / ".Spotlight-V100" / "a.mov");
        // B: twice, never chosen at random.
        Touch(found / "Day1" / "b.mov");
        Touch(found / "Day2" / "b.mov");
        // C: absent. D: once, at another rate.
        Check(GenerateRush(found / "Day2" / "d.mov", 30), "FFmpeg generates D");
        const Document snapshot =
            Snapshot({OfflineRush(kA, "a.mov"), OfflineRush(kB, "b.mov"),
                      OfflineRush(kC, "c.mov"), OfflineRush(kD, "d.mov")});

        const SearchRun run =
            Search(snapshot, {kA, kB, kC, kD, kNotInProject}, found, project);
        Check(run.returned && run.error.empty(),
              "the search completes: " + run.error);
        Check(run.result.replacements.size() == 1,
              "one rush is found: " +
                  std::to_string(run.result.replacements.size()));
        if (!run.result.replacements.empty()) {
            const RelinkReplacement& a = run.result.replacements.front();
            Check(a.media_id == kA, "the rush found is A");
            Check(a.stored_path ==
                          StoredMediaPath(found / "Day1" / "A.MOV", project) &&
                      a.media.path == a.stored_path,
                  "A stores its path as an import would: " + a.stored_path);
            Check(a.media.filename == "A.MOV" && a.media.rate.num == 25,
                  "A is read from its file");
        }
        Check(run.result.unmatched == 1, "C is not found");
        Check(run.result.ambiguous == 1, "B is ambiguous");
        Check(run.result.incompatible == 1, "D is incompatible");
        Check(run.result.last_error ==
                  "replacement frame rate differs from the original",
              "and why: " + run.result.last_error);
    });

    Test("a folder that cannot be scanned fails the search", [&] {
        const Document snapshot = Snapshot({OfflineRush(kA, "a.mov")});
        const SearchRun run =
            Search(snapshot, {kA}, root / "no such folder", project);
        Check(!run.returned &&
                  run.error.rfind("unable to scan relink folder: ", 0) == 0,
              "the search says it could not scan: " + run.error);
        Check(run.result.replacements.empty() && run.result.unmatched == 0,
              "and counts nothing");
    });

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    return failures == 0 ? 0 : 1;
}
