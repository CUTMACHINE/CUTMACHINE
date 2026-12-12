#pragma once

// REFERENCE-2026-11 RF2 -- docs/roadmap/REFERENCE-2026-11.md. Where a
// finished film cuts, and how: the shot boundaries of a video measured from
// its pictures alone, for a film CUTMACHINE did not edit (a reference reel,
// an ad someone points to). A timeline of this project already knows its
// cuts exactly (TimelineStats.h); this is for the films that have no
// document.
//
// Ported from rea-video (https://github.com/JuneYaooo/rea-video, commit
// 70a0d5e, rea_video/shots.py and rea_video/transitions.py), Apache License
// 2.0, copyright 2026 JuneYaooo: see third_party/rea-video/. The algorithm
// and its guards are theirs; the code is a rewrite, and it changes four
// things. The first three were measured before the port on twelve
// CUTMACHINE timelines whose cuts the document gives (REFERENCE-2026-11 RF1):
//   - OpenCV is gone. Its dense optical flow (Farneback), which tells camera
//     movement from a new picture, is replaced by block matching on the
//     thumbnails; its feature tracking, used only to name a whip, a zoom, a
//     spin or a shake, is left out, so those four kinds are never reported.
//     On the twelve timelines both changes found the same 250 boundaries,
//     with the same kinds, as the original.
//   - Arrays and image operations are written out (BGR to grey and HSV the
//     way OpenCV computes them on 8-bit pictures, area resampling, the
//     Laplacian), so the module has no dependency beyond the standard
//     library and stays testable on synthetic pictures.
//   - Frames, not seconds, everywhere a time is reported: a boundary is the
//     index of the first picture of the new shot.
//   - RF5, measured on the bench of sixteen timelines after Premiere's
//     detector found cuts this one missed on the same pictures: a jump cut
//     may change a smaller share of the picture against a busier
//     neighbourhood, and a still picture opened by a cut is a shot from a
//     fifth of a second (kJumpMinChanged, kStillShotSeconds). Then, against
//     its false boundaries: a hard cut whose two frames show the same
//     scene under another light is no cut (LightChange). Then, in a fast
//     edit: two clean cuts around a short shot that holds still are two
//     cuts, not one effect, and a short shot next to a flash or a fade is
//     measured outside that transition (Held, kTransitionShotInside). And
//     a steady pan read as a slide is camera work, as the original already
//     held for wipes and dissolves.
//
// What it measures on the sixteen timelines (master renders, 381
// boundaries): precision 0.96, recall 0.94; hard cuts 266 of 270,
// frame-exact; dissolves 8 of 10, fades through black or white 7 of 7 and
// the fast reel's four-frame white flashes 4 of 4, with their kind; jump
// cuts 74 of 90, 5 of the 11 that skip fewer than 5 source frames; the fast
// reel's 87 boundaries, cut every 2 to 24 frames, 82. No false boundary on
// burned-in captions. Its 14 false boundaries come from light the rule does
// not take for a light change (the exposure flashes and light leaks of old
// film, which wash the picture out or cover only part of it; dance lasers),
// from animated text moving in steps and from the end of a slow dissolve.
//
// Read-only measurement: nothing here is an Operations.h operation, and
// nothing here decides what a film should be.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

// Width of the analysis thumbnails, in pixels, as the original: 96 pixels
// wide, the height keeping the picture's displayed shape.
constexpr int32_t kShotThumbnailWidth = 96;
// Hue x saturation x value bins of the colour histogram (16 x 4 x 4).
constexpr int32_t kShotHistogramBins = 256;

// The pictures of one video, reduced to what the detector reads. Built frame
// by frame with AppendShotFrame, in decoding order.
struct ShotFrameTrack {
    int32_t width = 0;
    int32_t height = 0;
    // The cadence the windows are sized in (half a second of frames, and so
    // on). For a variable-rate video, the rate its frames are counted at.
    double frames_per_second = 0.0;
    // Grey thumbnails, width x height bytes each.
    std::vector<std::vector<uint8_t>> thumbnails;
    // HSV histograms, normalised to sum 1.
    std::vector<std::array<float, kShotHistogramBins>> histograms;
    // Per frame, against the frame before (0 for the first one):
    // Bhattacharyya distance of the colour histograms (0..1), mean absolute
    // grey difference (0..1), share of the pixels that changed noticeably,
    // and the frame's mean grey level (0..255).
    std::vector<double> histogram_distance;
    std::vector<double> pixel_difference;
    std::vector<double> changed;
    std::vector<double> luma;

    int64_t frames() const { return static_cast<int64_t>(luma.size()); }
};

// The thumbnail size for a picture of `width` x `height` as displayed:
// kShotThumbnailWidth (or less for a smaller picture) by the height that
// keeps its shape, both even, as FFmpeg's `scale=w:-2` makes them.
void ShotThumbnailSize(int32_t width, int32_t height, int32_t& thumbnailWidth,
                       int32_t& thumbnailHeight);

// Adds one picture, packed RGB (track.width x track.height x 3 bytes), and
// measures it against the previous one.
void AppendShotFrame(ShotFrameTrack& track, const uint8_t* rgb);

// How the picture passes from one shot to the next.
enum class ShotTransitionKind {
    Start,     // the first shot: nothing before it
    Cut,       // a hard cut
    Jump,      // a hard cut inside one camera setup: a jump cut
    Fade,      // through a flat black or white picture
    Dissolve,  // each frame a blend of the two pictures
    Wipe,      // the new picture replaces the old one region by region
    Slide,     // the pictures move: push, cover or reveal
    Flash,     // burns up to white and the next shot comes out of it
    Blur,      // out of focus and back as the next shot
    Glitch,    // a burst of displaced frames
    Effect,    // a transition of no kind above
};

const char* ShotTransitionKindName(ShotTransitionKind kind);

struct ShotTransition {
    ShotTransitionKind kind = ShotTransitionKind::Start;
    // Frames over which the old picture becomes the new one: the last frame
    // of the old picture and the first frame that is wholly the new one. For
    // a hard cut, the frame before the boundary and the boundary.
    int64_t first_frame = 0;
    int64_t last_frame = 0;
    // "black" or "white" for a fade; empty otherwise.
    std::string via;
    // Wipes and slides: "left", "right", "up", "down", "center_out",
    // "edges_in" or "diagonal"; slides also "push", "cover" or "reveal".
    std::string direction;
    std::string mode;
};

struct DetectedShot {
    // Half-open range of frames.
    int64_t first_frame = 0;
    int64_t end_frame = 0;
    // How this shot is entered; Start for the first one.
    ShotTransition transition;
    // The detector's confidence in the boundary that opens the shot, 0..1.
    double boundary_strength = 0.0;
    // A cut that opens on a bright flash decaying into the shot: how many
    // frames it takes to settle, 0 when there is none. The shot is then
    // entered by a Flash.
    int64_t flash_frames = 0;
    // Frames inside the shot where a still picture gives way to another
    // with no cut: a card or a slide changing over a fixed ground.
    std::vector<int64_t> still_changes;
};

struct ShotDetectionSettings {
    // The original's defaults, measured as the best of the values tried on
    // the twelve timelines (0.35, 0.2, 0.12, 0.08 s): shorter keeps three
    // more cuts of a fast reel and adds more false boundaries elsewhere.
    double minimum_shot_seconds = 0.35;
    double cut_threshold = 0.30;
    // Fades, dissolves, wipes and the other gradual transitions. Off, only
    // hard cuts and jump cuts are looked for.
    bool gradual = true;
};

// The shots of `track`, in order, covering every frame. A track with no
// frame has none.
std::vector<DetectedShot> DetectShots(const ShotFrameTrack& track,
                                      const ShotDetectionSettings& settings);
