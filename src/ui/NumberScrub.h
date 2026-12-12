#pragma once

// CH9 -- docs/roadmap/CHARTE-2026-11.md. A number changed by dragging
// across it, left to lower and right to raise, as in Resolve's Inspector
// (the author, 21 November 2026: "on peut glisser à droite et à gauche sur le
// chiffre"). What a drag of so many points does to the value is decided
// here, where it is tested; the field only reports the pointer's motion.
//
// The motion is relative: the field hides and holds the pointer while it
// drags and hands over each event's delta, so the value never jumps where
// the pointer would have met the screen's edge (a fault Resolve's users
// report). A modifier changes the rate from the next delta on, never the
// value already reached: pressing Option halfway does not jump back.
//
// The value moves on the grid of the field's own step, the one its typed
// values are rounded to (FieldEdit, CharterPanelModel.h): what the field
// shows during a drag is what its commit writes. Option is therefore
// slower travel on that grid, not a finer grid.
//
// Portable: no AppKit (tests/number_scrub_tests.cc).

#include <optional>

namespace ui::scrub {

struct Spec {
    std::optional<double> min;
    std::optional<double> max;
    // The value moves by whole steps of this; a step that is not positive
    // is taken as 1.
    double step = 1.0;
};

// How far, in points, a press travels before it is a drag: under it, the
// press is a click, and the field is typed in.
inline constexpr double kThresholdPoints = 3.0;
// The travel of one step, plain.
inline constexpr double kPointsPerStep = 2.0;
// Option: this many times the travel per step.
inline constexpr double kFineFactor = 5.0;
// Shift: this many steps for the travel of one.
inline constexpr double kCoarseFactor = 10.0;

// One drag. `raw` is the value travelled so far, before rounding, kept
// apart from what is shown so that rounding never accumulates.
struct State {
    double start = 0.0;
    double raw = 0.0;
};

// A drag beginning on `value`, clamped to the bounds.
State Begin(const Spec& spec, double value);

// `deltaPoints` more travel (rightward positive) at the rate the modifiers
// held now give; the value to show: `raw` rounded to a whole number of
// steps, then within the bounds (a bound off the grid is reached, not
// skipped). `raw` itself stays within the bounds, so that turning back
// past a bound moves the value at once.
double Move(State& state, const Spec& spec, double deltaPoints, bool fine,
            bool coarse);

// Whether a press that has moved (dx, dy) points is a drag.
bool IsDrag(double dx, double dy);

}  // namespace ui::scrub
