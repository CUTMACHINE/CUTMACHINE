// HEADLESS-2026-10 -- the engine's
// command line and MCP server without AppKit, for a host that has no
// window: a Linux container, a CI runner, an agent's sandbox.
//
// H1 -- the commands are read by RunCliCommand (CliMain.h), the reading
// main.mm hands its command line to as well: this file began as a copy of
// it, and the copy had drifted by the day it was written. What main.mm
// supplies on top (CliHost) mostly does not exist here: no Vision, so the
// tools that find faces refuse by name (FaceFinder.h); no local
// preferences, so strict timeline mode is the one --mcp-serve
// --require-timeline or open_project's require_timeline asks for.
//
// TEXTE-2026-12 TX7 -- but motion and captions are drawn here as on the Mac,
// by the engine's own renderer (MotionRender.h, CaptionRender.h): the motion
// commands, render_motion_frame, render_motion_video and the captions of an
// export answer. The slim engine reads no media, so it renders no video.
#include "CliMain.h"
#include "CommandEnvelope.h"
#include "MotionCli.h"

#include <cstdio>
#include <optional>
#include <string>

int main(int argc, char* argv[]) {
    CliHost host;
    host.install_renderers = [] { InstallMotionFrameRenderer(); };
    host.motion_command = &MotionCommand;
#if defined(CUTMACHINE_SLIM) && CUTMACHINE_SLIM
    // H9 -- the slim engine (headless/CMakeLists.txt) links neither FFmpeg's
    // libraries nor whisper.cpp: it serves the tools that read nothing but
    // the project package unless --profile asks for another.
    host.default_profile = "slim";
    host.reads_media = false;
#endif
    if (const std::optional<int> status = RunCliCommand(argc, argv, host)) {
        return *status;
    }
    // No command: the editor would open its window, on the project named if
    // one was.
    std::string output;
    const int status = FailCliCommand(
        "ValidationFailed",
        std::string(argc < 2 ? "this build has no window"
                             : "this build has no window to open '" +
                                   std::string(argv[1]) + "' in") +
            ": give a command (cutmachine --help lists them)",
        output, 2);
    std::fwrite(output.data(), 1, output.size(), stdout);
    return status;
}
