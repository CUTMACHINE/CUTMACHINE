#include "NumberScrub.h"

#include <algorithm>
#include <cmath>

namespace ui::scrub {

namespace {

double StepOf(const Spec& spec) {
    return spec.step > 0.0 && std::isfinite(spec.step) ? spec.step : 1.0;
}

double Bounded(const Spec& spec, double value) {
    if (spec.min) {
        value = std::max(value, *spec.min);
    }
    if (spec.max) {
        value = std::min(value, *spec.max);
    }
    return value;
}

}  // namespace

State Begin(const Spec& spec, double value) {
    State state;
    state.start = Bounded(spec, std::isfinite(value) ? value : 0.0);
    state.raw = state.start;
    return state;
}

double Move(State& state, const Spec& spec, double deltaPoints, bool fine,
            bool coarse) {
    const double step = StepOf(spec);
    if (std::isfinite(deltaPoints)) {
        double perPoint = step / kPointsPerStep;
        if (fine) {
            perPoint /= kFineFactor;
        }
        if (coarse) {
            perPoint *= kCoarseFactor;
        }
        state.raw = Bounded(spec, state.raw + deltaPoints * perPoint);
    }
    return Bounded(spec, std::round(state.raw / step) * step);
}

bool IsDrag(double dx, double dy) {
    return std::hypot(dx, dy) >= kThresholdPoints;
}

}  // namespace ui::scrub
