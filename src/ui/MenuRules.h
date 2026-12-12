#pragma once

// DC3 -- docs/roadmap/DECOUPAGE-2026-10.md, step 5. What the window's menus
// decide without AppKit: which of its two histories Cmd+Z and Cmd+Shift+Z
// take (the open timeline's or the project's), and the rules that a menu
// item's validation and its handler each wrote for themselves -- the shot a
// cut splits, the shot a grade is copied from, how many selected media read
// as a colour input. The window test plays these through the menus, where a
// wrong answer only greys an item; this is plain C++, and
// tests/menu_rules_tests.cc runs it. The window keeps the items, their
// states and what each handler does next.

#include "Document.h"
#include "RationalTime.h"
#include "Ulid.h"

#include <cstddef>
#include <optional>
#include <vector>

namespace ui::menu_rules {

// The window's two histories: the open timeline's EditLog, and the
// project's (timelines created, renamed, removed; bins).
enum class History { Timeline, Project };

// The history an undo takes: the one last edited while it has an entry to
// undo, otherwise the one that has. Nullopt when neither has, which is
// also when the menu item is greyed.
//
// The two histories hold no common order, so this is not chronological:
// after a timeline edit, a project edit, then a timeline edit, the second
// undo takes the first timeline edit, and the project edit comes third.
std::optional<History> UndoHistory(History lastEdited, size_t timelineApplied,
                                   size_t projectApplied);

// The same for a redo, over the entries each history has undone.
std::optional<History> RedoHistory(History lastEdited, size_t timelineUndone,
                                   size_t projectUndone);

// Whether a cut at `at` splits `clip`: strictly inside it, since a cut on
// either edge splits nothing. The blade's preview and both cut commands
// ask this.
bool CutsInside(const DocumentClip& clip, const RationalTime& at);

// The clip « Couper au curseur » splits: `clipId`, when `at` cuts inside
// it (CutsInside); null otherwise.
const DocumentClip* ClipToCutAt(const Document& document, const Ulid& clipId,
                                const RationalTime& at);

// The clip a grade is copied from: the only one selected, when it carries
// a grade (ClipGradeRefusal); null otherwise.
const DocumentClip* GradeSourceClip(const Document& document,
                                    const std::vector<Ulid>& selected);

// Whether a media can have a picture whose colour input the menu sets: not
// one probed and found without video. A media not yet probed may have one.
bool MayHavePicture(const LibraryMedia& media);

// For the « Entrée couleur » menu: how many selected media have a picture,
// and how many of those read as the choice at `choiceIndex`
// (ui::media_panel::ColorInputChoices). An id the library does not hold is
// skipped.
struct ColorInputCount {
    size_t pictures = 0;
    size_t matching = 0;
};
ColorInputCount CountColorInput(const Document& document,
                                const std::vector<Ulid>& mediaIds,
                                size_t choiceIndex);

// The check an item shows: off when no picture matches, on when every one
// does, mixed when some do.
enum class CheckMark { Off, On, Mixed };
CheckMark ColorInputMark(const ColorInputCount& count);

}  // namespace ui::menu_rules
