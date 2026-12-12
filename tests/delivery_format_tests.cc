// FIABILITE-2026-10 -- a file may keep every expected picture while losing
// its times, geometry or sound. Exercise both public delivery verdicts on
// real files, with software codecs only, including a quantized NTSC clock.

#include "DeliveryFormat.h"
#include "ExportVerification.h"
#include "Ingest.h"
#include "ProcessLauncher.h"
#include "TestSupport.h"
#include "TimelineCheck.h"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace {

bool Ffmpeg(std::vector<std::string> arguments) {
    arguments.insert(arguments.begin(),
                     {FFMPEG_EXECUTABLE, "-hide_banner", "-loglevel", "error",
                      "-nostdin", "-y"});
    process::Request request;
    request.arguments = std::move(arguments);
    request.discard_input = true;
    request.standard_output = process::Stream::kDiscard;
    request.standard_error = process::Stream::kPipe;
    const auto result = process::Run(request);
    Check(result.Succeeded(), "synthetic file encodes: " + result.error_tail);
    return result.Succeeded();
}

Document Fixture(const std::filesystem::path& path) {
    Document document;
    LibraryMedia media;
    media.id = GenerateUlid();
    media.path = path.string();
    media.filename = path.filename().string();
    std::string error;
    Check(ProbeMediaMetadata(media.path, media, error),
          "probe source: " + error);
    document.library = {media};
    document.sources = {{media.id, media.path, media.rate, media.duration}};
    document.sequence.width = 64;
    document.sequence.height = 48;
    document.sequence.frame_rate = media.rate;
    DocumentClip picture;
    picture.source_id = media.id;
    picture.source_in = {0, 25};
    picture.timeline_in = {0, 25};
    picture.duration = media.duration;
    picture.include_audio = false;
    picture.link_group_id = GenerateUlid();
    DocumentClip sound = picture;
    sound.id = GenerateUlid();
    sound.include_audio = true;
    document.sequence.tracks = {{GenerateUlid(), "video", 0, {picture}},
                                {GenerateUlid(), "audio", 1, {sound}}};
    if (!media.has_audio) document.sequence.tracks.resize(1);
    Check(document.Validate(error), "delivery fixture is valid: " + error);
    return document;
}

bool Has(const DeliveryFormat& report, const std::string& issue) {
    return std::find(report.issues.begin(), report.issues.end(), issue) !=
           report.issues.end();
}

}  // namespace

int main() {
    namespace fs = std::filesystem;
    const fs::path directory =
        fs::temp_directory_path() / ("cutmachine-delivery-" + GenerateUlid());
    fs::create_directories(directory);
    const fs::path source = directory / "source.mkv";
    if (!Ffmpeg({"-f", "lavfi", "-i", "testsrc2=size=64x48:rate=25:duration=2",
                 "-f", "lavfi", "-i",
                 "sine=frequency=440:sample_rate=48000:duration=2", "-c:v",
                 "ffv1", "-c:a", "pcm_s16le", "-shortest", source.string()}))
        return 1;
    Document document = Fixture(source);
    ExportVerificationSettings settings;
    settings.ffmpeg_path = FFMPEG_EXECUTABLE;

    Test("the actual file conforms, including every presentation time", [&] {
        DeliveryFormat report;
        std::string error;
        Check(InspectDeliveryFormat(document, directory, source.string(),
                                    report, error) &&
                  report.Conforms() && report.frames == 50 &&
                  report.has_audio && report.audio_expected &&
                  report.timestamp_errors == 0,
              "the reference conforms: " + error +
                  DeliveryFormatJson(report).Dump());
        ExportVerificationReport verification;
        Check(VerifyExport(document, directory, source.string(), settings,
                           verification, error) &&
                  ExportVerificationIsExact(verification),
              "reference pictures and delivery are exact: " + error);
    });

    struct Changed {
        std::string name;
        std::vector<std::string> arguments;
        std::string issue;
    };
    const std::vector<Changed> changes = {
        {"long_sound",
         {"-c:v", "copy", "-af", "apad=pad_dur=2", "-c:a", "pcm_s16le"},
         "container_duration"},
        {"empty_sound",
         {"-map", "0:v:0", "-map", "0:a:0", "-c:v", "copy", "-af",
          "atrim=end=0", "-c:a", "pcm_s16le"},
         "audio_empty"},
        {"pixels",
         {"-vf", "setsar=2", "-c:v", "ffv1", "-c:a", "copy"},
         "pixel_aspect_ratio"},
        {"hole",
         {"-vf", "setpts=PTS+gte(N\\,25)/25/TB", "-fps_mode", "passthrough",
          "-c:v", "ffv1", "-c:a", "copy"},
         "presentation_times"},
        {"dimensions",
         {"-vf", "scale=128:48:flags=neighbor", "-c:v", "ffv1", "-c:a", "copy"},
         "dimensions"},
        {"cadence",
         {"-vf", "setpts=2*PTS", "-r", "25/2", "-fps_mode", "cfr", "-c:v",
          "ffv1", "-c:a", "copy"},
         "presentation_times"},
        {"sound", {"-map", "0:v:0", "-c:v", "copy", "-an"}, "audio_missing"},
        {"all",
         {"-vf", "setpts=2*PTS,scale=128:48:flags=neighbor,setsar=1", "-r",
          "25/2", "-fps_mode", "cfr", "-c:v", "ffv1", "-an"},
         "presentation_times"},
    };
    for (const auto& change : changes) {
        Test("neither public verdict accepts changed " + change.name, [&] {
            const fs::path output = directory / (change.name + ".mkv");
            auto arguments = change.arguments;
            arguments.insert(arguments.begin(), {"-i", source.string()});
            arguments.push_back(output.string());
            if (!Ffmpeg(std::move(arguments))) return;
            std::string error;
            ExportVerificationReport verification;
            Check(VerifyExport(document, directory, output.string(), settings,
                               verification, error) &&
                      !ExportVerificationIsExact(verification) &&
                      verification.exported_frames == 50 &&
                      Has(verification.delivery, change.issue),
                  "verify_export refuses the changed delivery: " + error +
                      SerializeExportVerification(verification));
            TimelineFileMeasures measures;
            TimelineCheckReport checks;
            TimelinePolicy policy;
            policy.duration_min = RationalTime{50, 25};
            policy.duration_max = RationalTime{50, 25};
            policy.aspect_ratio = "4:3";
            Check(
                MeasureDeliveredFile(document, policy, output.string(),
                                     FFMPEG_EXECUTABLE, measures, error,
                                     directory) &&
                    CheckTimeline(document, policy, &measures, checks, error) &&
                    !checks.Passed(),
                "check_timeline fails the changed file: " + error +
                    SerializeTimelineCheck(checks));
        });
    }
    Test("a silent timeline does not require an audio stream", [&] {
        Document silent = document;
        silent.sequence.tracks[1].muted = true;
        DeliveryFormat report;
        std::string error;
        Check(InspectDeliveryFormat(silent, directory,
                                    (directory / "sound.mkv").string(), report,
                                    error) &&
                  report.Conforms() && !report.audio_expected &&
                  !report.has_audio,
              "muted sound may be absent: " + error +
                  DeliveryFormatJson(report).Dump());
    });
    Test("fractional cadence survives the container's millisecond clock", [&] {
        const fs::path ntsc = directory / "ntsc.mkv";
        if (!Ffmpeg({"-f", "lavfi", "-i", "testsrc2=size=64x48:rate=30000/1001",
                     "-frames:v", "60", "-c:v", "ffv1", ntsc.string()}))
            return;
        Document fractional = Fixture(ntsc);
        DeliveryFormat report;
        std::string error;
        Check(InspectDeliveryFormat(fractional, directory, ntsc.string(),
                                    report, error) &&
                  report.Conforms() && report.frames == 60,
              "quantized NTSC times conform: " + error +
                  DeliveryFormatJson(report).Dump());
    });
    fs::remove_all(directory);
    return failures == 0 ? 0 : 1;
}
