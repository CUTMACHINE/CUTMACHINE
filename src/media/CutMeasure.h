#pragma once

// REFERENCE-2026-11 RF3 -- docs/roadmap/REFERENCE-2026-11.md. The cutting of
// one video, measured: its shots with their first and last frames and exact
// times, how each one is entered (cut, jump cut, fade through black or
// white, dissolve, wipe, flash...) and how long that takes, the cuts per
// minute, the spread of shot lengths, and, when the sound carries music
// whose tempo the engine can fit, how many cuts land on a beat against how
// many would by chance. It is what REEL-2026-09 R0 noted by hand, film by
// film, made a measurement an agent can ask for: the reel procedure starts
// from a reference measured rather than watched.
//
// The detector is ShotBoundaries.h. This file decodes, times and counts:
//   - pictures through FFmpeg (ReadFfmpegRawFrames), every decoded picture
//     passed through at the detector's thumbnail size, never resampled to a
//     grid: a duplicated picture would read as a frozen one;
//   - times from the stream's own timestamps, read by libavformat, so a
//     phone's variable-rate file gives the instant each picture is shown.
//     Each boundary also carries its frame on the source grid
//     (SourceGrid.h), the number read_frame and a clip's source_in use;
//   - the music through the beat cache analyze_audio_beats writes
//     (BeatDetection.h) and the grid list_tempo_grid fits (TempoGrid.h),
//     not through the detector's original audio code: on a reel cut on a
//     130 BPM grid, that code read 129.2 BPM, its grid drifted by a quarter
//     of a second in 40 seconds, and it reported the cuts on the beat as
//     chance. The engine's grid read 130.01 BPM and the same cuts at twice
//     chance (RF1).
//
// Read-only: nothing here edits a project; the report is cached beside it.

#include "Document.h"
#include "MediaTaskManager.h"
#include "RationalTime.h"
#include "ShotBoundaries.h"

#include <cstdint>
#include <string>
#include <vector>

struct CutMeasureMedia {
    std::string path;
    // The rate the media's frames are counted at (SourceCountingRate): the
    // source grid's rate, and the detector's cadence.
    MediaRate rate;
    // As displayed, rotation applied.
    int32_t width = 0;
    int32_t height = 0;
    bool has_audio = false;
    // The media's duration, for the beat analysis when it has to run.
    RationalTime duration{0, 1};
};

struct CutMeasureSettings {
    ShotDetectionSettings detection;
    // A cut is on a beat (or an attack) when it falls within this many
    // frames of it, at the media's counting rate: one, R0's tolerance.
    int64_t beat_tolerance_frames = 1;
    // Empty: the binary FfmpegBinary.h resolves (PRD1).
    std::string ffmpeg_path;
};

// The report's version, written in every report and in its cache: its
// format, and the detector that fills it (2: RF5's jump cuts and still
// shots; 3: RF5's light changing on one scene; 4: RF5's short shots that
// hold still in a fast edit; 5: RF5's camera moves read as slides). A cache
// of another version is measured again.
constexpr int64_t kCutMeasureVersion = 5;

// Measures `media` and writes the report as JSON in `report`. The beats of
// its sound are read from `beatsCachePath` when that file exists, and
// analysed into it otherwise (the cache analyze_audio_beats would write),
// so list_tempo_grid can then be asked about the same music. `mediaId` is
// only written in the report. Fails when the video cannot be decoded; a
// sound that cannot be analysed is reported, not a failure.
bool MeasureCuts(const std::string& mediaId, const CutMeasureMedia& media,
                 const std::string& beatsCachePath,
                 const CutMeasureSettings& settings, MediaTaskContext& context,
                 std::string& report, std::string& error);

// --- what MeasureCuts is made of, public for the tests ----------------

// The presentation timestamps of a video stream's pictures, ascending, in
// the stream's time base, read from its packets without decoding; and, when
// the file has sound, the time of its first decoded sample against the
// first picture. False when the file cannot be opened or has no video.
struct VideoTimestamps {
    std::vector<int64_t> pts;
    MediaRate time_base{1, 1};
    bool has_audio = false;
    // First audio sample minus first picture, exact; zero without sound.
    RationalTime audio_offset{0, 1};
};
bool ReadVideoTimestamps(const std::string& path, VideoTimestamps& output,
                         std::string& error);

// Builds the detector's track from `media`'s pictures.
bool DecodeShotFrameTrack(const CutMeasureMedia& media,
                          const std::string& ffmpegPath,
                          MediaTaskContext& context, ShotFrameTrack& track,
                          std::string& error);

// How many of `cuts` fall within `tolerance` of one of `marks` (both sorted,
// all in seconds as exact times), and the same count averaged over the cuts
// moved by +-11 ms, +-22 ms ... +-88 ms (sixteen shifts): R0's measure of
// how many would land there by chance. The chance is per mille of the cuts.
struct CutsOnMarks {
    int64_t cuts = 0;
    int64_t on_marks = 0;
    int64_t chance_permille = 0;
};
CutsOnMarks CountCutsOnMarks(const std::vector<RationalTime>& cuts,
                             const std::vector<RationalTime>& marks,
                             const RationalTime& tolerance);

// The report read back from its cache, when it is one this build writes for
// a file of `fileSize` bytes. False otherwise (absent, other version, other
// file): the caller measures again.
bool ReadCutMeasureCache(const std::string& path, int64_t fileSize,
                         std::string& report);
// The cache is the report plus the size of the file it measured.
std::string CutMeasureCacheContents(const std::string& report,
                                    int64_t fileSize);
