// CH9 -- docs/roadmap/CHARTE-2026-11.md. A number dragged across, left to
// lower and right to raise: the rate per point, Option and Shift, the
// bounds, a modifier pressed halfway, and the press that stays a click.

#include "NumberScrub.h"
#include "TestSupport.h"

#include <cmath>
#include <iostream>
#include <string>

namespace {

using ui::scrub::Begin;
using ui::scrub::IsDrag;
using ui::scrub::kCoarseFactor;
using ui::scrub::kFineFactor;
using ui::scrub::kPointsPerStep;
using ui::scrub::Move;
using ui::scrub::Spec;
using ui::scrub::State;

bool Near(double a, double b) { return std::abs(a - b) < 1e-9; }

std::string Str(double value) { return std::to_string(value); }

}  // namespace

int main() {
    // A margin: 0 to 50 %, by 0.5.
    Spec margin;
    margin.min = 0.0;
    margin.max = 50.0;
    margin.step = 0.5;

    Test("plain travel: one step per kPointsPerStep points", [&] {
        State state = Begin(margin, 10.0);
        Check(Near(Move(state, margin, 0.0, false, false), 10.0),
              "no travel, no change");
        double value = Move(state, margin, kPointsPerStep, false, false);
        Check(Near(value, 10.5), "one step to the right: " + Str(value));
        value = Move(state, margin, -3 * kPointsPerStep, false, false);
        Check(Near(value, 9.0), "three steps back to the left: " + Str(value));
    });

    Test("travel under half a step changes nothing shown", [&] {
        State state = Begin(margin, 10.0);
        const double value =
            Move(state, margin, 0.4 * kPointsPerStep, false, false);
        Check(Near(value, 10.0), "0.4 of a step: " + Str(value));
        const double more =
            Move(state, margin, 0.4 * kPointsPerStep, false, false);
        Check(Near(more, 10.5),
              "the travel adds up: 0.8 of a step shows one: " + Str(more));
    });

    Test("Option: the same steps, kFineFactor times the travel", [&] {
        State state = Begin(margin, 10.0);
        double value = Move(state, margin, kPointsPerStep, true, false);
        Check(Near(value, 10.0),
              "one plain step's travel, fine: " + Str(value));
        value = Move(state, margin, (kFineFactor - 1.0) * kPointsPerStep, true,
                     false);
        Check(Near(value, 10.5),
              "kFineFactor plain travels make one step: " + Str(value));
    });

    Test("Shift: kCoarseFactor steps for the travel of one", [&] {
        State state = Begin(margin, 10.0);
        const double value = Move(state, margin, kPointsPerStep, false, true);
        Check(Near(value, 10.0 + kCoarseFactor * 0.5),
              "one travel, coarse: " + Str(value));
    });

    Test("a modifier pressed halfway keeps the value reached", [&] {
        State state = Begin(margin, 10.0);
        const double plain =
            Move(state, margin, 4 * kPointsPerStep, false, false);
        Check(Near(plain, 12.0), "four plain steps: " + Str(plain));
        const double held = Move(state, margin, 0.0, true, true);
        Check(Near(held, 12.0),
              "Option and Shift pressed, no travel: unchanged: " + Str(held));
    });

    Test("the bounds hold, and turning back moves at once", [&] {
        State state = Begin(margin, 49.0);
        double value = Move(state, margin, 100 * kPointsPerStep, false, false);
        Check(Near(value, 50.0), "far past the maximum: " + Str(value));
        value = Move(state, margin, -kPointsPerStep, false, false);
        Check(Near(value, 49.5),
              "one step back from past the maximum: " + Str(value));
        value = Move(state, margin, -1000 * kPointsPerStep, false, false);
        Check(Near(value, 0.0), "far past the minimum: " + Str(value));
    });

    Test("a start outside the bounds is brought inside", [&] {
        State state = Begin(margin, 80.0);
        Check(Near(state.start, 50.0) && Near(state.raw, 50.0),
              "begun above the maximum");
        Check(Near(Move(state, margin, 0.0, false, false), 50.0),
              "and shown at it");
    });

    Test("a bound off the grid is reached, not skipped", [&] {
        Spec size;
        size.min = 1.0;
        size.max = 9.25;
        size.step = 0.5;
        State state = Begin(size, 8.0);
        const double top =
            Move(state, size, 100 * kPointsPerStep, false, false);
        Check(Near(top, 9.0) || Near(top, 9.25),
              "near the maximum off the grid: " + Str(top));
        Check(top <= 9.25, "never past the maximum: " + Str(top));
    });

    Test("no bounds, no step: whole numbers either way", [&] {
        Spec free;
        free.step = 0.0;
        State state = Begin(free, 3.0);
        const double value =
            Move(state, free, -10 * kPointsPerStep, false, false);
        Check(Near(value, -7.0), "ten steps of 1 down: " + Str(value));
    });

    Test("a press is a drag from kThresholdPoints", [&] {
        Check(!IsDrag(0.0, 0.0), "no travel is a click");
        Check(!IsDrag(2.0, 1.0), "under the threshold is a click");
        Check(IsDrag(3.0, 0.0), "the threshold across is a drag");
        Check(IsDrag(0.0, -4.0), "a vertical travel counts too");
    });

    if (failures == 0) std::cout << "number scrub tests passed\n";
    return failures == 0 ? 0 : 1;
}
