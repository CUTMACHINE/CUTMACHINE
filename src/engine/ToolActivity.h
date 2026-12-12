#pragma once

// PRD15, ST3 -- the effect of a tool is shared data: the catalog and the
// journal read it without depending on each other's transport.

enum class McpToolClass {
    Unclassified,
    // Changes no project, no file and no cache.
    Read,
    // Changes only what this server holds for its session: a plan, a task,
    // the project it has open. Nothing on disk but a session lock.
    Session,
    // Leaves the edit alone and writes a cache beside the project
    // (transcripts, envelopes, picture quality, beats).
    Analysis,
    // An operation of the timeline's journal: the `undo` tool takes it back.
    JournaledEdit,
    // An operation of the project's journal (timelines added, removed,
    // renamed, activated). Reversible by `--undo-project-op` and in the app;
    // the `undo` tool, which walks the timeline's journal, does not reach it.
    ProjectEdit,
    // Writes a file at a path the caller names, and may replace one.
    FileWrite,
    // Changes the project or the disk outside any journal: nothing undoes it.
    Unjournaled,
    // Reads another program or a server, and changes nothing there.
    ExternalRead,
    // Acts on another program or a server.
    External,
};

inline bool McpToolClassActs(McpToolClass toolClass) {
    switch (toolClass) {
        case McpToolClass::Analysis:
        case McpToolClass::JournaledEdit:
        case McpToolClass::ProjectEdit:
        case McpToolClass::FileWrite:
        case McpToolClass::Unjournaled:
        case McpToolClass::External:
            return true;
        case McpToolClass::Unclassified:
        case McpToolClass::Read:
        case McpToolClass::Session:
        case McpToolClass::ExternalRead:
            return false;
    }
    return false;
}
