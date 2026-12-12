// AX1, ITW7 -- docs/roadmap/AX-2026-09.md. What a project edit answers and
// which timeline a window relaying an agent shows after it
// (ProjectEditAnswer.h). On 2 December 2026 the window answered a clone made
// without `activate` with the id of the timeline it was cloned beside: the
// answer here names the clone, whatever is active, and the window keeps the
// timeline it shows unless the edit chose another.
//
// Portable: no AppKit, no FFmpeg, no network.

#include "EditLog.h"
#include "Json.h"
#include "Project.h"
#include "ProjectEditAnswer.h"

#include <iostream>
#include <string>
#include <vector>

#include "TestSupport.h"

namespace {

using mcp_json::Value;

std::vector<std::string> Ids(const Value& answer, const char* key) {
    std::vector<std::string> ids;
    const Value* list = answer.Find(key);
    if (list == nullptr || !list->IsArray()) return ids;
    for (const Value& id : list->AsArray()) ids.push_back(id.AsString());
    return ids;
}

bool Apply(Project& project, ProjectEditLog& log, ProjectOperation operation) {
    EditError error = EditError::None;
    std::string message;
    const bool applied =
        log.Apply(project, std::move(operation), error, message);
    Check(applied, "the project edit applies: " + message);
    return applied;
}

Value Parse(const std::string& json) {
    Value value;
    std::string error;
    Check(Value::Parse(json, value, error), "the answer is JSON: " + error);
    return value;
}

void TestCloneWithoutActivateNamesTheClone() {
    Project project("Answer");
    project.timelines.front().name = "9:16";
    const Ulid original = project.timelines.front().id;
    ProjectEditLog log;
    const std::vector<Ulid> before = project_edit_answer::TimelineIds(project);
    CloneProjectTimelineOperation clone;
    clone.source_timeline_id = original;
    clone.name = "1:1";
    Check(!project_edit_answer::AsksToShowActiveTimeline(clone),
          "a clone without activate asks nothing");
    if (!Apply(project, log, clone)) return;
    const Value answer =
        Parse(project_edit_answer::ResultJson(before, project));
    const std::vector<std::string> created =
        Ids(answer, "created_timeline_ids");
    Check(created.size() == 1 && created.front() != original &&
              project.FindTimeline(created.front()) != nullptr,
          "a clone made without activate is named in created_timeline_ids, "
          "not the timeline it was cloned beside");
    Check(answer.Find("removed_timeline_ids") == nullptr,
          "nothing removed, no removed_timeline_ids");
    Check(answer.Find("timeline_id") == nullptr,
          "the answer does not name the active timeline as created");
    Check(project.active_timeline_id == original,
          "the project's active timeline is still the original");
    Check(project_edit_answer::TimelineToShow(original, project, false) ==
              original,
          "the window keeps showing the original");
}

void TestCloneWithActivateShowsTheClone() {
    Project project("Answer");
    const Ulid original = project.timelines.front().id;
    ProjectEditLog log;
    const std::vector<Ulid> before = project_edit_answer::TimelineIds(project);
    CloneProjectTimelineOperation clone;
    clone.source_timeline_id = original;
    clone.name = "16:9";
    clone.make_active = true;
    const bool asked = project_edit_answer::AsksToShowActiveTimeline(clone);
    Check(asked, "a clone with activate asks for it to be shown");
    if (!Apply(project, log, clone)) return;
    const std::vector<std::string> created =
        Ids(Parse(project_edit_answer::ResultJson(before, project)),
            "created_timeline_ids");
    Check(created.size() == 1 && project.active_timeline_id == created.front(),
          "a clone made with activate is the project's active timeline");
    Check(project_edit_answer::TimelineToShow(original, project, asked) ==
              created.front(),
          "the window shows the clone the edit made active");
}

void TestWindowKeepsItsTimelineOnAnUnrelatedEdit() {
    // The window shows a timeline that is not the project's active one (the
    // person chose it there): renaming a third must not take it away.
    Project project("Answer");
    const Ulid first = project.timelines.front().id;
    ProjectEditLog log;
    for (const char* name : {"second", "third"}) {
        CloneProjectTimelineOperation clone;
        clone.source_timeline_id = first;
        clone.name = name;
        if (!Apply(project, log, clone)) return;
    }
    const Ulid second = project.timelines[1].id;
    const Ulid third = project.timelines[2].id;
    const std::vector<Ulid> before = project_edit_answer::TimelineIds(project);
    RenameProjectItemOperation rename;
    rename.item_id = third;
    rename.name = "third, renamed";
    if (!Apply(project, log, rename)) return;
    Check(project_edit_answer::TimelineToShow(
              second, project,
              project_edit_answer::AsksToShowActiveTimeline(rename)) == second,
          "a rename of another timeline leaves the window on the one it "
          "shows");
    const Value answer =
        Parse(project_edit_answer::ResultJson(before, project));
    Check(answer.Find("created_timeline_ids") == nullptr &&
              answer.Find("removed_timeline_ids") == nullptr &&
              answer.Find("project_hash") != nullptr,
          "a rename creates and removes nothing: its hash alone");
}

void TestRemovingTheOpenedTimelineKeepsTheWindow() {
    // Opened on `first`, the person watches `second`: in the window the
    // project's active timeline stays `first`. Removing `first` hands the
    // role to another timeline, which must not take the person away.
    Project project("Answer");
    const Ulid first = project.timelines.front().id;
    ProjectEditLog log;
    for (const char* name : {"second", "third"}) {
        CloneProjectTimelineOperation clone;
        clone.source_timeline_id = first;
        clone.name = name;
        if (!Apply(project, log, clone)) return;
    }
    const Ulid second = project.timelines[1].id;
    RemoveProjectTimelineOperation remove;
    remove.timeline_id = first;
    const bool asked = project_edit_answer::AsksToShowActiveTimeline(remove);
    if (!Apply(project, log, remove)) return;
    Check(project.active_timeline_id != first,
          "the project's active timeline moved to another");
    Check(project_edit_answer::TimelineToShow(second, project, asked) == second,
          "the window stays on the timeline the person watches");
}

void TestSetActiveShowsEvenWhenAlreadyActive() {
    Project project("Answer");
    const Ulid first = project.timelines.front().id;
    ProjectEditLog log;
    CloneProjectTimelineOperation clone;
    clone.source_timeline_id = first;
    clone.name = "other";
    if (!Apply(project, log, clone)) return;
    const Ulid other = project.timelines[1].id;
    // The project's active timeline is `first` already; the window shows
    // `other`. set_active_timeline on `first` must still bring it.
    const ProjectOperation show = SetActiveProjectTimelineOperation{first, {}};
    const bool asked = project_edit_answer::AsksToShowActiveTimeline(show);
    Check(asked, "set_active_timeline asks for its timeline to be shown");
    EditError error = EditError::None;
    std::string message;
    log.Apply(project, show, error, message);
    Check(project.active_timeline_id == first,
          "set_active_timeline leaves `first` the project's active timeline");
    Check(project_edit_answer::TimelineToShow(other, project, asked) == first,
          "asked, the window shows the project's active timeline");
}

void TestRemovingTheShownTimelineFallsBackToTheActive() {
    Project project("Answer");
    const Ulid first = project.timelines.front().id;
    ProjectEditLog log;
    CloneProjectTimelineOperation clone;
    clone.source_timeline_id = first;
    clone.name = "doomed";
    if (!Apply(project, log, clone)) return;
    const Ulid doomed = project.timelines[1].id;
    const std::vector<Ulid> before = project_edit_answer::TimelineIds(project);
    RemoveProjectTimelineOperation remove;
    remove.timeline_id = doomed;
    if (!Apply(project, log, remove)) return;
    const std::vector<std::string> removed =
        Ids(Parse(project_edit_answer::ResultJson(before, project)),
            "removed_timeline_ids");
    Check(removed.size() == 1 && removed.front() == doomed,
          "the removed timeline is named in removed_timeline_ids");
    Check(project_edit_answer::TimelineToShow(doomed, project, false) ==
              project.active_timeline_id,
          "the window that showed it falls back on the active timeline");
}

}  // namespace

int main() {
    TestCloneWithoutActivateNamesTheClone();
    TestCloneWithActivateShowsTheClone();
    TestWindowKeepsItsTimelineOnAnUnrelatedEdit();
    TestRemovingTheOpenedTimelineKeepsTheWindow();
    TestSetActiveShowsEvenWhenAlreadyActive();
    TestRemovingTheShownTimelineFallsBackToTheActive();
    if (failures == 0) std::cout << "project edit answer tests passed\n";
    return failures == 0 ? 0 : 1;
}
