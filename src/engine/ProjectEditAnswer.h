#pragma once

// AX1, ITW7 -- docs/roadmap/AX-2026-09.md. What an edit of the project
// (add, clone, remove or rename a timeline, file it in a bin...) answers,
// and which timeline a window that relays an agent shows after it.
//
// WHY THIS FILE EXISTS. The project server answered such an edit with the
// timelines it created and removed, diffed (Cli.cc, ITW7), as the reference
// documents. The window that relays an agent (AppDelegate+Lifecycle.mm)
// answered instead with `timeline_id`, the project's active timeline after
// the edit, which it took for the timeline just created and then
// activated. A clone made without `activate` therefore came back under the
// id of the timeline it was cloned beside, and an agent declining a film
// into eight timelines on 2 December 2026 had to find each clone by
// list_timelines. One writer now answers for both, and the window keeps
// the timeline it shows unless the edit chose another.

#include "Operations.h"
#include "Project.h"

#include <string>
#include <vector>

namespace project_edit_answer {

// The project's timelines, in its order: what an edit is diffed against.
std::vector<Ulid> TimelineIds(const Project& project);

// The answer: {"ok":true,"project_hash":"...","created_timeline_ids":[...],
// "removed_timeline_ids":[...]}, each list present only when it is not
// empty. `before` is TimelineIds of the project before the edit.
std::string ResultJson(const std::vector<Ulid>& before, const Project& after);

// Whether the edit asks for a timeline to be shown: set_active_timeline, a
// choice between variants made with `activate`, and a timeline cloned or
// assembled with `make_active`. Nothing else moves the window: in the
// window the project's own active timeline is the one it was opened on,
// not the one the person chose, so an edit that only changes it (removing
// that timeline, which hands the role to another) must not take the person
// away from what they watch.
bool AsksToShowActiveTimeline(const ProjectOperation& operation);

// The timeline a window shows after the edit: `shown`, the one it showed,
// unless the edit asked for the project's active timeline (`asked`) or
// removed `shown`; then the project's active timeline.
Ulid TimelineToShow(const Ulid& shown, const Project& after, bool asked);

}  // namespace project_edit_answer
