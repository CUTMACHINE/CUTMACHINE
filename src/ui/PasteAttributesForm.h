#pragma once

// IE8 -- docs/roadmap/INSPECTEUR-2026-11.md, issue #384. The window's
// « Coller les attributs » (Paste Attributes) dialog as policy: its boxes,
// grouped as Resolve groups them, their titles, which ones it checks when it
// opens, what it remembers once accepted, where each row sits, and the line
// the window says when it is done. Plain C++
// (tests/paste_attributes_form_tests.cc); AppDelegate+Inspector.mm builds
// the controls from it and applies the step ClipAttributePaste.h builds.

#include "ClipAttributePaste.h"
#include "UiTheme.h"

#include <optional>
#include <string>
#include <vector>

namespace ui::paste_attributes {

struct Row {
    ClipAttribute attribute;
    const char* title;
};

struct Group {
    const char* title;
    std::vector<Row> rows;
};

// Every attribute once, in ClipAttribute's order, under Resolve's headings.
const std::vector<Group>& Groups();

// The option under the boxes: Premiere's "Scale Attribute Times".
inline constexpr const char kStretchTitle[] =
    "Étirer les images clés à la durée de chaque plan";

// The boxes checked when the dialog opens: what was checked when it was
// last accepted, or DefaultClipAttributes() before that (`stored` nullopt).
// A stored name this build does not know is ignored.
std::vector<ClipAttribute> InitialChecks(
    const std::optional<std::vector<std::string>>& stored);

// What is remembered once the dialog is accepted, as ClipAttributeName
// spells it. A box the copied clip left disabled (`enabled` false) keeps
// what was remembered for it: a shot copied without its sound does not
// forget that the gain is usually pasted.
std::vector<std::string> StoredAfter(
    const std::optional<std::vector<std::string>>& stored,
    const std::vector<ClipAttribute>& enabled,
    const std::vector<ClipAttribute>& checked);

// Where each line of the form sits, from the top, in points.
inline constexpr double kFormWidth = 440.0;
inline constexpr double kGroupTitleHeight = 18.0;
inline constexpr double kRowHeight = 22.0;
inline constexpr double kRowIndent = theme::kSpaceL;
inline constexpr double kGroupGap = theme::kSpaceS;

struct LineFrame {
    // Nullopt for a group's title; the option has none either and is last.
    std::optional<ClipAttribute> attribute;
    bool option = false;
    const char* title = "";
    double top = 0.0;
    double height = 0.0;
    double indent = 0.0;
};

struct FormLayout {
    std::vector<LineFrame> lines;
    double height = 0.0;
};

FormLayout Layout();

// The line the window says once the step is applied: how many shots took
// something (a shot and its linked sounds count once), how many settings
// were left, and that one undo takes it back.
std::string Summary(const ClipAttributePaste& paste);

}  // namespace ui::paste_attributes
