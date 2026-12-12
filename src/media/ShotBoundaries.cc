// REFERENCE-2026-11 RF2 -- docs/roadmap/REFERENCE-2026-11.md.
//
// Ported from rea-video (https://github.com/JuneYaooo/rea-video, commit
// 70a0d5e: rea_video/shots.py and rea_video/transitions.py), licensed under
// the Apache License, Version 2.0; copyright 2026 JuneYaooo. Modified by the
// CUTMACHINE authors: rewritten in C++ without OpenCV or numpy (see
// ShotBoundaries.h for what changed and why). The original's comments are
// kept, shortened, beside the code they explain; each function names the one
// it ports, so the two can be read side by side.

#include "ShotBoundaries.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <numeric>
#include <optional>

namespace {

// ---------------------------------------------------------------------
// Pictures and small statistics.
// ---------------------------------------------------------------------

// A grey thumbnail, possibly a crop of a bigger one.
struct Thumb {
    const uint8_t* pixels = nullptr;
    int32_t width = 0;
    int32_t height = 0;
    int32_t stride = 0;
    uint8_t at(int32_t y, int32_t x) const { return pixels[y * stride + x]; }
};

// A float picture, row-major.
struct Plane {
    int32_t width = 0;
    int32_t height = 0;
    std::vector<float> values;
    float& at(int32_t y, int32_t x) { return values[y * width + x]; }
    float at(int32_t y, int32_t x) const { return values[y * width + x]; }
};

Plane ToPlane(const Thumb& thumb) {
    Plane plane{thumb.width, thumb.height, {}};
    plane.values.resize(static_cast<size_t>(thumb.width) * thumb.height);
    for (int32_t y = 0; y < thumb.height; ++y)
        for (int32_t x = 0; x < thumb.width; ++x)
            plane.at(y, x) = thumb.at(y, x);
    return plane;
}

double Mean(const std::vector<double>& values) {
    if (values.empty()) return 0.0;
    return std::accumulate(values.begin(), values.end(), 0.0) /
           static_cast<double>(values.size());
}

double PlaneMean(const Plane& plane) {
    double sum = 0.0;
    for (float value : plane.values) sum += value;
    return plane.values.empty() ? 0.0 : sum / plane.values.size();
}

// Population standard deviation, numpy's default.
double PlaneStd(const Plane& plane) {
    const double mean = PlaneMean(plane);
    double sum = 0.0;
    for (float value : plane.values) sum += (value - mean) * (value - mean);
    return plane.values.empty() ? 0.0 : std::sqrt(sum / plane.values.size());
}

double ThumbStd(const Thumb& thumb) { return PlaneStd(ToPlane(thumb)); }

// numpy.median: the mean of the two middle values for an even count.
double Median(std::vector<double> values) {
    if (values.empty()) return 0.0;
    const size_t middle = values.size() / 2;
    std::nth_element(values.begin(), values.begin() + middle, values.end());
    const double upper = values[middle];
    if (values.size() % 2 == 1) return upper;
    const double lower =
        *std::max_element(values.begin(), values.begin() + middle);
    return (lower + upper) / 2.0;
}

// numpy.percentile with its default linear interpolation.
double Percentile(std::vector<double> values, double percent) {
    if (values.empty()) return 0.0;
    std::sort(values.begin(), values.end());
    const double position = percent / 100.0 * (values.size() - 1);
    const size_t below = static_cast<size_t>(std::floor(position));
    const size_t above = std::min(below + 1, values.size() - 1);
    const double fraction = position - below;
    return values[below] + (values[above] - values[below]) * fraction;
}

// numpy.corrcoef of two series: NaN when either is constant, which then
// fails every comparison, as it does in the original.
double Correlation(const std::vector<double>& a, const std::vector<double>& b) {
    const double meanA = Mean(a);
    const double meanB = Mean(b);
    double covariance = 0.0, varianceA = 0.0, varianceB = 0.0;
    for (size_t index = 0; index < a.size(); ++index) {
        covariance += (a[index] - meanA) * (b[index] - meanB);
        varianceA += (a[index] - meanA) * (a[index] - meanA);
        varianceB += (b[index] - meanB) * (b[index] - meanB);
    }
    if (varianceA <= 0.0 || varianceB <= 0.0)
        return std::numeric_limits<double>::quiet_NaN();
    return covariance / std::sqrt(varianceA * varianceB);
}

std::vector<double> Ramp(size_t count) {
    std::vector<double> ramp(count);
    for (size_t index = 0; index < count; ++index) ramp[index] = index;
    return ramp;
}

// Python's round(): halves to even.
int64_t RoundHalfEven(double value) {
    return static_cast<int64_t>(std::nearbyint(value));
}

double Round3(double value) { return std::nearbyint(value * 1000.0) / 1000.0; }

// Mean absolute difference of two pictures of one size (_mad).
double MeanAbsoluteDifference(const Thumb& a, const Thumb& b) {
    double sum = 0.0;
    for (int32_t y = 0; y < a.height; ++y)
        for (int32_t x = 0; x < a.width; ++x)
            sum += std::abs(static_cast<int>(a.at(y, x)) - b.at(y, x));
    return sum / (static_cast<double>(a.width) * a.height);
}

double MeanAbsoluteDifference(const Plane& a, const Plane& b) {
    double sum = 0.0;
    for (size_t index = 0; index < a.values.size(); ++index)
        sum += std::abs(a.values[index] - b.values[index]);
    return a.values.empty() ? 0.0 : sum / a.values.size();
}

// OpenCV's INTER_AREA resampling to a smaller size: each output pixel is the
// area-weighted mean of the input pixels it covers. Separable. With
// `roundToBytes`, the result is rounded as an 8-bit output would be
// (cv2.resize of a uint8 picture), halves to even.
Plane ResizeArea(const Plane& input, int32_t width, int32_t height,
                 bool roundToBytes) {
    const auto weights = [](int32_t from, int32_t to) {
        // weights[o] = list of (input index, weight) for output index o.
        std::vector<std::vector<std::pair<int32_t, double>>> table(to);
        const double scale = static_cast<double>(from) / to;
        for (int32_t out = 0; out < to; ++out) {
            const double begin = out * scale;
            const double end = (out + 1) * scale;
            for (int32_t in = static_cast<int32_t>(std::floor(begin));
                 in < std::min(from, static_cast<int32_t>(std::ceil(end)));
                 ++in) {
                const double covered =
                    std::min<double>(end, in + 1) - std::max<double>(begin, in);
                if (covered > 1e-12)
                    table[out].push_back({in, covered / scale});
            }
        }
        return table;
    };
    const auto columns = weights(input.width, width);
    const auto rows = weights(input.height, height);
    Plane horizontal{width, input.height, {}};
    horizontal.values.assign(static_cast<size_t>(width) * input.height, 0.0f);
    for (int32_t y = 0; y < input.height; ++y)
        for (int32_t x = 0; x < width; ++x) {
            double sum = 0.0;
            for (const auto& [in, weight] : columns[x])
                sum += input.at(y, in) * weight;
            horizontal.at(y, x) = static_cast<float>(sum);
        }
    Plane output{width, height, {}};
    output.values.assign(static_cast<size_t>(width) * height, 0.0f);
    for (int32_t y = 0; y < height; ++y)
        for (int32_t x = 0; x < width; ++x) {
            double sum = 0.0;
            for (const auto& [in, weight] : rows[y])
                sum += horizontal.at(in, x) * weight;
            output.at(y, x) = roundToBytes
                                  ? static_cast<float>(std::clamp<double>(
                                        std::nearbyint(sum), 0.0, 255.0))
                                  : static_cast<float>(sum);
        }
    return output;
}

// The grid of transitions.py: 6 blocks across, 8 down.
constexpr int32_t kGridWidth = 6;
constexpr int32_t kGridHeight = 8;

// Per-block mean |a - b|, taking the best of a few small shifts so that
// ordinary motion in the shot does not count as a different picture
// (block_diff).
Plane BlockDifference(const Plane& a, const Plane& b, int32_t shift = 2) {
    const int32_t h = a.height, w = a.width;
    Plane best;
    const int32_t shifts[5][2] = {
        {0, 0}, {shift, 0}, {-shift, 0}, {0, shift}, {0, -shift}};
    for (const auto& offset : shifts) {
        const int32_t dx = offset[0], dy = offset[1];
        Plane difference{w - 2 * shift, h - 2 * shift, {}};
        difference.values.resize(static_cast<size_t>(difference.width) *
                                 difference.height);
        for (int32_t y = shift; y < h - shift; ++y)
            for (int32_t x = shift; x < w - shift; ++x) {
                // numpy.roll(b, (dy, dx)): the value at (y, x) comes from
                // (y - dy, x - dx), wrapping.
                const int32_t sy = ((y - dy) % h + h) % h;
                const int32_t sx = ((x - dx) % w + w) % w;
                difference.at(y - shift, x - shift) =
                    std::abs(a.at(y, x) - b.at(sy, sx));
            }
        Plane cells = ResizeArea(difference, kGridWidth, kGridHeight, false);
        if (best.values.empty()) {
            best = std::move(cells);
        } else {
            for (size_t index = 0; index < best.values.size(); ++index)
                best.values[index] =
                    std::min(best.values[index], cells.values[index]);
        }
    }
    return best;
}

// True when b is (mostly) a moved copy of a: camera or subject motion
// rather than new content (motion_explains). The original warps b by
// Farneback's dense optical flow; this matches each 8-pixel block of a in b
// within 6 pixels instead, which on the twelve timelines of RF1 changed no
// boundary.
bool MotionExplains(const Plane& a, const Plane& b) {
    constexpr int32_t kBlock = 8;
    constexpr int32_t kSearch = 6;
    const int32_t h = a.height, w = a.width;
    Plane warped = b;
    for (int32_t y = 0; y + kBlock <= h; y += kBlock)
        for (int32_t x = 0; x + kBlock <= w; x += kBlock) {
            double bestCost = -1.0;
            int32_t bestY = y, bestX = x;
            for (int32_t dy = -kSearch; dy <= kSearch; dy += 2)
                for (int32_t dx = -kSearch; dx <= kSearch; dx += 2) {
                    const int32_t yy = y + dy, xx = x + dx;
                    if (yy < 0 || xx < 0 || yy + kBlock > h || xx + kBlock > w)
                        continue;
                    double cost = 0.0;
                    for (int32_t by = 0; by < kBlock; ++by)
                        for (int32_t bx = 0; bx < kBlock; ++bx)
                            cost += std::abs(b.at(yy + by, xx + bx) -
                                             a.at(y + by, x + bx));
                    if (bestCost < 0.0 || cost < bestCost) {
                        bestCost = cost;
                        bestY = yy;
                        bestX = xx;
                    }
                }
            for (int32_t by = 0; by < kBlock; ++by)
                for (int32_t bx = 0; bx < kBlock; ++bx)
                    warped.at(y + by, x + bx) = b.at(bestY + by, bestX + bx);
        }
    constexpr int32_t kMargin = 4;
    double before = 0.0, after = 0.0;
    int64_t count = 0;
    for (int32_t y = kMargin; y < h - kMargin; ++y)
        for (int32_t x = kMargin; x < w - kMargin; ++x) {
            before += std::abs(b.at(y, x) - a.at(y, x));
            after += std::abs(warped.at(y, x) - a.at(y, x));
            ++count;
        }
    if (count == 0) return false;
    return after / count < 0.45 * (before / count);
}

// The two frames show the same scene under different light (a lamp switched
// on, an exposure ramp, a colour flash over the picture): block by block the
// detail still lines up once brightness is taken out (same_structure).
bool SameStructure(const Plane& a, const Plane& b) {
    const int32_t h = a.height, w = a.width;
    const int32_t by = std::max(4, h / kGridHeight);
    const int32_t bx = std::max(4, w / kGridWidth);
    int32_t good = 0, total = 0;
    for (int32_t y = 0; y <= h - by; y += by)
        for (int32_t x = 0; x <= w - bx; x += bx) {
            double meanP = 0.0, meanQ = 0.0;
            for (int32_t yy = y; yy < y + by; ++yy)
                for (int32_t xx = x; xx < x + bx; ++xx) {
                    meanP += a.at(yy, xx);
                    meanQ += b.at(yy, xx);
                }
            const double cells = static_cast<double>(by) * bx;
            meanP /= cells;
            meanQ /= cells;
            double varP = 0.0, varQ = 0.0, cov = 0.0;
            for (int32_t yy = y; yy < y + by; ++yy)
                for (int32_t xx = x; xx < x + bx; ++xx) {
                    const double p = a.at(yy, xx) - meanP;
                    const double q = b.at(yy, xx) - meanQ;
                    varP += p * p;
                    varQ += q * q;
                    cov += p * q;
                }
            const double sp = std::sqrt(varP / cells);
            const double sq = std::sqrt(varQ / cells);
            if (sp < 4.0 || sq < 4.0) continue;  // flat block
            ++total;
            if ((cov / cells) / (sp * sq) > 0.6) ++good;
        }
    return total >= 6 && static_cast<double>(good) / total > 0.5;
}

// RF5 -- the two frames across a hard cut show one scene under another light:
// stage lights switching, a string of bulbs, the light leaks and exposure
// flashes of old film. Most of the frame changes brightness, and that shift
// is most of the change (a gain and an offset, not a new picture); the detail
// of almost every textured block lines up, and almost no block turns flat or
// textured, as the ground of a picture cut to black under a title does.
// Stricter than SameStructure, which a jump cut passes: its ground stands
// still and only the subject moves, so few blocks change brightness.
constexpr double kLightLinedUp = 0.8;
constexpr double kLightMostFlips = 0.2;
constexpr double kLightLeastSpread = 0.4;
constexpr double kLightLeastShift = 0.6;
// A block "changes brightness" when its mean moves by more than this, in
// 8-bit grey levels.
constexpr double kLightBlockShift = 6.0;
bool LightChange(const Plane& a, const Plane& b) {
    const int32_t h = a.height, w = a.width;
    const int32_t by = std::max(4, h / kGridHeight);
    const int32_t bx = std::max(4, w / kGridWidth);
    int32_t blocks = 0, textured = 0, linedUp = 0, flips = 0, shifted = 0;
    // sums over every pixel of the blocks: the two frames' brightness, and
    // their absolute difference
    double sumA = 0.0, sumB = 0.0, raw = 0.0;
    for (int32_t y = 0; y <= h - by; y += by) {
        for (int32_t x = 0; x <= w - bx; x += bx) {
            double meanP = 0.0, meanQ = 0.0;
            for (int32_t yy = y; yy < y + by; ++yy) {
                for (int32_t xx = x; xx < x + bx; ++xx) {
                    meanP += a.at(yy, xx);
                    meanQ += b.at(yy, xx);
                    raw += std::abs(b.at(yy, xx) - a.at(yy, xx));
                }
            }
            const double cells = static_cast<double>(by) * bx;
            sumA += meanP;
            sumB += meanQ;
            meanP /= cells;
            meanQ /= cells;
            ++blocks;
            if (std::abs(meanQ - meanP) > kLightBlockShift) {
                ++shifted;
            }
            double varP = 0.0, varQ = 0.0, cov = 0.0;
            for (int32_t yy = y; yy < y + by; ++yy) {
                for (int32_t xx = x; xx < x + bx; ++xx) {
                    const double p = a.at(yy, xx) - meanP;
                    const double q = b.at(yy, xx) - meanQ;
                    varP += p * p;
                    varQ += q * q;
                    cov += p * q;
                }
            }
            const double sp = std::sqrt(varP / cells);
            const double sq = std::sqrt(varQ / cells);
            if ((sp < 4.0) != (sq < 4.0)) {
                ++flips;
                continue;
            }
            if (sp < 4.0) {
                continue;  // flat in both
            }
            ++textured;
            if ((cov / cells) / (sp * sq) > 0.6) {
                ++linedUp;
            }
        }
    }
    if (blocks == 0 || textured < 6 || raw <= 0.0) {
        return false;
    }
    return static_cast<double>(linedUp) / textured >= kLightLinedUp &&
           static_cast<double>(flips) / blocks <= kLightMostFlips &&
           static_cast<double>(shifted) / blocks >= kLightLeastSpread &&
           std::abs(sumB - sumA) >= kLightLeastShift * raw;
}

// Mean absolute horizontal and vertical gradients (_grad).
std::pair<double, double> Gradients(const Plane& t) {
    double gx = 0.0, gy = 0.0;
    for (int32_t y = 0; y < t.height; ++y)
        for (int32_t x = 0; x + 1 < t.width; ++x)
            gx += std::abs(t.at(y, x + 1) - t.at(y, x));
    for (int32_t y = 0; y + 1 < t.height; ++y)
        for (int32_t x = 0; x < t.width; ++x)
            gy += std::abs(t.at(y + 1, x) - t.at(y, x));
    const double countX = static_cast<double>(t.height) * (t.width - 1);
    const double countY = static_cast<double>(t.height - 1) * t.width;
    return {countX > 0 ? gx / countX : 0.0, countY > 0 ? gy / countY : 0.0};
}

double Detail(const Plane& t) {
    const auto [gx, gy] = Gradients(t);
    return gx + gy;
}

// Mean absolute Laplacian (cv2.Laplacian, 3x3 cross, borders reflected
// without repeating the edge): photographic frames have detail everywhere,
// gradients do not (_texture).
double Texture(const Plane& g) {
    const auto reflect = [](int32_t index, int32_t size) {
        if (size == 1) return 0;
        if (index < 0) return -index;
        if (index >= size) return 2 * size - 2 - index;
        return index;
    };
    double sum = 0.0;
    for (int32_t y = 0; y < g.height; ++y)
        for (int32_t x = 0; x < g.width; ++x) {
            const double value = g.at(reflect(y - 1, g.height), x) +
                                 g.at(reflect(y + 1, g.height), x) +
                                 g.at(y, reflect(x - 1, g.width)) +
                                 g.at(y, reflect(x + 1, g.width)) -
                                 4.0 * g.at(y, x);
            sum += std::abs(value);
        }
    return sum / (static_cast<double>(g.width) * g.height);
}

// ---------------------------------------------------------------------
// The detector's working state: the track, its pictures cropped of static
// borders, and the per-frame score.
// ---------------------------------------------------------------------

struct Boundary {
    std::string kind;
    double strength = 0.0;
};
using Boundaries = std::map<int64_t, Boundary>;

struct Detector {
    const ShotFrameTrack& track;
    int64_t n = 0;
    double fps = 0.0;
    std::vector<Thumb> full;     // track.thumbs
    std::vector<Thumb> cropped;  // T: the picture without its borders
    std::vector<double> score;

    Plane F(int64_t index) const { return ToPlane(cropped[index]); }
    double Mad(int64_t a, int64_t b) const {
        return MeanAbsoluteDifference(cropped[a], cropped[b]);
    }
};

// (y0, y1, x0, x1) of the picture without its static borders: letterbox
// bars, a fixed banner. A border that stays the same across several shots is
// a border; in a video of one or two shots a still background is just as
// static, so there only plain bars are taken off (crop_box).
std::array<int32_t, 4> CropBox(const std::vector<Thumb>& thumbs, int64_t cuts) {
    constexpr int64_t kSamples = 48;
    const int64_t n = static_cast<int64_t>(thumbs.size());
    const int32_t h = thumbs[0].height, w = thumbs[0].width;
    if (n < 8) return {0, h, 0, w};
    const int64_t count = std::min(kSamples, n);
    std::vector<int64_t> picks;
    for (int64_t k = 0; k < count; ++k)
        picks.push_back(static_cast<int64_t>(
            count == 1 ? 0.0 : k * (static_cast<double>(n - 1) / (count - 1))));
    std::vector<int32_t> low(static_cast<size_t>(w) * h, 255);
    std::vector<int32_t> high(static_cast<size_t>(w) * h, 0);
    for (int64_t pick : picks)
        for (int32_t y = 0; y < h; ++y)
            for (int32_t x = 0; x < w; ++x) {
                const int32_t value = thumbs[pick].at(y, x);
                low[y * w + x] = std::min(low[y * w + x], value);
                high[y * w + x] = std::max(high[y * w + x], value);
            }
    std::vector<bool> rows(h), cols(w);
    for (int32_t y = 0; y < h; ++y) {
        int32_t moving = 0;
        for (int32_t x = 0; x < w; ++x)
            moving += high[y * w + x] - low[y * w + x] > 16;
        rows[y] = static_cast<double>(moving) / w > 0.08;
    }
    for (int32_t x = 0; x < w; ++x) {
        int32_t moving = 0;
        for (int32_t y = 0; y < h; ++y)
            moving += high[y * w + x] - low[y * w + x] > 16;
        cols[x] = static_cast<double>(moving) / h > 0.08;
    }
    if (cuts < 3) {
        const Plane middle = ToPlane(thumbs[n / 2]);
        for (int32_t y = 0; y < h; ++y) {
            double mean = 0.0, var = 0.0;
            for (int32_t x = 0; x < w; ++x) mean += middle.at(y, x);
            mean /= w;
            for (int32_t x = 0; x < w; ++x)
                var += (middle.at(y, x) - mean) * (middle.at(y, x) - mean);
            if (std::sqrt(var / w) >= 8.0) rows[y] = true;
        }
        for (int32_t x = 0; x < w; ++x) {
            double mean = 0.0, var = 0.0;
            for (int32_t y = 0; y < h; ++y) mean += middle.at(y, x);
            mean /= h;
            for (int32_t y = 0; y < h; ++y)
                var += (middle.at(y, x) - mean) * (middle.at(y, x) - mean);
            if (std::sqrt(var / h) >= 8.0) cols[x] = true;
        }
    }
    const auto first = [](const std::vector<bool>& flags) {
        for (size_t index = 0; index < flags.size(); ++index)
            if (flags[index]) return static_cast<int32_t>(index);
        return -1;
    };
    const auto last = [](const std::vector<bool>& flags) {
        for (size_t index = flags.size(); index-- > 0;)
            if (flags[index]) return static_cast<int32_t>(index);
        return -1;
    };
    const int32_t y0 = first(rows), x0 = first(cols);
    if (y0 < 0 || x0 < 0) return {0, h, 0, w};
    const int32_t y1 = last(rows) + 1, x1 = last(cols) + 1;
    if ((y1 - y0) < 0.15 * h || (x1 - x0) < 0.3 * w || (y1 - y0) < 24 ||
        (x1 - x0) < 24)
        return {0, h, 0, w};  // hardly anything left: not a bordered picture
    return {y0, y1, x0, x1};
}

// For frames lo..hi: 0 = the picture at frame s, 1 = the picture at frame e
// (progress).
std::vector<double> Progress(const Detector& d, int64_t s, int64_t e,
                             int64_t lo, int64_t hi) {
    std::vector<double> out;
    for (int64_t m = lo; m <= hi; ++m) {
        const double da = d.Mad(m, s);
        const double db = d.Mad(m, e);
        out.push_back(static_cast<float>(da / (da + db + 1e-6)));
    }
    return out;
}

int64_t FirstAtLeast(const std::vector<double>& values, double threshold) {
    for (size_t index = 0; index < values.size(); ++index)
        if (values[index] >= threshold) return static_cast<int64_t>(index);
    return 0;  // numpy.argmax of all-False
}

// (last frame still the old picture, first frame fully the new one, frame
// where the new one takes over) (_tight).
std::array<int64_t, 3> Tight(const std::vector<double>& u, int64_t lo) {
    const int64_t half = FirstAtLeast(u, 0.5);
    int64_t s = half;
    while (s > 0 && u[s - 1] > 0.12) --s;
    int64_t e = half;
    while (e < static_cast<int64_t>(u.size()) - 1 && u[e] < 0.88) ++e;
    return {lo + std::max<int64_t>(0, s - 1), lo + e, lo + half};
}

constexpr double kPlateau = 0.3;
constexpr double kMinChanged = 0.5;
constexpr double kSpanPlateau = 0.4;
constexpr double kMinEffectSeconds = 0.25;

// Transitions with no hard cut inside: (start frame, end frame, boundary
// frame). A window whose two ends are different pictures, steady before and
// after, passing from one to the other in between (find_gradual).
std::vector<std::array<int64_t, 3>> FindGradual(
    const Detector& d, const std::vector<int64_t>& taken) {
    const int64_t n = d.n;
    std::vector<Plane> small;
    small.reserve(n);
    for (int64_t index = 0; index < n; ++index)
        small.push_back(ResizeArea(d.F(index), 12, 16, true));
    std::vector<std::array<int64_t, 3>> found;
    for (double seconds : {0.2, 0.35, 0.6, 1.0, 1.5}) {
        const int64_t L = std::max<int64_t>(4, RoundHalfEven(seconds * d.fps));
        const int64_t pad = std::max<int64_t>(3, L / 2);
        const int64_t step = std::max<int64_t>(1, L / 5);
        for (int64_t s = pad; s < n - L - pad; s += step) {
            const int64_t e = s + L;
            bool skip = false;
            for (int64_t b : taken)
                if (s - pad <= b && b <= e + pad) skip = true;
            for (const auto& f : found)
                if (f[0] - pad <= s + L / 2 && s + L / 2 <= f[1] + pad)
                    skip = true;
            if (skip) continue;
            const double dab = MeanAbsoluteDifference(small[s], small[e]);
            if (dab < 10.0) continue;  // the two ends look alike
            if (MeanAbsoluteDifference(small[s - pad], small[s]) >
                    kPlateau * dab ||
                MeanAbsoluteDifference(small[e + pad], small[e]) >
                    kPlateau * dab)
                continue;
            const Plane A = d.F(s), B = d.F(e);
            const Plane bd = BlockDifference(A, B);
            std::vector<double> cells(bd.values.begin(), bd.values.end());
            const double limit = std::max(10.0, 0.5 * Median(cells));
            int32_t changed = 0;
            for (double cell : cells) changed += cell > limit;
            if (static_cast<double>(changed) / cells.size() < kMinChanged)
                continue;  // part of the picture changes
            if (SameStructure(A, B) || MotionExplains(A, B)) continue;
            if (std::min(PlaneStd(A), PlaneStd(B)) < 12.0)
                continue;  // one end is an empty page
            const std::vector<double> u = Progress(d, s, e, s - pad, e + pad);
            const double before = *std::max_element(u.begin(), u.begin() + pad);
            const double after = *std::min_element(u.end() - pad, u.end());
            if (before > 0.3 || after < 0.7) continue;
            const auto [a, z, mid] = Tight(u, s - pad);
            const int64_t ra =
                std::max<int64_t>(0, a - std::max<int64_t>(2, (z - a) / 2));
            const int64_t rz =
                std::min<int64_t>(n - 1, z + std::max<int64_t>(2, (z - a) / 2));
            const double d2 = d.Mad(a, z);
            if (d.Mad(ra, a) > kPlateau * d2 || d.Mad(rz, z) > kPlateau * d2)
                continue;
            found.push_back({a, z, mid});
        }
    }
    return found;
}

// Widen (s, e) over the frames on either side that are not their shot's
// normal picture: much busier, much softer, or flat (_active_span).
std::pair<int64_t, int64_t> ActiveSpan(const Detector& d, int64_t s, int64_t e,
                                       int64_t lo, int64_t hi) {
    const int64_t far = std::max<int64_t>(2, RoundHalfEven(0.2 * d.fps));
    const int64_t reach = RoundHalfEven(1.5 * d.fps);
    const auto change = [&](int64_t m) { return d.Mad(m, m - 1); };
    const auto flat = [&](int64_t m) { return ThumbStd(d.cropped[m]) < 8.0; };
    const int64_t s0 = s, e0 = e;
    while (s - 1 > lo && s0 - s < reach && flat(s)) --s;
    if (flat(s)) s = s0;  // a plain card, not something a fade passes through
    while (e + 1 < hi && e - e0 < reach && flat(e)) ++e;
    if (flat(e)) e = e0;
    const int64_t s1 = s, e1 = e;
    std::vector<int64_t> old;
    for (int64_t m = std::max(lo + 1, s1 + 1 - reach); m < s1 + 1 - far; ++m)
        old.push_back(m);
    if (old.size() >= 3) {
        std::vector<double> changes, details;
        for (int64_t m : old) {
            changes.push_back(change(m));
            details.push_back(Detail(d.F(m)));
        }
        const double level = Median(changes);
        const double threshold = std::max(2.5 * level, level + 1.0);
        const double soft = 0.6 * Median(details);
        while (s - 1 > lo && s1 - s < reach &&
               (change(s) > threshold || Detail(d.F(s)) < soft))
            --s;
    }
    std::vector<int64_t> fresh;
    for (int64_t m = e1 + far + 1; m <= std::min(hi, e1 + reach); ++m)
        fresh.push_back(m);
    if (fresh.size() >= 3) {
        std::vector<double> changes, details;
        for (int64_t m : fresh) {
            changes.push_back(change(m));
            details.push_back(Detail(d.F(m)));
        }
        const double level = Median(changes);
        const double threshold = std::max(2.5 * level, level + 1.0);
        const double soft = 0.6 * Median(details);
        while (e + 1 < hi && e - e1 < reach &&
               (change(e + 1) > threshold || Detail(d.F(e)) < soft))
            ++e;
    }
    return {std::max(lo, s), std::min(hi, e)};
}

// Frames over which the boundary at b turns the old shot into the new one:
// the smallest window around b with the old picture holding before it, the
// new one holding after it, and the whole ramp inside (span).
std::pair<int64_t, int64_t> Span(const Detector& d, int64_t b, int64_t lo,
                                 int64_t hi, const std::string& kind) {
    if (kind == "cut" || kind == "jump") return ActiveSpan(d, b - 1, b, lo, hi);
    std::optional<std::pair<int64_t, int64_t>> best;
    for (double seconds : {0.1, 0.2, 0.35, 0.6, 1.0, 1.5}) {
        const int64_t w = std::max<int64_t>(2, RoundHalfEven(seconds * d.fps));
        const int64_t s = std::max(lo, b - w), e = std::min(hi, b + w - 1);
        const int64_t p = std::max<int64_t>(
            2, std::min<int64_t>(w, RoundHalfEven(0.2 * d.fps)));
        const int64_t a = std::max(lo, s - p), z = std::min(hi, e + p);
        if (s >= e || a == s || z == e) break;  // no room to look outside
        const double dab = d.Mad(s, e) + 1e-6;
        double before = 0.0, after = 0.0;
        for (int64_t i = a; i < s; ++i) before = std::max(before, d.Mad(i, s));
        for (int64_t i = e + 1; i <= z; ++i)
            after = std::max(after, d.Mad(i, e));
        if (before > kSpanPlateau * dab || after > kSpanPlateau * dab) continue;
        const std::vector<double> inner = Progress(d, s, e, s, e);
        const int64_t k = FirstAtLeast(inner, 0.5);
        int64_t i = k;
        while (i > 0 && inner[i - 1] > 0.12) --i;
        int64_t j = k;
        while (j < static_cast<int64_t>(inner.size()) - 1 && inner[j] < 0.88)
            ++j;
        best = std::make_pair(s + std::max<int64_t>(0, i - 1), s + j);
        if (i >= 2 && j <= static_cast<int64_t>(inner.size()) - 3)
            break;  // the ramp starts and ends inside the window
    }
    return best ? *best : ActiveSpan(d, b - 1, b, lo, hi);
}

// ---------------------------------------------------------------------
// What kind of transition (classify and its fits).
// ---------------------------------------------------------------------

Plane Transpose(const Plane& p) {
    Plane t{p.height, p.width, {}};
    t.values.resize(p.values.size());
    for (int32_t y = 0; y < p.height; ++y)
        for (int32_t x = 0; x < p.width; ++x) t.at(x, y) = p.at(y, x);
    return t;
}

Plane FlipColumns(const Plane& p) {
    Plane f = p;
    for (int32_t y = 0; y < p.height; ++y)
        for (int32_t x = 0; x < p.width; ++x)
            f.at(y, x) = p.at(y, p.width - 1 - x);
    return f;
}

// The frame a straight-edge transition shows when the edge has travelled d
// pixels (_compose). direction: the way the edge travels. mode: wipe
// (nothing moves), push (both move), cover (the new one slides in), reveal
// (the old one slides away).
Plane Compose(const Plane& A, const Plane& B, const std::string& mode,
              const std::string& direction, int32_t d) {
    if (direction == "up" || direction == "down")
        return Transpose(Compose(Transpose(A), Transpose(B), mode,
                                 direction == "up" ? "left" : "right", d));
    if (direction == "right")
        return FlipColumns(
            Compose(FlipColumns(A), FlipColumns(B), mode, "left", d));
    const int32_t w = A.width;
    if (d <= 0) return A;
    if (d >= w) return B;
    Plane P{A.width, A.height, std::vector<float>(A.values.size())};
    const bool oldMoves = mode == "push" || mode == "reveal";
    const bool newMoves = mode == "push" || mode == "cover";
    for (int32_t y = 0; y < A.height; ++y) {
        for (int32_t x = 0; x < w - d; ++x)
            P.at(y, x) = oldMoves ? A.at(y, x + d) : A.at(y, x);
        for (int32_t x = w - d; x < w; ++x)
            P.at(y, x) = newMoves ? B.at(y, x - (w - d)) : B.at(y, x);
    }
    return P;
}

struct EdgeFit {
    std::string mode;
    std::string direction;
    double resid = 0.0;
};

// Best straight-edge explanation of the in-between frames (_edge_fit).
std::optional<EdgeFit> FitEdge(const Plane& A, const Plane& B,
                               const std::vector<Plane>& mids) {
    const double dab = MeanAbsoluteDifference(A, B) + 1e-6;
    std::optional<EdgeFit> best;
    std::vector<double> bestPositions;
    for (const char* direction : {"left", "right", "up", "down"}) {
        const std::string dir(direction);
        const int32_t size =
            (dir == "left" || dir == "right") ? A.width : A.height;
        const int32_t count = std::min(size + 1, 33);
        std::vector<int32_t> steps;
        for (int32_t k = 0; k < count; ++k) {
            const int32_t value = static_cast<int32_t>(
                count == 1 ? 0.0
                           : k * (static_cast<double>(size) / (count - 1)));
            if (steps.empty() || steps.back() != value) steps.push_back(value);
        }
        for (const char* modeName : {"wipe", "push", "cover", "reveal"}) {
            const std::string mode(modeName);
            std::vector<Plane> frames;
            for (int32_t step : steps)
                frames.push_back(Compose(A, B, mode, dir, step));
            std::vector<double> residuals, positions;
            for (const Plane& M : mids) {
                size_t bestIndex = 0;
                double bestError = std::numeric_limits<double>::infinity();
                for (size_t index = 0; index < frames.size(); ++index) {
                    const double error =
                        MeanAbsoluteDifference(M, frames[index]);
                    if (error < bestError) {
                        bestError = error;
                        bestIndex = index;
                    }
                }
                residuals.push_back(bestError / dab);
                positions.push_back(static_cast<double>(steps[bestIndex]) /
                                    size);
            }
            const double r = Median(residuals);
            // nothing moving is the simpler reading: a moving mode has to
            // fit clearly better to be chosen over it
            if (!best ||
                r < best->resid * ((best->mode == "wipe" && mode != "wipe")
                                       ? 0.8
                                       : 1.0)) {
                best = EdgeFit{mode, dir, r};
                bestPositions = positions;
            }
        }
    }
    if (!best || best->resid > 0.38) return std::nullopt;
    if (bestPositions.size() >= 3 &&
        (Correlation(bestPositions, Ramp(bestPositions.size())) < 0.8 ||
         bestPositions.back() - bestPositions.front() < 0.3))
        return std::nullopt;  // the edge has to travel across the frame
    return best;
}

// (median residual of "frame = A + alpha (B - A)", alpha rises through the
// span) (_blend_fit).
std::pair<double, bool> FitBlend(const Plane& A, const Plane& B,
                                 const std::vector<Plane>& mids) {
    double denominator = 1e-6, scale = 0.0;
    for (size_t index = 0; index < A.values.size(); ++index) {
        const double D = B.values[index] - A.values[index];
        denominator += D * D;
        scale += std::abs(D);
    }
    scale = scale / A.values.size() + 1e-6;
    std::vector<double> residuals, alphas;
    for (const Plane& M : mids) {
        double dot = 0.0;
        for (size_t index = 0; index < A.values.size(); ++index)
            dot += (M.values[index] - A.values[index]) *
                   static_cast<double>(B.values[index] - A.values[index]);
        const double alpha = dot / denominator;
        alphas.push_back(alpha);
        double residual = 0.0;
        for (size_t index = 0; index < A.values.size(); ++index)
            residual += std::abs(M.values[index] -
                                 (A.values[index] +
                                  alpha * (B.values[index] - A.values[index])));
        residuals.push_back(residual / A.values.size() / scale);
    }
    const bool rising =
        alphas.size() < 3 || (Correlation(alphas, Ramp(alphas.size())) > 0.85 &&
                              alphas.front() < 0.6 && alphas.back() > 0.4);
    return {Median(residuals), rising};
}

struct RegionFit {
    std::string direction;
};

// Wipes of any shape: block by block every in-between frame is the old
// picture or the new one, and the new part grows (_region_fit).
std::optional<RegionFit> FitRegion(const Plane& A, const Plane& B,
                                   const std::vector<Plane>& mids) {
    const Plane dab = BlockDifference(A, B);
    const size_t cells = dab.values.size();
    std::vector<double> all(dab.values.begin(), dab.values.end());
    const double limit = std::max(10.0, 0.5 * Median(all));
    std::vector<bool> sig(cells);
    size_t sigCount = 0;
    for (size_t c = 0; c < cells; ++c) {
        sig[c] = dab.values[c] > limit;
        sigCount += sig[c];
    }
    if (static_cast<double>(sigCount) / cells < 0.4 || mids.size() < 2)
        return std::nullopt;
    std::vector<double> pure, share;
    std::vector<std::vector<bool>> fresh;
    for (const Plane& M : mids) {
        const Plane da = BlockDifference(M, A);
        const Plane db = BlockDifference(M, B);
        int32_t pureCount = 0, newCount = 0;
        std::vector<bool> isNew(cells);
        for (size_t c = 0; c < cells; ++c) {
            isNew[c] = db.values[c] < da.values[c];
            if (!sig[c]) continue;
            pureCount +=
                std::min(da.values[c], db.values[c]) < 0.4 * dab.values[c];
            newCount += isNew[c];
        }
        pure.push_back(static_cast<double>(pureCount) / sigCount);
        share.push_back(static_cast<double>(newCount) / sigCount);
        fresh.push_back(std::move(isNew));
    }
    // judged where the two pictures share the frame: half-way through a
    // dissolve no block is the old picture or the new one
    std::vector<double> central;
    for (size_t k = 0; k < pure.size(); ++k)
        if (share[k] > 0.2 && share[k] < 0.8) central.push_back(pure[k]);
    if (central.empty()) central = pure;
    if (*std::min_element(central.begin(), central.end()) < 0.6 ||
        Percentile(pure, 20) < 0.7 || share.back() - share.front() < 0.3)
        return std::nullopt;
    size_t flipped = 0;
    for (size_t c = 0; c < cells; ++c) {
        if (!sig[c]) continue;
        for (size_t k = 1; k < fresh.size(); ++k)
            if (fresh[k - 1][c] && !fresh[k][c]) {
                ++flipped;
                break;
            }
    }
    if (static_cast<double>(flipped) / sigCount > 0.2)
        return std::nullopt;  // blocks turn once and stay
    std::vector<double> when, xs, ys, rad;
    for (int32_t gy = 0; gy < kGridHeight; ++gy)
        for (int32_t gx = 0; gx < kGridWidth; ++gx) {
            const size_t c = static_cast<size_t>(gy) * kGridWidth + gx;
            if (!sig[c]) continue;
            double first = static_cast<double>(mids.size());
            for (size_t k = 0; k < fresh.size(); ++k)
                if (fresh[k][c]) {
                    first = static_cast<double>(k);
                    break;
                }
            when.push_back(first);
            xs.push_back(gx);
            ys.push_back(gy);
            rad.push_back(
                std::hypot((gx - (kGridWidth - 1) / 2.0) / kGridWidth,
                           (gy - (kGridHeight - 1) / 2.0) / kGridHeight));
        }
    const auto corr = [&](const std::vector<double>& v) {
        const double value = Correlation(when, v);
        return std::isnan(value) ? 0.0 : value;
    };
    const double cx = corr(xs), cy = corr(ys), cr = corr(rad);
    RegionFit fit;
    if (std::max({std::abs(cx), std::abs(cy), std::abs(cr)}) >= 0.55) {
        if (std::abs(cr) >= std::max(std::abs(cx), std::abs(cy)))
            fit.direction = cr > 0 ? "center_out" : "edges_in";
        else if (std::min(std::abs(cx), std::abs(cy)) >= 0.45)
            fit.direction = "diagonal";
        else if (std::abs(cx) > std::abs(cy))
            fit.direction = cx > 0 ? "right" : "left";
        else
            fit.direction = cy > 0 ? "down" : "up";
    }
    return fit;
}

struct MotionFeatures {
    double rx = 0.0, ry = 0.0;
    int64_t back = 0;
    int64_t jumps = 0;
    bool soft_both = false;
};

// What blurs and swings back inside the span (_motion). The original also
// sums the camera's zoom, rotation and travel by feature tracking, to name a
// whip, a zoom, a spin or a shake; without OpenCV those are not measured
// (zero), which on RF1's timelines changed no kind.
MotionFeatures Motion(const Detector& d, int64_t s, int64_t e) {
    const int64_t n = d.n;
    std::vector<int64_t> outside;
    for (int64_t i = std::max<int64_t>(0, s - 6); i < s; ++i)
        outside.push_back(i);
    for (int64_t i = e + 1; i < std::min(n, e + 7); ++i) outside.push_back(i);
    if (outside.empty()) outside = {s, e};
    std::vector<double> gxs, gys;
    for (int64_t i : outside) {
        const auto [gx, gy] = Gradients(d.F(i));
        gxs.push_back(gx);
        gys.push_back(gy);
    }
    const double gx0 = Median(gxs) + 1e-6, gy0 = Median(gys) + 1e-6;
    std::vector<int64_t> inside;
    for (int64_t i = s + 1; i < e; ++i) inside.push_back(i);
    if (inside.empty()) inside = {s};
    MotionFeatures f;
    double minX = std::numeric_limits<double>::infinity(), minY = minX;
    std::vector<double> details;
    for (int64_t i : inside) {
        const Plane plane = d.F(i);
        const auto [gx, gy] = Gradients(plane);
        minX = std::min(minX, gx);
        minY = std::min(minY, gy);
        details.push_back(gx + gy);
    }
    f.rx = minX / gx0;
    f.ry = minY / gy0;
    const std::vector<double> u = Progress(d, s, e, s, e);
    for (size_t k = 1; k < u.size(); ++k) f.back += u[k] - u[k - 1] < -0.25;
    const double whole = d.Mad(s, e) + 1e-6;
    for (int64_t m = s + 1; m <= e; ++m)
        f.jumps += d.Mad(m, m - 1) > 0.5 * whole;
    const size_t half = std::max<size_t>(1, inside.size() / 2);
    const double base = gx0 + gy0;
    const double firstHalf = *std::min_element(
        details.begin(), details.begin() + std::min(half, details.size()));
    const double secondHalf =
        half < details.size()
            ? *std::min_element(details.begin() + half, details.end())
            : details.back();
    f.soft_both = firstHalf < 0.6 * base && secondHalf < 0.6 * base;
    return f;
}

struct Classified {
    std::string type;
    std::string via;
    std::string direction;
    std::string mode;
};

// Kind of the transition over frames s..e (s: last old frame, e: first new
// frame); found_as: what the detector called the boundary (classify).
Classified Classify(const Detector& d, int64_t s, int64_t e,
                    const std::string& foundAs) {
    const Plane A = d.F(s), B = d.F(e);
    std::vector<int64_t> inner;
    for (int64_t i = s + 1; i < e; ++i) inner.push_back(i);
    if (inner.size() < 2)
        return {foundAs != "gradual" ? foundAs : "cut", "", "", ""};
    std::vector<int64_t> pick;
    const int64_t count = std::min<int64_t>(9, inner.size());
    for (int64_t k = 0; k < count; ++k) {
        const int64_t index = static_cast<int64_t>(
            count == 1
                ? 0.0
                : k * (static_cast<double>(inner.size() - 1) / (count - 1)));
        if (pick.empty() || pick.back() != inner[index])
            pick.push_back(inner[index]);
    }
    std::vector<Plane> mids;
    for (int64_t i : pick) mids.push_back(d.F(i));
    std::vector<const Plane*> flat;
    for (const Plane& M : mids)
        if (PlaneStd(M) < 8.0) flat.push_back(&M);
    double level = 128.0;
    if (!flat.empty()) {
        level = 0.0;
        for (const Plane* M : flat) level += PlaneMean(*M);
        level /= flat.size();
    }
    if (!flat.empty() && (level < 45 || level > 210) && PlaneStd(A) > 12 &&
        PlaneStd(B) > 12) {
        // a fade dims or bleaches the picture in place: the frames on the
        // way are still the old shot (or already the new one), only darker
        int32_t ramp = 0, kept = 0;
        for (const Plane& M : mids) {
            if (PlaneStd(M) < 12.0) continue;
            ++ramp;
            kept += SameStructure(M, A) || SameStructure(M, B);
        }
        if (ramp == 0 || kept >= 0.5 * ramp || foundAs == "fade")
            return {"fade", level > 210 ? "white" : "black", "", ""};
    } else if (foundAs == "fade") {
        return {"fade", level > 210 ? "white" : "black", "", ""};
    }
    double peak = 0.0;
    for (const Plane& M : mids) peak = std::max(peak, PlaneMean(M));
    if (e - s >= 0.15 * d.fps && peak > 170 &&
        peak > std::max(PlaneMean(A), PlaneMean(B)) + 50)
        return {"flash", "", "", ""};  // burns up to white, then the next shot
    if ((foundAs == "cut" || foundAs == "jump" || foundAs == "burst") &&
        e - s < kMinEffectSeconds * d.fps)
        return {foundAs != "burst" ? foundAs : "cut", "", "", ""};
    const std::optional<EdgeFit> edge = FitEdge(A, B, mids);
    const auto [resid, rising] = FitBlend(A, B, mids);
    const auto edged = [&]() -> Classified {
        if (edge->mode == "wipe") return {"wipe", "", edge->direction, ""};
        return {"slide", "", edge->direction, edge->mode};
    };
    const std::optional<RegionFit> region = FitRegion(A, B, mids);
    const bool iris = region && (region->direction == "center_out" ||
                                 region->direction == "edges_in");
    if (iris && !(edge && edge->resid < 0.1))
        return {"wipe", "", region->direction, ""};
    if (edge && edge->resid < 0.25 && edge->resid < 0.6 * resid)
        return edged();  // a straight edge explains every in-between frame
    const MotionFeatures f = Motion(d, s, e);
    // _moving_kind: with no camera travel measured, only the glitch stays.
    if (f.back >= 2 || (f.back >= 1 && f.jumps >= 2))
        return {"glitch", "", "", ""};
    if (std::max(f.rx, f.ry) < 0.5 && f.soft_both)
        return {"blur", "", "", ""};  // out of focus and back
    if (region) {
        if (edge && edge->resid < 0.8 * resid && region->direction.empty())
            return edged();
        return {"wipe", "", region->direction, ""};
    }
    if (resid < 0.25 && rising && (!edge || resid <= edge->resid))
        return {"dissolve", "", "", ""};
    if (edge && edge->resid < 0.8 * resid) return edged();
    if (f.back >= 1) return {"glitch", "", "", ""};
    if (!flat.empty() || (std::min(f.rx, f.ry) < 0.35 && f.soft_both))
        return {"blur", "", "", ""};
    if (foundAs == "cut" || foundAs == "jump" || foundAs == "dissolve" ||
        foundAs == "wipe")
        return {foundAs, "", "", ""};
    return {foundAs == "burst" ? "cut" : "effect", "", "", ""};
}

constexpr double kTouchGapSeconds = 0.4;
constexpr double kBurstGapSeconds = 0.6;
constexpr double kBurstBusy = 0.35;

bool CleanCut(const Boundaries& boundaries, int64_t b) {
    const auto found = boundaries.find(b);
    if (found == boundaries.end()) {
        return false;
    }
    return (found->second.kind == "cut" || found->second.kind == "jump") &&
           found->second.strength >= 0.35;
}

// RF5 -- two clean cuts a few frames apart are two cuts, not one effect, when
// the short shot between them holds still: kHoldRun frames in a row (or the
// one step of a two-frame shot) whose cut score stays under kHoldQuiet of
// the weaker cut's. In a fast edit, the span of the second cut then stops at
// the first and the two are not joined; before, a 3- to 10-frame shot read
// as the soft middle of a glitch, a flash or a blur, and its cuts were lost.
// Old film, where every other frame repeats, has one calm step at a time.
constexpr double kHoldQuiet = 0.2;
constexpr int64_t kHoldRun = 2;
bool Held(const Detector& d, const Boundaries& boundaries, int64_t previous,
          int64_t b) {
    if (!CleanCut(boundaries, previous) || !CleanCut(boundaries, b)) {
        return false;
    }
    const int64_t need = std::min<int64_t>(kHoldRun, b - previous - 1);
    if (need <= 0) {
        return false;
    }
    const double quiet = kHoldQuiet * std::min(d.score[previous], d.score[b]);
    int64_t run = 0;
    for (int64_t m = previous + 1; m < b; ++m) {
        const bool calm = d.score[m] < quiet && ThumbStd(d.cropped[m]) >= 8.0 &&
                          ThumbStd(d.cropped[m - 1]) >= 8.0;
        run = calm ? run + 1 : 0;
        if (run >= need) {
            return true;
        }
    }
    return false;
}

bool IsReplacing(const std::string& type) {
    return type == "fade" || type == "flash" || type == "dissolve" ||
           type == "wipe" || type == "slide";
}

// REPLACING plus the kinds that hide a cut in movement (whip, zoom, spin,
// shake are never produced here: see Motion).
bool IsSpecific(const std::string& type) {
    return IsReplacing(type) || type == "blur" || type == "glitch";
}

// The picture gets from s to e in steps that are each a small warp of the
// one before: a push-in, a pull back, a focus pull (_one_move).
bool OneMove(const Detector& d, int64_t s, int64_t e) {
    const int64_t count = std::min<int64_t>(8, e - s + 1);
    std::vector<int64_t> picks;
    for (int64_t k = 0; k < count; ++k) {
        const int64_t value = static_cast<int64_t>(
            count == 1 ? static_cast<double>(s)
                       : s + k * (static_cast<double>(e - s) / (count - 1)));
        if (picks.empty() || picks.back() != value) picks.push_back(value);
    }
    for (size_t k = 1; k < picks.size(); ++k) {
        if (d.Mad(picks[k - 1], picks[k]) < 1.5) continue;
        if (!MotionExplains(d.F(picks[k - 1]), d.F(picks[k]))) return false;
    }
    return true;
}

// Two hard cuts that may be one effect seen as several jumps: between two
// real cuts the picture holds still for at least a frame (_burst_link).
bool BurstLink(const Detector& d, int64_t first, int64_t previous, int64_t b) {
    if (!(2 <= b - previous && b - previous <= kBurstGapSeconds * d.fps))
        return b - previous == 1;
    const double whole = d.Mad(std::max<int64_t>(0, first - 1), b) + 1e-6;
    double quietest = std::numeric_limits<double>::infinity();
    for (int64_t m = previous + 1; m < b; ++m)
        quietest = std::min(quietest, d.Mad(m, m - 1));
    return quietest > kBurstBusy * whole;
}

struct Described {
    Classified kind;
    int64_t first_frame = 0;
    int64_t last_frame = 0;
    double strength = 0.0;
};

struct Item {
    int64_t b = 0;
    std::string kind;
    double strength = 0.0;
    int64_t s = 0;
    int64_t e = 0;
    bool gradual = false;
    std::string link;
};

// Describe every boundary: join those that are parts of one transition, and
// drop gradual candidates that are camera work (resolve).
std::map<int64_t, Described> Resolve(
    const Detector& d, const Boundaries& boundaries,
    const std::map<int64_t, std::pair<int64_t, int64_t>>& spans) {
    const int64_t n = d.n;
    std::vector<int64_t> order;
    for (const auto& entry : boundaries) order.push_back(entry.first);
    std::vector<Item> items;
    for (size_t i = 0; i < order.size(); ++i) {
        const int64_t b = order[i];
        const Boundary& boundary = boundaries.at(b);
        const int64_t lo = i ? order[i - 1] : 0;
        const int64_t hi = i + 1 < order.size() ? order[i + 1] - 1 : n - 1;
        int64_t s = 0, e = 0;
        if (boundary.kind == "cut" || boundary.kind == "jump") {
            const double near = kTouchGapSeconds * d.fps;
            int64_t farLo = 0, farHi = n;
            // a near cut past a held short shot bounds the span too (RF5)
            bool heldLo = false, heldHi = false;
            for (size_t k = 0; k < i; ++k) {
                if (b - order[k] > near) {
                    farLo = std::max(farLo, order[k]);
                    heldLo = false;
                } else if (Held(d, boundaries, order[k], b)) {
                    farLo = std::max(farLo, order[k]);
                    heldLo = true;
                }
            }
            for (size_t k = i + 1; k < order.size(); ++k) {
                heldHi =
                    order[k] - b <= near && Held(d, boundaries, b, order[k]);
                if (order[k] - b > near || heldHi) {
                    farHi = order[k];
                    break;
                }
            }
            std::tie(s, e) = ActiveSpan(d, b - 1, b, farLo, farHi - 1);
            // between the calm frames of held short shots, the transition is
            // every frame that changes: a flash burns up from the frame after
            // the shot's last calm one
            const double busy = kHoldQuiet * d.score[b];
            if (heldLo) {
                while (s - 1 > farLo && d.score[s] >= busy) {
                    --s;
                }
            }
            if (heldHi) {
                while (e + 1 < farHi && d.score[e + 1] >= busy) {
                    ++e;
                }
            }
        } else if (const auto found = spans.find(b); found != spans.end()) {
            std::tie(s, e) = found->second;
        } else {
            std::tie(s, e) = Span(d, b, lo, hi, boundary.kind);
        }
        items.push_back({b, boundary.kind, boundary.strength,
                         std::max<int64_t>(0, s), std::min(n - 1, e),
                         spans.count(b) > 0, ""});
    }
    std::vector<std::vector<Item>> chains;
    for (Item& it : items) {
        if (!chains.empty()) {
            std::vector<Item>& c = chains.back();
            const Item& p = c.back();
            const bool cuts = (p.kind == "cut" || p.kind == "jump") &&
                              (it.kind == "cut" || it.kind == "jump");
            const bool burst = cuts && BurstLink(d, c.front().b, p.b, it.b);
            const bool held = Held(d, boundaries, p.b, it.b);
            const bool touching = !held && it.s <= p.e + 1 &&
                                  (p.e - p.s > 1 || it.e - it.s > 1) &&
                                  it.b - p.b <= kTouchGapSeconds * d.fps;
            bool flat = false;
            if (!touching && 0 < it.s - p.e && it.s - p.e <= 2.5 * d.fps) {
                flat = true;
                for (int64_t k = p.e; k <= it.s; ++k)
                    if (ThumbStd(d.cropped[k]) >= 8.0) {
                        flat = false;
                        break;
                    }
            }
            if (burst || touching || flat) {
                it.link = flat ? "flat" : (burst ? "burst" : "touching");
                c.push_back(it);
                continue;
            }
        }
        chains.push_back({it});
    }
    std::map<int64_t, Described> out;
    const auto emit = [&](int64_t b, const Classified& kind, int64_t s,
                          int64_t e, double strength) {
        out[b] = {kind, std::min(s, b - 1), std::max(e, b), strength};
    };
    // Where the new shot starts: where its picture takes over; after a fade
    // through a flat frame, where it comes up (takeover).
    const auto takeover = [&](const Classified& kind, int64_t s, int64_t e,
                              int64_t b) -> int64_t {
        if (e - s <= 2) return b;
        if (kind.type == "fade") {
            int64_t lastFlat = -1;
            for (int64_t k = s; k <= e; ++k)
                if (ThumbStd(d.cropped[k]) < 8.0) lastFlat = k;
            return lastFlat >= 0 ? std::min(e, lastFlat + 1) : b;
        }
        const int64_t half = FirstAtLeast(Progress(d, s, e, s, e), 0.5);
        return std::min(std::max(s + half, s + 1), e);
    };
    for (size_t ci = 0; ci < chains.size(); ++ci) {
        std::vector<Item>& c = chains[ci];
        const int64_t chainLo = ci ? chains[ci - 1].back().b : 0;
        const int64_t chainHi =
            ci + 1 < chains.size() ? chains[ci + 1].front().b - 1 : n - 1;
        if (c.size() > 1) {
            int64_t s = c.front().s, e = 0;
            for (const Item& x : c) e = std::max(e, x.e);
            bool anyBurst = false, throughFlat = false, ramps = false;
            for (const Item& x : c) {
                anyBurst |= x.link == "burst";
                throughFlat |= x.link == "flat" || x.kind == "fade";
                ramps |= x.kind != "cut" && x.kind != "jump";
            }
            if (anyBurst)
                std::tie(s, e) =
                    ActiveSpan(d, std::min(s, c.front().b - 1),
                               std::max(e, c.back().b), chainLo, chainHi);
            s = std::max(s, chainLo);
            e = std::min(e, chainHi);  // never across a neighbouring boundary
            Classified kind = Classify(
                d, s, e, throughFlat ? "fade" : (ramps ? "gradual" : "burst"));
            if (!IsReplacing(kind.type) && kind.type != "glitch") {
                // two hard switches are two cuts with a short shot between
                const double whole = d.Mad(s, e) + 1e-6;
                int32_t switches = 0;
                for (int64_t m = s + 1; m <= e; ++m)
                    switches += d.Mad(m, m - 1) > 0.5 * whole;
                if (switches >= 2) kind = {"cut", "", "", ""};
            }
            if (IsSpecific(kind.type)) {
                double strength = 0.0;
                for (const Item& x : c)
                    strength = std::max(strength, x.strength);
                emit(takeover(kind, s, e, c.back().b), kind, s, e, strength);
                continue;
            }
        }
        for (size_t k = 0; k < c.size(); ++k) {  // on its own
            Item& x = c[k];
            const int64_t lo =
                k ? c[k - 1].b : (ci ? chains[ci - 1].back().b : 0);
            const int64_t hi =
                k + 1 < c.size()
                    ? c[k + 1].b - 1
                    : (ci + 1 < chains.size() ? chains[ci + 1].front().b - 1
                                              : n - 1);
            const Classified kind = Classify(d, x.s, x.e, x.kind);
            // camera work, not a transition. RF5: a steady pan or tilt
            // across one scene also reads as a slide; the original tested
            // only wipes and dissolves. A push slide between two pictures
            // is still found (shot_boundaries_tests.cc).
            if (x.gradual &&
                (!IsReplacing(kind.type) ||
                 ((kind.type == "wipe" || kind.type == "dissolve" ||
                   kind.type == "slide") &&
                  OneMove(d, x.s, x.e)))) {
                continue;
            }
            x.s = std::min(std::max(x.s, lo), x.b - 1);
            x.e = std::max(std::min(x.e, hi), x.b);
            if (!IsSpecific(kind.type) &&
                (x.kind == "cut" || x.kind == "jump") && x.e - x.s > 1) {
                x.s = x.b - 1;  // a cut in a busy stretch
                x.e = x.b;
            }
            emit(x.b, kind, x.s, x.e, x.strength);
        }
    }
    return out;
}

// ---------------------------------------------------------------------
// shots.py: the frame-level rules.
// ---------------------------------------------------------------------

// A jump cut changes at least this share of the picture, this many times
// more than the frames around it. The original asks 0.17 and 2.5; RF5
// lowered both, measured on the bench of sixteen timelines: talking-head jump
// cuts that skip 5 to 19 source frames change 0.10 to 0.16 of the picture,
// and the frames around a jump are often less still than 2.5 times quieter.
// Found: 343 boundaries of 381 instead of 320, two more false ones; on 37
// minutes of continuous takes, where every boundary is false, one more.
constexpr double kJumpMinChanged = 0.10;
constexpr double kJumpRatio = 2.0;
constexpr int64_t kJumpQuiet = 2;
constexpr double kJumpMinReturn = 0.7;
constexpr double kShortShotSeconds = 0.12;
// A shot shorter than the minimum is kept when it is a still picture opened
// by a hard cut and lasts this long (RF5): a burst of photos cut every 6
// frames, where little but a name changes from one to the next. The steps
// of animated text on one card move between their changes and are not kept.
constexpr double kStillShotSeconds = 0.2;
constexpr double kStillShotInside = 0.02;
// A shot shorter than the minimum is also kept when a transition (a flash,
// a fade, a wipe) opens or closes it and its own frames, outside that
// transition's span, last kShortShotSeconds and hold this still (RF5): a
// three-frame shot cut in, then burnt to white. Animated text moves more.
constexpr double kTransitionShotInside = 0.1;
constexpr double kLockedMaxFps = 18.0;
constexpr int32_t kLockedGridWide = 14, kLockedGridNarrow = 10;
constexpr double kLockedRest = 3.0, kLockedJump = 10.0;
constexpr double kLockedMinRest = 0.4, kLockedBreak = 0.2;
constexpr double kLockedRows = 0.45, kLockedCols = 0.4;

std::vector<double> LocalMedian(const std::vector<double>& x, int64_t radius) {
    const int64_t n = static_cast<int64_t>(x.size());
    std::vector<double> out(n, 0.0);
    for (int64_t i = 0; i < n; ++i) {
        const int64_t lo = std::max<int64_t>(0, i - radius);
        const int64_t hi = std::min<int64_t>(n, i + radius + 1);
        std::vector<double> window;
        if (hi - lo > 1) {
            window.insert(window.end(), x.begin() + lo, x.begin() + i);
            window.insert(window.end(), x.begin() + i + 1, x.begin() + hi);
        } else {
            window.insert(window.end(), x.begin() + lo, x.begin() + hi);
        }
        out[i] = window.empty() ? 0.0 : Median(window);
    }
    return out;
}

// How far the picture stays away after frame i, relative to the jump into
// it: about 1 for a cut, well below for a flash that fades back (_returns).
double Returns(const Detector& d, int64_t i, int64_t span = 4) {
    const int64_t n = d.n;
    if (i < 1 || i + 1 >= n) return 1.0;
    const double first =
        MeanAbsoluteDifference(d.full[i], d.full[i - 1]) + 1e-6;
    double best = std::numeric_limits<double>::infinity();
    for (int64_t j = std::max<int64_t>(0, i - 3); j < i; ++j) {
        const double jump = MeanAbsoluteDifference(d.full[i], d.full[j]) + 1e-6;
        if (jump < 0.2 * first) continue;  // frame j already looks like i
        double later = std::numeric_limits<double>::infinity();
        for (int64_t k = i + 1; k < std::min(n, i + 1 + span); ++k)
            later =
                std::min(later, MeanAbsoluteDifference(d.full[k], d.full[j]));
        best = std::min(best, later / jump);
    }
    return std::isfinite(best) ? best : 1.0;
}

// Frame i looks like the picture two or three frames earlier again: the end
// of a flash or glitch of one or two frames, not a cut (_back_to_before).
bool BackToBefore(const Detector& d, int64_t i) {
    if (i < 3) return false;
    const double first =
        MeanAbsoluteDifference(d.full[i], d.full[i - 1]) + 1e-6;
    return std::min(MeanAbsoluteDifference(d.full[i], d.full[i - 3]),
                    MeanAbsoluteDifference(d.full[i], d.full[i - 2])) <
           0.3 * first;
}

// A muzzle flash, a strobe, a flicker: brighter than just before, mostly
// gone two frames later, the picture back (_brief_flash).
bool BriefFlash(const Detector& d, int64_t i) {
    const std::vector<double>& luma = d.track.luma;
    double pre = std::numeric_limits<double>::infinity();
    for (int64_t k = std::max<int64_t>(0, i - 3); k < i; ++k)
        pre = std::min(pre, luma[k]);
    const double rise = luma[i] - pre;
    if (rise <= 5.0 || i + 2 >= d.n) return false;
    return luma[i + 2] - pre < 0.5 * rise && Returns(d, i) < 0.6;
}

double MedianSlice(const std::vector<double>& x, int64_t from, int64_t to) {
    from = std::max<int64_t>(0, from);
    to = std::min<int64_t>(static_cast<int64_t>(x.size()), to);
    if (to <= from) return 0.0;
    return Median(std::vector<double>(x.begin() + from, x.begin() + to));
}

// Same camera, same background, the subject jumps: a talking-head jump cut
// or a punch-in. The change happens in one frame with the frames around it
// steady (_jump_cut).
bool JumpCut(const Detector& d, int64_t i) {
    const ShotFrameTrack& t = d.track;
    const int64_t n = d.n;
    if (i < 4 || i + 4 > n) return false;
    const std::vector<double>& c = t.changed;
    const std::vector<double>& p = t.pixel_difference;
    if (c[i] < kJumpMinChanged) return false;
    const double sideC =
        std::max(MedianSlice(c, i - 6, i), MedianSlice(c, i + 1, i + 7));
    const double sideD =
        std::max(MedianSlice(p, i - 6, i), MedianSlice(p, i + 1, i + 7));
    if (c[i] < kJumpRatio * (sideC + 0.02) || p[i] < 2.0 * (sideD + 0.004))
        return false;
    double near = 0.0;
    for (int64_t k = i - kJumpQuiet; k < i; ++k) near = std::max(near, c[k]);
    for (int64_t k = i + 1; k < std::min(n, i + 1 + kJumpQuiet); ++k)
        near = std::max(near, c[k]);
    if (near > 0.5 * c[i]) return false;
    return Returns(d, i) >= kJumpMinReturn;
}

// Per frame: (share of the blocks at rest around it that jump in it, share
// of blocks at rest, rows hit, columns hit) (_rest_breaks). Only for low
// frame rates, where every frame already moves a lot.
std::vector<std::array<double, 4>> RestBreaks(const Detector& d,
                                              int64_t radius) {
    const int64_t n = d.n;
    std::vector<std::array<double, 4>> out(n, {0.0, 0.0, 0.0, 0.0});
    if (n == 0) return out;
    const bool portrait = d.full[0].height >= d.full[0].width;
    const int32_t gw = portrait ? kLockedGridNarrow : kLockedGridWide;
    const int32_t gh = portrait ? kLockedGridWide : kLockedGridNarrow;
    std::vector<Plane> blocks;
    for (int64_t i = 0; i < n; ++i)
        blocks.push_back(ResizeArea(ToPlane(d.full[i]), gw, gh, true));
    const size_t cells = static_cast<size_t>(gw) * gh;
    std::vector<std::vector<double>> D(n, std::vector<double>(cells, 0.0));
    for (int64_t i = 1; i < n; ++i)
        for (size_t c = 0; c < cells; ++c)
            D[i][c] = std::abs(blocks[i].values[c] - blocks[i - 1].values[c]);
    for (int64_t i = 1; i < n; ++i) {
        std::vector<int64_t> around;
        for (int64_t j = std::max<int64_t>(1, i - radius);
             j < std::min(n, i + radius + 1); ++j)
            if (j != i) around.push_back(j);
        if (around.size() < 3) continue;
        std::vector<bool> rest(cells), hit(cells);
        int32_t restCount = 0, hitCount = 0;
        for (size_t c = 0; c < cells; ++c) {
            std::vector<double> values;
            for (int64_t j : around) values.push_back(D[j][c]);
            rest[c] = Median(values) < kLockedRest;
            hit[c] = D[i][c] > kLockedJump && rest[c];
            restCount += rest[c];
            hitCount += hit[c];
        }
        if (hitCount == 0) continue;
        int32_t rowsHit = 0, colsHit = 0;
        for (int32_t y = 0; y < gh; ++y) {
            bool any = false;
            for (int32_t x = 0; x < gw; ++x) any |= hit[y * gw + x];
            rowsHit += any;
        }
        for (int32_t x = 0; x < gw; ++x) {
            bool any = false;
            for (int32_t y = 0; y < gh; ++y) any |= hit[y * gw + x];
            colsHit += any;
        }
        out[i] = {static_cast<double>(hitCount) / restCount,
                  static_cast<double>(restCount) / cells,
                  static_cast<double>(rowsHit) / gh,
                  static_cast<double>(colsHit) / gw};
    }
    return out;
}

// A cut inside one take at low fps: resting parts all over the picture jump
// in this one frame and nowhere near it (_locked_jump).
bool LockedJump(const Detector& d,
                const std::vector<std::array<double, 4>>& breaks, int64_t i) {
    if (i < 4 || i + 3 >= d.n || d.track.changed[i] < kJumpMinChanged)
        return false;
    const auto [share, rest, rows, cols] = breaks[i];
    if (share < kLockedBreak || rest < kLockedMinRest || rows < kLockedRows ||
        cols < kLockedCols)
        return false;
    double near = 0.0;
    for (int64_t k = std::max<int64_t>(0, i - 2); k < i + 3; ++k) {
        if (k == i || k >= d.n) continue;
        if (breaks[k][1] >= kLockedMinRest) near = std::max(near, breaks[k][0]);
    }
    return near <= 0.5 * share && Returns(d, i) >= kJumpMinReturn;
}

// A cut that opens on a bright flash decaying into the new shot: frames
// until the brightness settles, or 0 (_flash).
int64_t FlashFrames(const std::vector<double>& luma, int64_t start, int64_t end,
                    double fps) {
    if (start < 1 || end - start < 3) return 0;
    const double before = MedianSlice(luma, start - 3, start);
    const int64_t tail = std::max<int64_t>(
        1, std::min<int64_t>(end - start - 1, static_cast<int64_t>(fps)));
    const double settle = MedianSlice(luma, end - tail, end);
    const double jump = luma[start] - std::max(before, settle);
    if (jump < 40) return 0;
    int64_t k = start;
    while (k + 1 < end && luma[k + 1] - settle > 0.2 * jump) ++k;
    if (k == start || k - start > fps * 1.5) return 0;
    return k + 1 - start;
}

// Holds (runs of frozen frames of 0.4 s or more); consecutive holds whose
// frames differ over a large area are beats of a rendered (motion or slide)
// video (_mg_beats).
std::vector<int64_t> StillChanges(const Detector& d,
                                  const std::map<int64_t, Described>& bounds) {
    const ShotFrameTrack& t = d.track;
    const int64_t n = d.n;
    const int64_t minRun = std::max<int64_t>(3, RoundHalfEven(0.4 * d.fps));
    std::vector<std::pair<int64_t, int64_t>> runs;
    for (int64_t i = 0; i < n;) {
        if (t.changed[i] < 0.004) {
            int64_t j = i;
            while (j < n && t.changed[j] < 0.004) ++j;
            if (j - i >= minRun) runs.push_back({i, j});
            i = j;
        } else {
            ++i;
        }
    }
    std::vector<int64_t> out;
    for (size_t r = 1; r < runs.size(); ++r) {
        const auto [a0, a1] = runs[r - 1];
        const auto [b0, b1] = runs[r];
        bool separated = false;
        for (const auto& entry : bounds)
            if (a1 - 1 <= entry.first && entry.first <= b0 + 1)
                separated = true;
        if (separated) continue;
        const Plane ta = ToPlane(d.full[(a0 + a1) / 2]);
        const Plane tb = ToPlane(d.full[(b0 + b1) / 2]);
        const double threshold =
            std::max(6.0, 0.35 * std::min(PlaneStd(ta), PlaneStd(tb)));
        int64_t changed = 0;
        for (size_t k = 0; k < ta.values.size(); ++k)
            changed += std::abs(ta.values[k] - tb.values[k]) > threshold;
        if (static_cast<double>(changed) / ta.values.size() > 0.12)
            out.push_back(a1);
    }
    return out;
}

// True when the picture changes as fast just before and just after the
// window [i-k, i+k] as inside it (_steady_morph).
bool SteadyMorph(const Detector& d, int64_t i, int64_t k) {
    const int64_t n = d.n;
    const auto rate = [&](int64_t a, int64_t b) -> std::optional<double> {
        a = std::max<int64_t>(0, a);
        b = std::min<int64_t>(n - 1, b);
        if (b - a < k) return std::nullopt;
        return d.Mad(b, a) * (2.0 * k) / (b - a);
    };
    const std::optional<double> middle = rate(i - k, i + k);
    double aroundMax = -1.0;
    for (const auto& value : {rate(i - 3 * k, i - k), rate(i + k, i + 3 * k)})
        if (value) aroundMax = std::max(aroundMax, *value);
    return middle && *middle != 0.0 && aroundMax >= 0.0 &&
           *middle < 1.3 * aroundMax;
}

constexpr double kWipeMinTexture = 4.0;

// Gradual transitions where the new shot takes over the frame region by
// region (_wipes).
std::vector<std::pair<int64_t, double>> Wipes(const Detector& d,
                                              const Boundaries& boundaries,
                                              double cutThreshold) {
    const int64_t n = d.n;
    std::vector<Plane> tiny;
    for (int64_t i = 0; i < n; ++i)
        tiny.push_back(ResizeArea(d.F(i), kGridWidth, kGridHeight, true));
    std::vector<int64_t> taken;
    for (const auto& entry : boundaries) taken.push_back(entry.first);
    std::vector<std::pair<int64_t, double>> found;
    const auto sigValues = [](const Plane& p, const std::vector<bool>& sig) {
        std::vector<double> values;
        for (size_t c = 0; c < sig.size(); ++c)
            if (sig[c]) values.push_back(p.values[c]);
        return values;
    };
    for (double seconds : {0.3, 0.6, 1.0, 1.6}) {
        const int64_t L = std::max<int64_t>(6, RoundHalfEven(seconds * d.fps));
        for (int64_t s = 0; s < n - L; s += std::max<int64_t>(1, L / 6)) {
            const int64_t e = s + L;
            bool skip = false;
            for (int64_t b : taken)
                if (s - L / 2 <= b && b <= e + L / 2) skip = true;
            for (const auto& f : found)
                if (std::abs(s + L / 2 - f.first) <= L) skip = true;
            if (skip) continue;
            if (MeanAbsoluteDifference(tiny[s], tiny[e]) < 14) continue;
            double peak = 0.0;
            for (int64_t k = s + 1; k <= e; ++k)
                peak = std::max(peak, d.score[k]);
            if (peak >= cutThreshold) continue;  // a hard cut sits inside
            const Plane S = d.F(s), E = d.F(e);
            const Plane dab = BlockDifference(S, E);
            std::vector<double> all(dab.values.begin(), dab.values.end());
            const double limit = std::max(12.0, 0.5 * Median(all));
            std::vector<bool> sig(all.size());
            size_t sigCount = 0;
            for (size_t c = 0; c < all.size(); ++c) {
                sig[c] = all[c] > limit;
                sigCount += sig[c];
            }
            if (static_cast<double>(sigCount) / all.size() < 0.75)
                continue;  // most of the frame must change
            if (std::min(Texture(S), Texture(E)) < kWipeMinTexture)
                continue;  // smooth gradients, flat cards
            const std::vector<double> dabSig = sigValues(dab, sig);
            std::vector<double> us, fits;
            std::vector<std::vector<bool>> fresh;
            for (double q : {0.125, 0.25, 0.375, 0.5, 0.625, 0.75, 0.875}) {
                const Plane m = d.F(s + RoundHalfEven(q * L));
                const std::vector<double> da =
                    sigValues(BlockDifference(m, S), sig);
                const std::vector<double> db =
                    sigValues(BlockDifference(m, E), sig);
                int32_t fit = 0, isNew = 0;
                std::vector<bool> flags(da.size());
                for (size_t c = 0; c < da.size(); ++c) {
                    fit += std::min(da[c], db[c]) < 0.4 * dabSig[c] ||
                           da[c] + db[c] < 1.2 * dabSig[c];
                    flags[c] = db[c] < da[c];
                    isNew += flags[c];
                }
                fits.push_back(static_cast<double>(fit) / da.size());
                us.push_back(static_cast<double>(isNew) / da.size());
                fresh.push_back(std::move(flags));
            }
            const double middleFit =
                *std::min_element(fits.begin() + 1, fits.end() - 1);
            if (middleFit < 0.75 || !(us[1] < us[3] && us[3] < us[5]) ||
                us[1] > 0.45 || us[5] < 0.55 || us[5] - us[1] < 0.35)
                continue;
            size_t flipped = 0;
            for (size_t c = 0; c < dabSig.size(); ++c)
                for (size_t k = 1; k < fresh.size(); ++k)
                    if (fresh[k - 1][c] && !fresh[k][c]) {
                        ++flipped;
                        break;
                    }
            if (static_cast<double>(flipped) / dabSig.size() > 0.15)
                continue;  // a moving head flips blocks back and forth
            int64_t previous = 0, next = n - 1;
            for (int64_t b : taken) {
                if (b <= s) previous = std::max(previous, b);
                if (b >= e) next = std::min(next, b);
            }
            std::vector<double> around;
            for (const auto& [a, b] :
                 {std::make_pair(std::max(previous, s - L), s),
                  std::make_pair(e, std::min(next, e + L))}) {
                if (b - a < std::max<int64_t>(3, L / 3)) continue;
                around.push_back(
                    Mean(sigValues(BlockDifference(d.F(a), d.F(b)), sig)) * L /
                    (b - a));
            }
            if (!around.empty() &&
                Mean(dabSig) <
                    2.0 * *std::max_element(around.begin(), around.end()))
                continue;  // one shot with large motion
            if (MotionExplains(S, E)) continue;
            int64_t mid = s + L / 2;
            for (int64_t j = s + 1; j < e; ++j) {
                const Plane J = d.F(j);
                const std::vector<double> toEnd =
                    sigValues(BlockDifference(J, E), sig);
                const std::vector<double> toStart =
                    sigValues(BlockDifference(J, S), sig);
                int32_t closer = 0;
                for (size_t c = 0; c < toEnd.size(); ++c)
                    closer += toEnd[c] < toStart[c];
                if (static_cast<double>(closer) / toEnd.size() >= 0.5) {
                    mid = j;
                    break;
                }
            }
            found.push_back(
                {mid, Round3(*std::min_element(fits.begin(), fits.end()))});
        }
    }
    return found;
}

ShotTransitionKind KindFromName(const std::string& name) {
    if (name == "cut") return ShotTransitionKind::Cut;
    if (name == "jump") return ShotTransitionKind::Jump;
    if (name == "fade") return ShotTransitionKind::Fade;
    if (name == "dissolve") return ShotTransitionKind::Dissolve;
    if (name == "wipe") return ShotTransitionKind::Wipe;
    if (name == "slide") return ShotTransitionKind::Slide;
    if (name == "flash") return ShotTransitionKind::Flash;
    if (name == "blur") return ShotTransitionKind::Blur;
    if (name == "glitch") return ShotTransitionKind::Glitch;
    return ShotTransitionKind::Effect;
}

// OpenCV's 8-bit RGB to HSV, with its fixed-point tables.
struct HsvTables {
    int32_t sdiv[256];
    int32_t hdiv[256];
    HsvTables() {
        sdiv[0] = hdiv[0] = 0;
        for (int32_t i = 1; i < 256; ++i) {
            sdiv[i] = static_cast<int32_t>(
                std::nearbyint((255 << 12) / static_cast<double>(i)));
            hdiv[i] =
                static_cast<int32_t>(std::nearbyint((180 << 12) / (6.0 * i)));
        }
    }
};

}  // namespace

const char* ShotTransitionKindName(ShotTransitionKind kind) {
    switch (kind) {
        case ShotTransitionKind::Start:
            return "start";
        case ShotTransitionKind::Cut:
            return "cut";
        case ShotTransitionKind::Jump:
            return "jump";
        case ShotTransitionKind::Fade:
            return "fade";
        case ShotTransitionKind::Dissolve:
            return "dissolve";
        case ShotTransitionKind::Wipe:
            return "wipe";
        case ShotTransitionKind::Slide:
            return "slide";
        case ShotTransitionKind::Flash:
            return "flash";
        case ShotTransitionKind::Blur:
            return "blur";
        case ShotTransitionKind::Glitch:
            return "glitch";
        case ShotTransitionKind::Effect:
            return "effect";
    }
    return "effect";
}

void ShotThumbnailSize(int32_t width, int32_t height, int32_t& thumbnailWidth,
                       int32_t& thumbnailHeight) {
    // rea_video.media.scaled_size.
    int32_t w =
        width > 0 ? std::min(kShotThumbnailWidth, width) : kShotThumbnailWidth;
    w -= w % 2;
    int32_t h = width > 0 ? static_cast<int32_t>(std::nearbyint(
                                static_cast<double>(height) * w / width))
                          : w;
    h -= h % 2;
    thumbnailWidth = std::max(2, w);
    thumbnailHeight = std::max(2, h);
}

void AppendShotFrame(ShotFrameTrack& track, const uint8_t* rgb) {
    static const HsvTables tables;
    const size_t pixels = static_cast<size_t>(track.width) * track.height;
    std::vector<uint8_t> grey(pixels);
    std::array<float, kShotHistogramBins> histogram{};
    for (size_t index = 0; index < pixels; ++index) {
        const int32_t r = rgb[3 * index], g = rgb[3 * index + 1],
                      b = rgb[3 * index + 2];
        // cv2.COLOR_BGR2GRAY on 8 bits: 0.299 R + 0.587 G + 0.114 B in
        // 14-bit fixed point.
        grey[index] = static_cast<uint8_t>(
            (r * 4899 + g * 9617 + b * 1868 + (1 << 13)) >> 14);
        // cv2.COLOR_BGR2HSV on 8 bits: H in 0..179, S and V in 0..255.
        const int32_t v = std::max({r, g, b});
        const int32_t vmin = std::min({r, g, b});
        const int32_t diff = v - vmin;
        const int32_t vr = v == r ? -1 : 0;
        const int32_t vg = v == g ? -1 : 0;
        const int32_t s = (diff * tables.sdiv[v] + (1 << 11)) >> 12;
        int32_t h =
            (vr & (g - b)) +
            (~vr & ((vg & (b - r + 2 * diff)) + ((~vg) & (r - g + 4 * diff))));
        h = (h * tables.hdiv[diff] + (1 << 11)) >> 12;
        h += h < 0 ? 180 : 0;
        // cv2.calcHist with bins 16 x 4 x 4 over [0,180) x [0,256)^2.
        const int32_t hb = std::min(15, h * 16 / 180);
        const int32_t sb = s * 4 / 256;
        const int32_t vb = v * 4 / 256;
        histogram[hb * 16 + sb * 4 + vb] += 1.0f;
    }
    float total = 0.0f;
    for (float value : histogram) total += value;
    if (total > 0.0f)
        for (float& value : histogram) value /= total;

    Plane current{track.width, track.height, {}};
    current.values.assign(grey.begin(), grey.end());
    if (track.thumbnails.empty()) {
        track.histogram_distance.push_back(0.0);
        track.pixel_difference.push_back(0.0);
        track.changed.push_back(0.0);
    } else {
        const std::vector<uint8_t>& previousGrey = track.thumbnails.back();
        const std::array<float, kShotHistogramBins>& previousHistogram =
            track.histograms.back();
        // cv2.compareHist(..., HISTCMP_BHATTACHARYYA).
        double overlap = 0.0, sumA = 0.0, sumB = 0.0;
        for (int32_t k = 0; k < kShotHistogramBins; ++k) {
            overlap += std::sqrt(static_cast<double>(previousHistogram[k]) *
                                 histogram[k]);
            sumA += previousHistogram[k];
            sumB += histogram[k];
        }
        const double product = sumA * sumB;
        const double scale =
            std::abs(product) > std::numeric_limits<float>::epsilon()
                ? 1.0 / std::sqrt(product)
                : 1.0;
        track.histogram_distance.push_back(
            std::sqrt(std::max(1.0 - overlap * scale, 0.0)));
        Plane previous{track.width, track.height, {}};
        previous.values.assign(previousGrey.begin(), previousGrey.end());
        double sum = 0.0;
        for (size_t index = 0; index < pixels; ++index)
            sum += std::abs(current.values[index] - previous.values[index]);
        track.pixel_difference.push_back(sum / pixels / 255.0);
        const double threshold = std::max(
            6.0, 0.35 * std::min(PlaneStd(current), PlaneStd(previous)));
        int64_t changed = 0;
        for (size_t index = 0; index < pixels; ++index)
            changed += std::abs(current.values[index] -
                                previous.values[index]) > threshold;
        track.changed.push_back(static_cast<double>(changed) / pixels);
    }
    track.luma.push_back(PlaneMean(current));
    track.thumbnails.push_back(std::move(grey));
    track.histograms.push_back(histogram);
}

std::vector<DetectedShot> DetectShots(const ShotFrameTrack& track,
                                      const ShotDetectionSettings& settings) {
    const int64_t n = track.frames();
    if (n == 0) return {};
    Detector d{
        track, n,  track.frames_per_second > 0 ? track.frames_per_second : 30.0,
        {},    {}, {}};
    const double fps = d.fps;
    const double cutThreshold = settings.cut_threshold;
    for (const std::vector<uint8_t>& thumb : track.thumbnails)
        d.full.push_back(
            {thumb.data(), track.width, track.height, track.width});
    d.score.resize(n);
    for (int64_t i = 0; i < n; ++i)
        d.score[i] =
            0.6 * track.histogram_distance[i] +
            0.4 * std::clamp(track.pixel_difference[i] * 4.0, 0.0, 1.0);
    d.score[0] = 0.0;
    const int64_t radius = std::max<int64_t>(4, RoundHalfEven(fps * 0.5));
    const std::vector<double> base = LocalMedian(d.score, radius);
    Boundaries boundaries;

    // 1) hard cuts: a spike well above local activity that changes most of
    //    the frame (a title popping in over a static layout changes only a
    //    region: not a cut)
    const std::vector<double>& chg = track.changed;
    const std::vector<double> chgBase = LocalMedian(chg, radius);
    std::vector<std::array<double, 4>> restBreaks;
    const bool lowRate = fps <= kLockedMaxFps;
    if (lowRate) restBreaks = RestBreaks(d, radius);
    for (int64_t i = 1; i < n; ++i) {
        const double s = d.score[i];
        const bool strong =
            s > cutThreshold && s > base[i] * 2.5 + 0.06 && chg[i] > 0.25;
        const bool relative = chg[i] > 0.45 && chg[i] > chgBase[i] * 3 + 0.2 &&
                              s > base[i] * 4 + 0.03;
        // a one-frame swap between two still layouts (slides, cards on the
        // same ground): the picture before it is digitally frozen
        bool stillSwap = s > cutThreshold &&
                         track.histogram_distance[i] > 0.25 && chg[i] > 0.18 &&
                         chgBase[i] < 0.01 && s > base[i] * 5 + 0.1 && i >= 3;
        if (stillSwap) {
            double frozen = 0.0;
            for (int64_t k = i - 3; k < i; ++k)
                frozen = std::max(frozen, track.pixel_difference[k]);
            stillSwap = frozen < 1e-3;
        }
        const bool jump =
            JumpCut(d, i) || (lowRate && LockedJump(d, restBreaks, i));
        if (strong || relative || stillSwap || jump) {
            // a flash or a strobe, or the frame where a short flash or
            // glitch ends: the picture is back, so nothing was cut
            if (BriefFlash(d, i) || BackToBefore(d, i)) continue;
            // the light changed on one scene: nothing was cut (RF5)
            if (LightChange(ToPlane(d.full[i - 1]), ToPlane(d.full[i]))) {
                continue;
            }
            // a jump cut keeps the camera setup: same colours, less than
            // half the frame changes
            const bool sameTake =
                jump && track.histogram_distance[i] < 0.4 && chg[i] < 0.5;
            boundaries[i] = {sameTake ? "jump" : "cut", std::max(s, chg[i])};
        }
    }

    // 2) fades through black or white: luma dips to an extreme and comes back
    const double loL = std::min(10.0, Percentile(track.luma, 50) * 0.35);
    std::vector<bool> dark(n);
    for (int64_t i = 0; i < n; ++i)
        dark[i] = track.luma[i] < loL || track.luma[i] > 248;
    for (int64_t i = 0; i < n;) {
        if (!dark[i]) {
            ++i;
            continue;
        }
        int64_t j = i;
        while (j < n && dark[j]) ++j;
        // a fade passes through an (almost) uniform frame; a white page
        // with a title on it is a shot, not a fade
        double flattest = std::numeric_limits<double>::infinity();
        for (int64_t k = i; k < j; ++k)
            flattest = std::min(flattest, ThumbStd(d.full[k]));
        if (0 < i && j < n && (j - i) <= fps * 2.5 && flattest < 4.0) {
            const int64_t mid =
                j;  // the next shot starts after the fade-in begins
            bool near = false;
            for (const auto& entry : boundaries)
                if (std::abs(mid - entry.first) < radius) near = true;
            if (!near) boundaries[mid] = {"fade", 0.5};
        }
        i = j;
    }

    // 3) dissolves: frame i is a linear blend of frames i-k and i+k (the
    //    middle frame of a move is not a blend of its endpoints)
    int64_t hardCuts = 0;
    for (const auto& entry : boundaries) hardCuts += entry.second.kind == "cut";
    const std::array<int32_t, 4> box = CropBox(d.full, hardCuts);
    const int32_t y0 = box[0], y1 = box[1], x0 = box[2], x1 = box[3];
    for (const Thumb& thumb : d.full)
        d.cropped.push_back(
            {thumb.pixels + static_cast<ptrdiff_t>(y0) * thumb.stride + x0,
             x1 - x0, y1 - y0, thumb.stride});
    const bool gradual = settings.gradual && n > 2 * fps;
    if (gradual) {
        std::vector<int64_t> ks = {
            std::max<int64_t>(2, RoundHalfEven(fps * 0.12)),
            std::max<int64_t>(3, RoundHalfEven(fps * 0.2)),
            std::max<int64_t>(5, RoundHalfEven(fps * 0.45))};
        std::sort(ks.begin(), ks.end());
        ks.erase(std::unique(ks.begin(), ks.end()), ks.end());
        for (int64_t k : ks) {
            struct Candidate {
                int64_t i;
                double resid;
            };
            std::vector<Candidate> candidates;
            for (int64_t i = k; i < n - k; ++i) {
                double peak = 0.0;
                for (int64_t q = i - k + 1; q < i + k + 1; ++q)
                    peak = std::max(peak, d.score[q]);
                if (peak >= cutThreshold) continue;
                const Plane A = d.F(i - k), B = d.F(i + k);
                const double threshold =
                    std::max(6.0, 0.35 * std::min(PlaneStd(A), PlaneStd(B)));
                int64_t farCount = 0;
                double denominator = 0.0, dot = 0.0, absD = 0.0;
                const Plane M = d.F(i);
                for (size_t q = 0; q < A.values.size(); ++q) {
                    const double D = B.values[q] - A.values[q];
                    farCount += std::abs(D) > threshold;
                    denominator += D * D;
                    dot += (M.values[q] - A.values[q]) * D;
                    absD += std::abs(D);
                }
                if (static_cast<double>(farCount) / A.values.size() < 0.15)
                    continue;
                if (denominator <= 0.0) continue;
                const double alpha = dot / denominator;
                if (!(0.2 <= alpha && alpha <= 0.8)) continue;
                double residual = 0.0;
                for (size_t q = 0; q < A.values.size(); ++q)
                    residual += std::abs(
                        M.values[q] -
                        (A.values[q] + alpha * (B.values[q] - A.values[q])));
                const double resid = (residual / A.values.size()) /
                                     (absD / A.values.size() + 1e-6);
                // an animated gradient is a blend of its neighbours at every
                // frame, at a steady rate: require a burst of change
                if (resid < 0.20 && !SteadyMorph(d, i, k) &&
                    !MotionExplains(A, B) && !SameStructure(A, B))
                    candidates.push_back({i, resid});
            }
            std::stable_sort(candidates.begin(), candidates.end(),
                             [](const Candidate& a, const Candidate& b) {
                                 return a.resid < b.resid;
                             });
            for (const Candidate& candidate : candidates) {
                bool clear = true;
                for (const auto& entry : boundaries)
                    if (std::abs(candidate.i - entry.first) <= 2 * k)
                        clear = false;
                if (clear)
                    boundaries[candidate.i] = {"dissolve",
                                               Round3(1.0 - candidate.resid)};
            }
        }
    }

    // 4) wipes and other region-by-region editor transitions
    if (gradual)
        for (const auto& [frame, strength] : Wipes(d, boundaries, cutThreshold))
            boundaries[frame] = {"wipe", strength};

    // 5) any other transition without a hard cut inside; then every boundary
    //    gets its span, kind and direction, and parts of one transition are
    //    joined
    std::map<int64_t, std::pair<int64_t, int64_t>> spans;
    std::map<int64_t, Described> described;
    if (gradual) {
        std::vector<int64_t> taken;
        for (const auto& entry : boundaries) taken.push_back(entry.first);
        for (const auto& [a, z, mid] : FindGradual(d, taken)) {
            double peak = 0.0;
            for (int64_t q = a + 1; q <= z; ++q)
                peak = std::max(peak, d.score[q]);
            if (peak < cutThreshold || z - a > 2) {
                boundaries[mid] = {"gradual", 0.5};
                spans[mid] = {a, z};
            }
        }
        described = Resolve(d, boundaries, spans);
    } else {
        for (const auto& [b, boundary] : boundaries)
            described[b] = {
                {boundary.kind, "", "", ""}, b - 1, b, boundary.strength};
    }
    boundaries.clear();
    for (const auto& [b, desc] : described)
        boundaries[b] = {desc.kind.type, desc.strength};

    const std::vector<int64_t> stillChanges = StillChanges(d, described);

    // assemble shots with a minimum length. Boundaries closer than that are
    // one transition, or a flash next to a cut: keep the strongest. A very
    // short shot survives when both of its cuts are clean hard cuts and
    // nothing moves inside it (an insert in a fast edit), or when it is a
    // still picture of kStillShotSeconds or more opened by a hard cut.
    const int64_t minLength = std::max<int64_t>(
        1, RoundHalfEven(settings.minimum_shot_seconds * fps));
    const int64_t shortLength =
        std::max<int64_t>(1, RoundHalfEven(kShortShotSeconds * fps));
    const int64_t stillLength =
        std::max<int64_t>(1, RoundHalfEven(kStillShotSeconds * fps));
    const auto hardCut = [&](int64_t frame) {
        const auto found = boundaries.find(frame);
        return found != boundaries.end() &&
               (found->second.kind == "cut" || found->second.kind == "jump");
    };
    std::vector<int64_t> kept;
    for (const auto& entry : boundaries) {
        const int64_t b = entry.first;
        const int64_t previous = kept.empty() ? 0 : kept.back();
        const int64_t gap = b - previous;
        double inside = 0.0;
        for (int64_t k = previous + 1; k < b; ++k)
            inside = std::max(inside, track.changed[k]);
        // a transition at one end, a clean cut or another transition at the
        // other: the shot is the frames outside the transitions' spans
        const auto transition = [&](int64_t frame) {
            const auto found = boundaries.find(frame);
            return found != boundaries.end() && found->second.kind != "cut" &&
                   found->second.kind != "jump" && described.count(frame) > 0;
        };
        const bool opened = !kept.empty() && transition(previous);
        bool betweenTransitions = false;
        if ((opened || transition(b)) &&
            (CleanCut(boundaries, b) || transition(b)) &&
            (kept.empty() || CleanCut(boundaries, previous) || opened)) {
            const int64_t open =
                opened ? std::max(previous, described.at(previous).last_frame)
                       : previous;
            const int64_t close =
                transition(b) ? std::min(b - 1, described.at(b).first_frame - 1)
                              : b - 1;
            double own = 0.0;
            for (int64_t k = open + 1; k <= close; ++k) {
                own = std::max(own, track.changed[k]);
            }
            betweenTransitions =
                close - open + 1 >= shortLength && own < kTransitionShotInside;
        }
        if (gap >= minLength ||
            (gap >= shortLength && CleanCut(boundaries, b) &&
             (kept.empty() || CleanCut(boundaries, previous)) &&
             inside < 0.3) ||
            betweenTransitions ||
            (gap >= stillLength && hardCut(b) && inside < kStillShotInside)) {
            kept.push_back(b);
        } else if (!kept.empty() &&
                   entry.second.strength > boundaries[previous].strength &&
                   b - (kept.size() > 1 ? kept[kept.size() - 2] : 0) >=
                       shortLength) {
            kept.back() = b;
        }
    }
    if (!kept.empty() && n - kept.back() < minLength)
        kept.pop_back();  // a short tail joins the last shot

    std::vector<DetectedShot> shots;
    int64_t start = 0;
    std::string kind = "start";
    double strength = 0.0;
    std::vector<int64_t> ends = kept;
    ends.push_back(n);
    for (int64_t b : ends) {
        DetectedShot shot;
        shot.first_frame = start;
        shot.end_frame = b;
        shot.boundary_strength = strength;
        if (kind == "start") {
            shot.transition.kind = ShotTransitionKind::Start;
        } else {
            shot.transition.kind = KindFromName(kind);
            const auto found = described.find(start);
            if (found != described.end()) {
                shot.transition.first_frame = found->second.first_frame;
                shot.transition.last_frame = found->second.last_frame;
                shot.transition.via = found->second.kind.via;
                shot.transition.direction = found->second.kind.direction;
                shot.transition.mode = found->second.kind.mode;
            } else {
                shot.transition.first_frame = start - 1;
                shot.transition.last_frame = start;
            }
        }
        shots.push_back(std::move(shot));
        if (b < n) {
            kind = boundaries[b].kind;
            strength = boundaries[b].strength;
        }
        start = b;
    }
    for (DetectedShot& shot : shots) {
        for (int64_t mark : stillChanges)
            if (shot.first_frame + minLength <= mark &&
                mark <= shot.end_frame - minLength)
                shot.still_changes.push_back(mark);
        if (shot.transition.kind == ShotTransitionKind::Cut ||
            shot.transition.kind == ShotTransitionKind::Flash) {
            shot.flash_frames =
                FlashFrames(track.luma, shot.first_frame, shot.end_frame, fps);
            if (shot.flash_frames > 0) {
                shot.transition.kind = ShotTransitionKind::Flash;
                shot.transition.first_frame = shot.first_frame;
                shot.transition.last_frame =
                    shot.first_frame + shot.flash_frames;
            }
        }
    }
    return shots;
}
