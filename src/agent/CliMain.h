#pragma once

// HEADLESS-2026-10 H1 -- the command line
// of every cutmachine executable, read in one place.
//
// main.mm read the commands, then opened the editor when none matched. The
// build without a window (HeadlessMain.cc) began as a copy of that reading,
// and the copy differed from it the day it was written: no --token for an
// HTTP server, no relay to the window that holds the project, a codec no
// encoder takes accepted, an option given twice taken. Both executables now
// hand their command line here and supply only what is theirs (CliHost):
// a command added to the table (CliCommands.h) is dispatched by both.
//
// Portable: nothing here reaches AppKit, Core Text or Vision.

#include <functional>
#include <optional>
#include <string>
#include <vector>

// What an executable supplies that the engine's portable code cannot. An
// empty member is a capability the executable does not have.
struct CliHost {
    // Called before the first command that may draw or look at a picture
    // (MotionFrameRenderer.h, CaptionRenderer.h, FaceFinder.h): the motion
    // and caption renderers in every executable (TX7), Vision in the macOS
    // one. Empty: the tools that need one find none installed and refuse by
    // name.
    std::function<void()> install_renderers;
    // The local preference for strict timeline mode (UiPreferences.h,
    // requiresExplicitTimelineForAgentEdits), read by --call-tool,
    // --prepare-edit-plan, --apply-edit-plan and --mcp-serve. Empty: off;
    // `--mcp-serve --require-timeline` and open_project's require_timeline
    // still turn it on.
    std::function<bool()> require_explicit_timeline;
    // The motion commands (CliSection::kMotion, MotionCli.h). Empty: each
    // is refused as UnsupportedOperation.
    std::function<int(const std::string& command,
                      const std::vector<std::string>& arguments,
                      std::string& output)>
        motion_command;
    // H9 -- false in the slim engine, which links neither FFmpeg's
    // libraries nor whisper.cpp: --help says it ingests and transcribes
    // nothing. The commands themselves fail on their own.
    bool reads_media = true;
    // HEADLESS-2026-10 H9 -- the tool profile (McpToolProfiles.h) that
    // --mcp-serve serves and --tools lists when no --profile is given: the
    // slim engine's own, which can run nothing else. Empty: the whole
    // catalog.
    std::string default_profile;
};

// Runs the command `argv` names, writes its answer to stdout and returns its
// exit status. Returns nothing when the command line names no command --
// nothing at all, or one project path: the editor opens its window on it,
// and an executable without a window refuses. argv[2] may be rewritten (a
// package folder stands for its project file) and a --token value is
// overwritten where it sits (PRD13).
std::optional<int> RunCliCommand(int argc, char* argv[], const CliHost& host);
