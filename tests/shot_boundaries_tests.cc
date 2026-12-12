// REFERENCE-2026-11 RF2, RF4 -- docs/roadmap/REFERENCE-2026-11.md. The
// detector ported from rea-video, on pictures built in memory: no FFmpeg, no
// media, so it runs on a plain Linux host and under the sanitizers. Each
// test is one kind of junction with the frame it must be found at, or one of
// the traps the original was written against (a flash, a title appearing on
// a fixed ground) with the boundary it must not invent. The decode, the
// timestamps and the music are exercised on generated files in
// cut_measure_media_tests.cc; the real timelines of RF1 and RF6 are the
// bench of tools/reference-cuts-bench.

#include "CutMeasure.h"
#include "ShotBoundaries.h"

#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "TestSupport.h"

namespace {

constexpr int32_t kWidth = 96;
constexpr int32_t kHeight = 54;
constexpr double kFps = 25.0;

uint8_t Clamp(double value) {
    return static_cast<uint8_t>(std::clamp(std::lround(value), 0L, 255L));
}

// A deterministic hash, for noise that is the same on every host.
double Noise(uint32_t seed, int32_t x, int32_t y) {
    uint32_t h = seed * 2654435761u ^ static_cast<uint32_t>(x) * 40503u ^
                 static_cast<uint32_t>(y) * 2246822519u;
    h ^= h >> 13;
    h *= 1274126177u;
    h ^= h >> 16;
    return (h & 0xffff) / 65535.0 - 0.5;
}

// A filmed-looking picture: coarse texture that is the scene's own, a slow
// drift (the camera breathing), a little sensor noise per frame.
struct Scene {
    uint32_t seed = 1;
    double red = 1.0, green = 1.0, blue = 1.0;
    double drift = 0.3;  // pixels per frame
};

std::vector<uint8_t> Picture(const Scene& scene, int64_t frame) {
    std::vector<uint8_t> rgb(static_cast<size_t>(kWidth) * kHeight * 3);
    const double shift = scene.drift * frame;
    for (int32_t y = 0; y < kHeight; ++y)
        for (int32_t x = 0; x < kWidth; ++x) {
            const double sx = x + shift;
            const double coarse =
                90.0 * Noise(scene.seed, static_cast<int32_t>(sx) / 8, y / 8) +
                45.0 * std::sin(sx * 0.21 + scene.seed) *
                    std::cos(y * 0.17 + scene.seed * 0.5);
            const double grain =
                3.0 *
                Noise(scene.seed + 7919u * static_cast<uint32_t>(frame), x, y);
            const double value = 128.0 + coarse + grain;
            const size_t index = (static_cast<size_t>(y) * kWidth + x) * 3;
            rgb[index] = Clamp(value * scene.red);
            rgb[index + 1] = Clamp(value * scene.green);
            rgb[index + 2] = Clamp(value * scene.blue);
        }
    return rgb;
}

// The same picture with less contrast: a softer, flatter shot.
std::vector<uint8_t> Soft(std::vector<uint8_t> rgb, double contrast) {
    for (uint8_t& value : rgb) {
        value = Clamp(128.0 + (value - 128.0) * contrast);
    }
    return rgb;
}

std::vector<uint8_t> Flat(uint8_t level) {
    return std::vector<uint8_t>(static_cast<size_t>(kWidth) * kHeight * 3,
                                level);
}

std::vector<uint8_t> Mix(const std::vector<uint8_t>& a,
                         const std::vector<uint8_t>& b, double alpha) {
    std::vector<uint8_t> out(a.size());
    for (size_t index = 0; index < a.size(); ++index)
        out[index] = Clamp(a[index] * (1.0 - alpha) + b[index] * alpha);
    return out;
}

ShotFrameTrack NewTrack() {
    ShotFrameTrack track;
    track.width = kWidth;
    track.height = kHeight;
    track.frames_per_second = kFps;
    return track;
}

void Add(ShotFrameTrack& track, const std::vector<uint8_t>& rgb) {
    AppendShotFrame(track, rgb.data());
}

std::vector<int64_t> BoundariesOf(const std::vector<DetectedShot>& shots) {
    std::vector<int64_t> frames;
    for (size_t index = 1; index < shots.size(); ++index)
        frames.push_back(shots[index].first_frame);
    return frames;
}

std::string Describe(const std::vector<DetectedShot>& shots) {
    std::string text;
    for (size_t index = 1; index < shots.size(); ++index)
        text += std::to_string(shots[index].first_frame) + ":" +
                ShotTransitionKindName(shots[index].transition.kind) + " ";
    return text.empty() ? "none" : text;
}

void CheckCovers(const std::vector<DetectedShot>& shots, int64_t frames,
                 const std::string& name) {
    bool contiguous = !shots.empty() && shots.front().first_frame == 0 &&
                      shots.back().end_frame == frames;
    for (size_t index = 1; index < shots.size(); ++index)
        contiguous &= shots[index].first_frame == shots[index - 1].end_frame;
    Check(contiguous, name + ": the shots cover every frame, in order");
}

}  // namespace

int main() {
    Test("the thumbnail keeps the displayed shape, both sides even", [] {
        int32_t w = 0, h = 0;
        ShotThumbnailSize(1920, 1080, w, h);
        Check(w == 96 && h == 54, "16:9 reads 96x54");
        ShotThumbnailSize(1080, 1920, w, h);
        Check(w == 96 && h == 170, "9:16 reads 96x170, got " +
                                       std::to_string(w) + "x" +
                                       std::to_string(h));
        ShotThumbnailSize(64, 48, w, h);
        Check(w == 64 && h == 48, "a smaller picture is not enlarged");
    });

    Test("a frame repeated measures no change; another picture measures one",
         [] {
             ShotFrameTrack track = NewTrack();
             const Scene scene{3};
             const std::vector<uint8_t> picture = Picture(scene, 0);
             Add(track, picture);
             Add(track, picture);
             Add(track, Flat(0));
             Check(track.frames() == 3, "three frames measured");
             // The Bhattacharyya distance of a histogram to itself is the
             // square root of a rounding error, as in OpenCV.
             Check(track.histogram_distance[1] < 1e-3 &&
                       track.pixel_difference[1] == 0.0 &&
                       track.changed[1] == 0.0,
                   "the same picture twice: no distance");
             Check(track.histogram_distance[2] > 0.9 && track.changed[2] > 0.9,
                   "black after a textured picture: almost everything");
             Check(track.luma[2] == 0.0, "black is luma 0");
         });

    Test("an empty track has no shot, a short one has one", [] {
        Check(DetectShots(NewTrack(), {}).empty(), "no frame, no shot");
        ShotFrameTrack track = NewTrack();
        for (int64_t frame = 0; frame < 10; ++frame)
            Add(track, Picture(Scene{5}, frame));
        const std::vector<DetectedShot> shots = DetectShots(track, {});
        Check(shots.size() == 1 && shots[0].end_frame == 10 &&
                  shots[0].transition.kind == ShotTransitionKind::Start,
              "ten frames of one scene are one shot");
    });

    Test("hard cuts are found on the first frame of the new shot", [] {
        ShotFrameTrack track = NewTrack();
        const Scene scenes[] = {
            {11, 1.0, 0.9, 0.8}, {23, 0.7, 1.0, 1.1}, {37, 1.1, 0.8, 0.6}};
        for (int64_t frame = 0; frame < 150; ++frame)
            Add(track, Picture(scenes[frame / 50], frame));
        const std::vector<DetectedShot> shots = DetectShots(track, {});
        CheckCovers(shots, 150, "cuts");
        Check(BoundariesOf(shots) == std::vector<int64_t>{50, 100},
              "two cuts at 50 and 100, got " + Describe(shots));
        for (size_t index = 1; index < shots.size(); ++index)
            Check(shots[index].transition.kind == ShotTransitionKind::Cut &&
                      shots[index].transition.first_frame ==
                          shots[index].first_frame - 1 &&
                      shots[index].transition.last_frame ==
                          shots[index].first_frame,
                  "a cut, spanning the frame before and the frame at it");
    });

    Test("a subject that jumps on a fixed ground is a jump cut", [] {
        ShotFrameTrack track = NewTrack();
        Scene ground{41, 0.9, 0.95, 1.0, 0.0};
        const Scene subject{43, 1.2, 0.8, 0.7, 0.0};
        for (int64_t frame = 0; frame < 120; ++frame) {
            std::vector<uint8_t> rgb = Picture(ground, frame);
            const std::vector<uint8_t> figure = Picture(subject, frame);
            const int32_t left = frame < 60 ? 10 : 46;
            for (int32_t y = 8; y < 46; ++y)
                for (int32_t x = left; x < left + 34; ++x)
                    for (int32_t c = 0; c < 3; ++c) {
                        const size_t index =
                            (static_cast<size_t>(y) * kWidth + x) * 3 + c;
                        rgb[index] = figure[index];
                    }
            Add(track, rgb);
        }
        const std::vector<DetectedShot> shots = DetectShots(track, {});
        Check(BoundariesOf(shots) == std::vector<int64_t>{60},
              "one boundary at 60, got " + Describe(shots));
        Check(shots.size() == 2 &&
                  shots[1].transition.kind == ShotTransitionKind::Jump,
              "named a jump cut");
    });

    // RF5: a talking head that moves a little between the two halves of a
    // jump cut changes a tenth of the picture; the original asked 0.17.
    Test("a small jump of the subject is a jump cut", [] {
        ShotFrameTrack track = NewTrack();
        const Scene ground{45, 0.9, 0.95, 1.0, 0.0};
        const Scene subject{47, 1.2, 0.8, 0.7, 0.0};
        for (int64_t frame = 0; frame < 120; ++frame) {
            std::vector<uint8_t> rgb = Picture(ground, frame);
            const std::vector<uint8_t> figure = Picture(subject, frame);
            const int32_t left = frame < 60 ? 20 : 40;
            for (int32_t y = 16; y < 38; ++y)
                for (int32_t x = left; x < left + 16; ++x)
                    for (int32_t c = 0; c < 3; ++c) {
                        const size_t index =
                            (static_cast<size_t>(y) * kWidth + x) * 3 + c;
                        rgb[index] = figure[index];
                    }
            Add(track, rgb);
        }
        Check(track.changed[60] > 0.10 && track.changed[60] < 0.17,
              "the jump changes between 0.10 and 0.17 of the picture, got " +
                  std::to_string(track.changed[60]));
        const std::vector<DetectedShot> shots = DetectShots(track, {});
        Check(BoundariesOf(shots) == std::vector<int64_t>{60},
              "one boundary at 60, got " + Describe(shots));
        Check(shots.size() == 2 &&
                  shots[1].transition.kind == ShotTransitionKind::Jump,
              "named a jump cut");
    });

    // RF5: photos cut every 6 frames (0.24 s, under the 0.35 s minimum),
    // where only a name changes on the same wall. Still between the cuts,
    // each one is a shot; the same burst over a moving picture is not.
    {
        const auto burst = [](double drift) {
            ShotFrameTrack track = NewTrack();
            const Scene wall{101, 0.95, 0.95, 0.95, drift};
            for (int64_t frame = 0; frame < 90; ++frame) {
                const int64_t still =
                    frame < 30 ? 0 : (frame < 66 ? 1 + (frame - 30) / 6 : 7);
                std::vector<uint8_t> rgb = Picture(wall, frame);
                const std::vector<uint8_t> name =
                    Picture(Scene{static_cast<uint32_t>(200 + still),
                                  0.5 + 0.2 * (still % 3), 0.6,
                                  0.9 - 0.2 * (still % 2), 0.0},
                            0);
                for (int32_t y = 30; y < 52; ++y)
                    for (int32_t x = 18; x < 78; ++x)
                        for (int32_t c = 0; c < 3; ++c) {
                            const size_t index =
                                (static_cast<size_t>(y) * kWidth + x) * 3 + c;
                            rgb[index] = name[index];
                        }
                Add(track, rgb);
            }
            return track;
        };
        Test("a burst of still pictures keeps every cut", [&] {
            const ShotFrameTrack track = burst(0.0);
            const std::vector<DetectedShot> shots = DetectShots(track, {});
            CheckCovers(shots, 90, "burst");
            Check(BoundariesOf(shots) ==
                      std::vector<int64_t>{30, 36, 42, 48, 54, 60, 66},
                  "a cut every 6 frames from 30 to 66, got " + Describe(shots) +
                      " (changed " + std::to_string(track.changed[36]) +
                      ", histogram " +
                      std::to_string(track.histogram_distance[36]) + ")");
        });
        Test("the same burst over a moving picture keeps no short shot", [&] {
            const ShotFrameTrack track = burst(0.6);
            const std::vector<DetectedShot> shots = DetectShots(track, {});
            bool longEnough = true;
            for (size_t index = 1; index + 1 < shots.size(); ++index)
                longEnough &=
                    shots[index].end_frame - shots[index].first_frame >= 9;
            Check(longEnough && shots.size() < 8,
                  "no shot under 9 frames, got " + Describe(shots));
        });
    }

    // A dip through a colour as an editor makes it (and as the engine's
    // dip_to_color does): down to the colour and straight back up. A long
    // hold of black between the two halves reads otherwise in the original
    // as in this port -- a dissolve to black, then a blur (RF1).
    Test("a fade through black is one boundary, named, with its colour", [] {
        ShotFrameTrack track = NewTrack();
        const Scene a{51}, b{53, 0.8, 1.0, 1.1};
        for (int64_t frame = 0; frame < 60; ++frame)
            Add(track, Picture(a, frame));
        for (int64_t k = 1; k <= 6; ++k)
            Add(track, Mix(Picture(a, 59 + k), Flat(0), k / 6.0));
        for (int64_t k = 1; k <= 6; ++k)
            Add(track, Mix(Flat(0), Picture(b, 65 + k), k / 6.0));
        for (int64_t frame = 72; frame < 140; ++frame)
            Add(track, Picture(b, frame));
        const std::vector<DetectedShot> shots = DetectShots(track, {});
        CheckCovers(shots, 140, "fade");
        Check(shots.size() == 2, "one boundary, got " + Describe(shots));
        if (shots.size() == 2) {
            Check(shots[1].first_frame >= 60 && shots[1].first_frame <= 72,
                  "inside the fade, got " + Describe(shots));
            Check(shots[1].transition.kind == ShotTransitionKind::Fade &&
                      shots[1].transition.via == "black",
                  "a fade through black, got " +
                      std::string(
                          ShotTransitionKindName(shots[1].transition.kind)) +
                      " " + shots[1].transition.via);
        }
    });

    Test("a fade through white names white", [] {
        ShotFrameTrack track = NewTrack();
        const Scene a{61}, b{67, 0.7, 0.9, 1.2};
        for (int64_t frame = 0; frame < 60; ++frame)
            Add(track, Picture(a, frame));
        for (int64_t k = 1; k <= 6; ++k)
            Add(track, Mix(Picture(a, 59 + k), Flat(255), k / 6.0));
        for (int64_t k = 1; k <= 6; ++k)
            Add(track, Mix(Flat(255), Picture(b, 65 + k), k / 6.0));
        for (int64_t frame = 72; frame < 140; ++frame)
            Add(track, Picture(b, frame));
        const std::vector<DetectedShot> shots = DetectShots(track, {});
        Check(shots.size() == 2 &&
                  shots[1].transition.kind == ShotTransitionKind::Fade &&
                  shots[1].transition.via == "white",
              "one fade through white, got " + Describe(shots));
    });

    Test("a dissolve is one boundary inside the blend, named", [] {
        ShotFrameTrack track = NewTrack();
        // Two held shots: two that pan the same way while they blend read
        // as a slide, in the original as here.
        const Scene a{71, 1.0, 0.9, 0.8, 0.0}, b{79, 0.7, 1.0, 1.2, 0.0};
        for (int64_t frame = 0; frame < 60; ++frame)
            Add(track, Picture(a, frame));
        for (int64_t k = 1; k <= 12; ++k)
            Add(track, Mix(Picture(a, 59 + k), Picture(b, 59 + k), k / 13.0));
        for (int64_t frame = 72; frame < 140; ++frame)
            Add(track, Picture(b, frame));
        const std::vector<DetectedShot> shots = DetectShots(track, {});
        CheckCovers(shots, 140, "dissolve");
        Check(shots.size() == 2, "one boundary, got " + Describe(shots));
        if (shots.size() == 2) {
            Check(shots[1].first_frame >= 60 && shots[1].first_frame <= 72,
                  "inside the blend, got " + Describe(shots));
            Check(shots[1].transition.kind == ShotTransitionKind::Dissolve,
                  "named a dissolve, got " + Describe(shots));
            Check(shots[1].transition.last_frame >
                      shots[1].transition.first_frame + 1,
                  "spanning more than one frame");
        }
    });

    Test("a wipe is one boundary, named", [] {
        ShotFrameTrack track = NewTrack();
        const Scene a{81, 1.0, 0.95, 0.85, 0.0}, b{89, 0.75, 1.0, 1.15, 0.0};
        for (int64_t frame = 0; frame < 60; ++frame)
            Add(track, Picture(a, frame));
        for (int64_t k = 1; k <= 15; ++k) {
            std::vector<uint8_t> rgb = Picture(a, 59 + k);
            const std::vector<uint8_t> next = Picture(b, 59 + k);
            const int32_t edge = static_cast<int32_t>(kWidth * k / 16);
            for (int32_t y = 0; y < kHeight; ++y)
                for (int32_t x = 0; x < edge; ++x)
                    for (int32_t c = 0; c < 3; ++c) {
                        const size_t index =
                            (static_cast<size_t>(y) * kWidth + x) * 3 + c;
                        rgb[index] = next[index];
                    }
            Add(track, rgb);
        }
        for (int64_t frame = 75; frame < 140; ++frame)
            Add(track, Picture(b, frame));
        const std::vector<DetectedShot> shots = DetectShots(track, {});
        Check(shots.size() == 2, "one boundary, got " + Describe(shots));
        if (shots.size() == 2)
            Check(shots[1].transition.kind == ShotTransitionKind::Wipe ||
                      shots[1].transition.kind == ShotTransitionKind::Slide,
                  "named a wipe, got " + Describe(shots));
    });

    // The new picture comes in from the right: it pushes the old one out
    // (push), slides over it (cover), or the old one slides away from over
    // it (reveal).
    for (const char* mode : {"push", "cover", "reveal"}) {
        Test(
            std::string("a ") + mode + " slide is one boundary, named", [mode] {
                const std::string how = mode;
                ShotFrameTrack track = NewTrack();
                const Scene a{81, 1.0, 0.95, 0.85, 0.0},
                    b{89, 0.75, 1.0, 1.15, 0.0};
                const std::vector<uint8_t> old = Picture(a, 0),
                                           next = Picture(b, 0);
                for (int64_t frame = 0; frame < 60; ++frame) {
                    Add(track, Picture(a, frame));
                }
                for (int64_t k = 1; k <= 15; ++k) {
                    const int32_t offset =
                        static_cast<int32_t>(kWidth * k / 16);
                    const int32_t seam = kWidth - offset;
                    std::vector<uint8_t> rgb(old.size());
                    for (int32_t y = 0; y < kHeight; ++y) {
                        for (int32_t x = 0; x < kWidth; ++x) {
                            const bool fromOld = x < seam;
                            int32_t sx = x;
                            if (fromOld && how != "cover") {
                                sx = x + offset;  // the old picture moves away
                            }
                            if (!fromOld && how != "reveal") {
                                sx = x - seam;  // the new picture moves in
                            }
                            const std::vector<uint8_t>& from =
                                fromOld ? old : next;
                            for (int32_t c = 0; c < 3; ++c) {
                                rgb[(static_cast<size_t>(y) * kWidth + x) * 3 +
                                    c] = from[(static_cast<size_t>(y) * kWidth +
                                               sx) *
                                                  3 +
                                              c];
                            }
                        }
                    }
                    Add(track, rgb);
                }
                for (int64_t frame = 75; frame < 140; ++frame) {
                    Add(track, Picture(b, frame));
                }
                const std::vector<DetectedShot> shots = DetectShots(track, {});
                Check(shots.size() == 2,
                      "one boundary, got " + Describe(shots));
                if (shots.size() == 2) {
                    Check(
                        shots[1].transition.kind == ShotTransitionKind::Slide ||
                            shots[1].transition.kind ==
                                ShotTransitionKind::Wipe,
                        "named a slide, got " + Describe(shots));
                }
            });
    }

    Test("a flash of one or two frames is not a cut", [] {
        for (int64_t length : {1, 2}) {
            ShotFrameTrack track = NewTrack();
            const Scene scene{91};
            for (int64_t frame = 0; frame < 100; ++frame)
                Add(track, frame >= 50 && frame < 50 + length
                               ? Mix(Picture(scene, frame), Flat(255), 0.85)
                               : Picture(scene, frame));
            const std::vector<DetectedShot> shots = DetectShots(track, {});
            Check(shots.size() == 1, "a flash of " + std::to_string(length) +
                                         " frame(s): no boundary, got " +
                                         Describe(shots));
        }
    });

    Test("a title appearing on a fixed ground is not a cut", [] {
        ShotFrameTrack track = NewTrack();
        const Scene ground{97, 0.9, 0.9, 1.0, 0.0};
        for (int64_t frame = 0; frame < 120; ++frame) {
            std::vector<uint8_t> rgb = Picture(ground, frame);
            if (frame >= 60)
                for (int32_t y = 40; y < 48; ++y)
                    for (int32_t x = 20; x < 76; ++x)
                        for (int32_t c = 0; c < 3; ++c)
                            rgb[(static_cast<size_t>(y) * kWidth + x) * 3 + c] =
                                (x / 3 + y) % 4 == 0 ? 20 : 245;
            Add(track, rgb);
        }
        const std::vector<DetectedShot> shots = DetectShots(track, {});
        Check(shots.size() == 1,
              "the title is drawn over the shot, got " + Describe(shots));
    });

    // RF5: stage lights or a string of bulbs switching on one scene change
    // the brightness of the whole frame at once; its detail stays where it
    // was. The original read a hard cut there.
    Test("the light switching on one scene is not a cut", [] {
        ShotFrameTrack track = NewTrack();
        const Scene stage{103, 0.8, 0.7, 1.0, 0.0};
        for (int64_t frame = 0; frame < 120; ++frame) {
            std::vector<uint8_t> rgb = Picture(stage, frame);
            if (frame >= 40 && frame < 80) {
                for (uint8_t& value : rgb) {
                    value = Clamp(value * 0.6 + 8.0);
                }
            }
            Add(track, rgb);
        }
        const std::vector<DetectedShot> shots = DetectShots(track, {});
        Check(shots.size() == 1,
              "the light goes down at 40 and up at 80 on one shot, got " +
                  Describe(shots));
    });

    // RF5: the picture under a title cut to black darkens the frame as much,
    // but its ground turns flat: a cut, which the light rule leaves alone.
    Test("a picture cut to black under a title keeps its cut", [] {
        ShotFrameTrack track = NewTrack();
        const Scene ground{107, 1.0, 0.9, 0.8, 0.0};
        for (int64_t frame = 0; frame < 120; ++frame) {
            std::vector<uint8_t> rgb =
                frame < 60 ? Picture(ground, frame) : Flat(0);
            for (int32_t y = 20; y < 34; ++y) {
                for (int32_t x = 20; x < 76; ++x) {
                    for (int32_t c = 0; c < 3; ++c) {
                        rgb[(static_cast<size_t>(y) * kWidth + x) * 3 + c] =
                            (x / 3 + y) % 4 == 0 ? 20 : 245;
                    }
                }
            }
            Add(track, rgb);
        }
        const std::vector<DetectedShot> shots = DetectShots(track, {});
        Check(BoundariesOf(shots) == std::vector<int64_t>{60},
              "one boundary at 60, got " + Describe(shots));
    });

    // RF5: in a fast edit, a short shot that holds still between two cuts
    // is a shot. The original read a soft one as the middle of a blur or a
    // flash, and kept one boundary for the two cuts.
    Test("a soft shot of six frames between two cuts keeps both cuts", [] {
        ShotFrameTrack track = NewTrack();
        const Scene a{71}, b{73, 0.9, 1.0, 1.1, 0.0}, c{79, 1.1, 0.9, 0.8};
        for (int64_t frame = 0; frame < 100; ++frame) {
            if (frame < 60) {
                Add(track, Picture(a, frame));
            } else if (frame < 66) {
                Add(track, Soft(Picture(b, frame), 0.35));
            } else {
                Add(track, Picture(c, frame));
            }
        }
        const std::vector<DetectedShot> shots = DetectShots(track, {});
        Check(BoundariesOf(shots) == std::vector<int64_t>({60, 66}),
              "cuts at 60 and 66, got " + Describe(shots));
    });

    Test("a shot of four frames cut in, then burnt to white, keeps its cut",
         [] {
             ShotFrameTrack track = NewTrack();
             const Scene a{83}, b{89, 0.9, 1.0, 1.1, 0.0}, c{97, 1.1, 0.9, 0.8};
             for (int64_t frame = 0; frame < 40; ++frame) {
                 Add(track, Picture(a, frame));
             }
             const std::vector<uint8_t> still = Soft(Picture(b, 40), 0.35);
             for (int64_t frame = 40; frame < 44; ++frame) {
                 Add(track, still);
             }
             Add(track, Mix(still, Flat(255), 0.6));
             Add(track, Flat(250));
             Add(track, Mix(Flat(255), Picture(c, 46), 0.5));
             for (int64_t frame = 47; frame < 110; ++frame) {
                 Add(track, Picture(c, frame));
             }
             const std::vector<DetectedShot> shots = DetectShots(track, {});
             const std::vector<int64_t> found = BoundariesOf(shots);
             Check(
                 found.size() == 2 && found[0] == 40 && found[1] >= 44 &&
                     found[1] <= 47,
                 "a cut at 40, then the burn to white, got " + Describe(shots));
         });

    Test("without the gradual pass, only hard cuts are looked for", [] {
        ShotFrameTrack track = NewTrack();
        // Two held shots: two that pan the same way while they blend read
        // as a slide, in the original as here.
        const Scene a{71, 1.0, 0.9, 0.8, 0.0}, b{79, 0.7, 1.0, 1.2, 0.0};
        for (int64_t frame = 0; frame < 60; ++frame)
            Add(track, Picture(a, frame));
        for (int64_t k = 1; k <= 12; ++k)
            Add(track, Mix(Picture(a, 59 + k), Picture(b, 59 + k), k / 13.0));
        for (int64_t frame = 72; frame < 140; ++frame)
            Add(track, Picture(b, frame));
        ShotDetectionSettings settings;
        settings.gradual = false;
        const std::vector<DetectedShot> shots = DetectShots(track, settings);
        Check(shots.size() == 1,
              "a dissolve has no hard cut, got " + Describe(shots));
    });

    Test("a cut on a mark counts within one frame, not a tick more", [] {
        const RationalTime tolerance(1, 25);
        const std::vector<RationalTime> marks = {{50, 100}, {150, 100}};
        const CutsOnMarks counted = CountCutsOnMarks(
            {{46, 100}, {54, 100}, {155, 100}, {1000, 100}}, marks, tolerance);
        Check(counted.cuts == 4 && counted.on_marks == 2,
              "0.46 and 0.54 s are on 0.5 s, 1.55 s is not on 1.5 s (got " +
                  std::to_string(counted.on_marks) + ")");
        const CutsOnMarks edge =
            CountCutsOnMarks({{25 * 4 + 1, 100 * 25}}, {{0, 1}}, tolerance);
        Check(edge.on_marks == 0, "one tick past a frame is off the mark");
        const CutsOnMarks exact =
            CountCutsOnMarks({{4, 100}}, {{0, 1}}, tolerance);
        Check(exact.on_marks == 1, "exactly one frame away is on it");
    });

    Test("the cache answers for the file it measured, in this format", [] {
        const std::string report = "{\"media_id\":\"M\",\"version\":1}";
        const std::string cache = CutMeasureCacheContents(report, 1234);
        const std::string path =
            "shot_boundaries_cache_" + std::to_string(::getpid()) + ".json";
        {
            FILE* file = std::fopen(path.c_str(), "wb");
            std::fwrite(cache.data(), 1, cache.size(), file);
            std::fclose(file);
        }
        std::string read;
        Check(ReadCutMeasureCache(path, 1234, read) && read == report,
              "read back as written");
        Check(!ReadCutMeasureCache(path, 1235, read),
              "another file's size is measured again");
        Check(!ReadCutMeasureCache(path + ".absent", 1234, read),
              "no cache, nothing read");
        std::remove(path.c_str());
    });

    return failures == 0 ? 0 : 1;
}
