#pragma once

// PRD25, ST3 -- the journal consumes events, not a socket endpoint. The
// endpoint constructs these values and keeps its Event alias for callers.

#include "ToolActivity.h"

#include <cstdint>
#include <string>
#include <vector>

struct McpDeltaSummary {
    // Created: new clips. Changed: clips that existed and changed in any
    // field, the created ones excluded. Shifted: the clips the delta's
    // `shifted` rules move, summed over its rules.
    int64_t created = 0;
    int64_t changed = 0;
    int64_t removed = 0;
    int64_t shifted = 0;
    std::vector<std::string> created_clip_ids;
    std::vector<std::string> changed_clip_ids;
    std::vector<std::string> removed_clip_ids;
};

struct AgentEvent {
    enum class Kind { Connected, Disconnected, ToolCall };
    Kind kind = Kind::ToolCall;
    std::string tool;
    bool ok = true;

    // PRD25 -- docs/roadmap/DIALOGUE-2026-10.md (D3). What the window's
    // journal writes a line from (AgentJournal.h). All of it is read
    // from the call and from its answer as the client gets it: no tool
    // reports any of it for the journal.
    //
    // The connection the event came on, one per agent session: the same
    // number on its Connected, on each of its calls and on its
    // Disconnected. Numbered from 1.
    uint64_t connection = 0;

    // The rest describes a ToolCall: one per `tools/call`, a batch's
    // included.
    McpToolClass tool_class = McpToolClass::Unclassified;
    // The refusal's name (`error`), when the call was refused.
    std::string error;
    // The timeline the call named (`timeline_id`), or else the one its
    // answer names: a plan's, an intervention's, a timeline created.
    // Empty: the call acted on the timeline the window shows.
    std::string timeline_id;
    // The timeline the window showed when the call came in, before an
    // edit of another timeline switched the window to it (PRD17); read
    // through the backend for a call that can change something
    // (McpBackend::ReadEditorView). Empty when the backend has no window.
    std::string shown_timeline_id;
    // The answer's `label`, or else the call's: an intervention's, a
    // plan's.
    std::string label;
    // The token begin_intervention answered, or the one
    // end_intervention was given.
    std::string intervention;
    // The plan prepare_edit_plan answered, or the one apply_edit_plan
    // was given.
    std::string plan_id;
    // The project's revision the answer carries (McpSession.h), and the
    // one the endpoint's previous answer carried: equal, the call left
    // the project as it was -- unless the person edited in between,
    // which the endpoint does not see. Empty when not known. OR2 -- a
    // durable run step uses its receipt's own before/after instead:
    // session metadata may already include an intervening human edit.
    std::string revision;
    std::string previous_revision;
    // An idempotency key's replay: nothing was applied again.
    bool replayed = false;
    // Answered with a task_id: the call started a background task.
    bool background = false;
    // The answer carries a delta, and what it counts.
    bool has_delta = false;
    McpDeltaSummary delta;
    // apply_edit_plan's short answer: the delta is the one
    // prepare_edit_plan answered for the same plan.
    bool delta_as_prepared = false;
};
