#include "ProjectEditAnswer.h"

#include "CanonicalHash.h"
#include "Json.h"

#include <algorithm>
#include <variant>

namespace project_edit_answer {

std::vector<Ulid> TimelineIds(const Project& project) {
    std::vector<Ulid> ids;
    ids.reserve(project.timelines.size());
    for (const DocumentSequence& timeline : project.timelines)
        ids.push_back(timeline.id);
    return ids;
}

std::string ResultJson(const std::vector<Ulid>& before, const Project& after) {
    // ITW7 -- diffed, like DocumentDelta, rather than reported by each
    // operation.
    mcp_json::Value created = mcp_json::Value::MakeArray();
    mcp_json::Value removed = mcp_json::Value::MakeArray();
    for (const DocumentSequence& timeline : after.timelines) {
        if (std::find(before.begin(), before.end(), timeline.id) ==
            before.end())
            created.Push(mcp_json::Value::MakeString(timeline.id));
    }
    for (const Ulid& id : before) {
        if (after.FindTimeline(id) == nullptr)
            removed.Push(mcp_json::Value::MakeString(id));
    }
    std::string output = "{\"ok\":true,\"project_hash\":\"" +
                         CanonicalHash(after.SaveToString()) + '"';
    if (!created.AsArray().empty())
        output += ",\"created_timeline_ids\":" + created.Dump();
    if (!removed.AsArray().empty())
        output += ",\"removed_timeline_ids\":" + removed.Dump();
    output += "}";
    return output;
}

bool AsksToShowActiveTimeline(const ProjectOperation& operation) {
    if (std::holds_alternative<SetActiveProjectTimelineOperation>(operation))
        return true;
    if (const auto* choice =
            std::get_if<ChooseProjectTimelineOperation>(&operation))
        return choice->make_active;
    if (const auto* clone =
            std::get_if<CloneProjectTimelineOperation>(&operation))
        return clone->make_active;
    if (const auto* assembled =
            std::get_if<CreateProjectTimelineFromSegmentsOperation>(&operation))
        return assembled->make_active;
    return false;
}

Ulid TimelineToShow(const Ulid& shown, const Project& after, bool asked) {
    if (asked || shown.empty() || after.FindTimeline(shown) == nullptr)
        return after.active_timeline_id;
    return shown;
}

}  // namespace project_edit_answer
