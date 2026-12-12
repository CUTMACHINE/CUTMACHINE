#include "PitchTrack.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace {

// The work rate: about 16 kHz, by averaging whole groups of samples. A voice's
// pitch lies under 500 Hz; averaging three samples of 48 kHz keeps it and
// thins the lags searched by three.
int32_t DecimationFactor(int32_t sampleRate) {
    return sampleRate >= 32000 ? sampleRate / 16000 : 1;
}

// The lags searched and the integration window, in work samples. The
// window holds one period of the lowest pitch searched, as in the paper.
struct YinShape {
    int32_t factor = 1;
    double rate = 0.0;
    int64_t tau_min = 2;
    int64_t tau_max = 2;
    int64_t window = 2;
};

YinShape ShapeFor(int32_t sampleRate, const PitchTrackSettings& settings) {
    YinShape shape;
    shape.factor = DecimationFactor(sampleRate);
    shape.rate = static_cast<double>(sampleRate) / shape.factor;
    shape.tau_min = std::max<int64_t>(
        2, static_cast<int64_t>(std::floor(shape.rate / settings.maximum_hz)));
    shape.tau_max = std::max<int64_t>(
        shape.tau_min + 2,
        static_cast<int64_t>(std::ceil(shape.rate / settings.minimum_hz)));
    shape.window = shape.tau_max;
    return shape;
}

int32_t LevelDbfs(double meanSquare) {
    if (!(meanSquare > 0.0)) {
        return -120;
    }
    const double level = 10.0 * std::log10(meanSquare);
    if (level <= -120.0) {
        return -120;
    }
    return static_cast<int32_t>(std::lround(level));
}

}  // namespace

int64_t PitchFrameSpan(int32_t sampleRate, const PitchTrackSettings& settings) {
    if (sampleRate <= 0 || settings.minimum_hz <= 0 ||
        settings.maximum_hz <= 0) {
        return 0;
    }
    const YinShape shape = ShapeFor(sampleRate, settings);
    return (shape.window + shape.tau_max) * shape.factor;
}

bool TrackPitch(const std::vector<float>& mono, int32_t sampleRate,
                int64_t first, int64_t end, const PitchTrackSettings& settings,
                std::vector<PitchFrame>& frames, std::string& error) {
    frames.clear();
    error.clear();
    if (sampleRate < 8000) {
        error = "a pitch is tracked on 8 kHz or more";
        return false;
    }
    if (settings.minimum_hz < 20 || settings.maximum_hz > 2000 ||
        settings.minimum_hz >= settings.maximum_hz) {
        error = "the pitch range must lie within 20 to 2000 Hz";
        return false;
    }
    if (settings.hop_milliseconds < 1 || settings.hop_milliseconds > 100) {
        error = "the hop must be 1 to 100 ms";
        return false;
    }
    // Written as "not inside" so that a NaN threshold is refused too.
    const auto inside = [](double value) {
        return value > 0.0 && value <= 1.0;
    };
    if (!inside(settings.threshold) || !inside(settings.voicing_threshold)) {
        error = "the thresholds must lie in (0, 1]";
        return false;
    }
    if (end < first) {
        error = "the stretch to track ends before it starts";
        return false;
    }
    const YinShape shape = ShapeFor(sampleRate, settings);
    const int64_t factor = shape.factor;
    // The signal at the work rate.
    std::vector<double> work(mono.size() / static_cast<size_t>(factor));
    for (size_t index = 0; index < work.size(); ++index) {
        double sum = 0.0;
        for (int64_t offset = 0; offset < factor; ++offset) {
            sum += mono[(index * static_cast<size_t>(factor)) +
                        static_cast<size_t>(offset)];
        }
        work[index] = sum / static_cast<double>(factor);
    }
    const int64_t count = static_cast<int64_t>(work.size());
    const int64_t span = shape.window + shape.tau_max;
    const int64_t hop = std::max<int64_t>(
        1,
        (static_cast<int64_t>(sampleRate) * settings.hop_milliseconds) / 1000);
    std::vector<double> normalised(static_cast<size_t>(shape.tau_max + 1));
    for (int64_t centre = first; centre < end; centre += hop) {
        const int64_t start = (centre / factor) - (span / 2);
        if (start < 0 || start + span > count) {
            continue;
        }
        PitchFrame frame;
        frame.centre = centre;
        double energy = 0.0;
        for (int64_t index = start; index < start + span; ++index) {
            energy += work[static_cast<size_t>(index)] *
                      work[static_cast<size_t>(index)];
        }
        frame.level_dbfs = LevelDbfs(energy / static_cast<double>(span));
        // The difference function and its cumulative mean normalisation
        // (the paper's steps 2 and 3).
        double running = 0.0;
        normalised[0] = 1.0;
        for (int64_t tau = 1; tau <= shape.tau_max; ++tau) {
            double sum = 0.0;
            for (int64_t offset = 0; offset < shape.window; ++offset) {
                const double delta =
                    work[static_cast<size_t>(start + offset)] -
                    work[static_cast<size_t>(start + offset + tau)];
                sum += delta * delta;
            }
            running += sum;
            normalised[static_cast<size_t>(tau)] =
                running > 0.0 ? sum * static_cast<double>(tau) / running : 1.0;
        }
        // The first dip under the absolute threshold, followed down to its
        // floor; without one, the lowest point of the range (step 4).
        int64_t chosen = -1;
        for (int64_t tau = shape.tau_min; tau < shape.tau_max; ++tau) {
            if (normalised[static_cast<size_t>(tau)] < settings.threshold) {
                chosen = tau;
                while (chosen + 1 < shape.tau_max &&
                       normalised[static_cast<size_t>(chosen + 1)] <
                           normalised[static_cast<size_t>(chosen)]) {
                    ++chosen;
                }
                break;
            }
        }
        if (chosen < 0) {
            chosen = shape.tau_min;
            for (int64_t tau = shape.tau_min; tau < shape.tau_max; ++tau) {
                if (normalised[static_cast<size_t>(tau)] <
                    normalised[static_cast<size_t>(chosen)]) {
                    chosen = tau;
                }
            }
        }
        // A parabola through the dip and its two neighbours (step 5).
        const double left = normalised[static_cast<size_t>(chosen - 1)];
        const double middle = normalised[static_cast<size_t>(chosen)];
        const double right = normalised[static_cast<size_t>(chosen + 1)];
        const double curvature = left - (2.0 * middle) + right;
        double shift = curvature > 0.0 ? 0.5 * (left - right) / curvature : 0.0;
        shift = std::clamp(shift, -1.0, 1.0);
        const double period = static_cast<double>(chosen) + shift;
        frame.aperiodicity = middle;
        const double hz = period > 0.0 ? shape.rate / period : 0.0;
        frame.voiced = middle <= settings.voicing_threshold &&
                       frame.level_dbfs >= settings.minimum_level_dbfs &&
                       hz >= settings.minimum_hz && hz <= settings.maximum_hz;
        frame.hz = frame.voiced ? hz : 0.0;
        frames.push_back(frame);
    }
    return true;
}
