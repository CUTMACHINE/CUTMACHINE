#!/usr/bin/env python3
"""H9 -- the slim engine, tested as a whole.

The slim engine (headless/CMakeLists.txt, CUTMACHINE_SLIM) cannot run the
portable suites: they read media, and its FFmpeg and whisper.cpp functions
answer a failure. This test runs what it is for instead: its command line,
the tools it lists, and an MCP session over stdio on a project it creates --
an edit, its undo, a tool outside its profile refused, and a motion card
posed on the timeline that a second server reads back. TX7 -- and draws:
the card's frame, in the fonts the executable carries, with no fonts folder
beside it.

    slim_engine_test.py <cutmachine> [--static]

--static also checks that the executable needs no shared library (Linux).
"""
import base64
import json
import os
import shutil
import subprocess
import sys
import tempfile

failures = []


def check(condition, message):
    if not condition:
        failures.append(message)
        print("FAIL: " + message)


def run(binary, *arguments):
    completed = subprocess.run([binary, *arguments], capture_output=True,
                               text=True, timeout=60)
    return completed.returncode, completed.stdout


class Session:
    """An MCP client over the server's stdio: one JSON message a line."""

    def __init__(self, binary, home):
        environment = dict(os.environ, HOME=home)
        # TX7 -- the fonts it carries, not a folder chosen for it.
        environment.pop("CUTMACHINE_FONTS", None)
        self.process = subprocess.Popen(
            [binary, "--mcp-serve", "--stdio"], stdin=subprocess.PIPE,
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True,
            env=environment)
        self.next_id = 0

    def request(self, method, params=None):
        self.next_id += 1
        message = {"jsonrpc": "2.0", "id": self.next_id, "method": method}
        if params is not None:
            message["params"] = params
        self.process.stdin.write(json.dumps(message) + "\n")
        self.process.stdin.flush()
        while True:
            line = self.process.stdout.readline()
            if not line:
                raise RuntimeError("the server closed its output on " + method)
            answer = json.loads(line)
            if answer.get("id") == self.next_id:
                return answer

    def notify(self, method):
        self.process.stdin.write(
            json.dumps({"jsonrpc": "2.0", "method": method}) + "\n")
        self.process.stdin.flush()

    def call(self, tool, arguments):
        answer = self.request("tools/call",
                              {"name": tool, "arguments": arguments})
        result = answer.get("result", {})
        text = "".join(part.get("text", "")
                       for part in result.get("content", []))
        return answer, bool(result.get("isError")), text

    def close(self):
        self.process.stdin.close()
        try:
            self.process.wait(timeout=20)
        except subprocess.TimeoutExpired:
            self.process.kill()


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    binary = sys.argv[1]
    static = "--static" in sys.argv[2:]

    status, output = run(binary, "--version")
    check(status == 0 and '"ok":true' in output.replace(" ", ""),
          "--version answers: " + output[:200])

    status, output = run(binary, "--help")
    check(status == 0 and "ingests and transcribes nothing" in output and
          "\nMotion:\n" in output and
          "Motion (refused by this executable):" not in output,
          "--help says what the slim engine lacks, and serves motion: " +
          output[:300])

    status, output = run(binary, "--tools")
    listed = []
    try:
        listed = [tool["name"] for tool in json.loads(output)["tools"]]
    except (ValueError, KeyError, TypeError):
        check(False, "--tools answers a catalog: " + output[:200])
    check(status == 0 and 100 < len(listed) < 200,
          "--tools lists the slim profile, not the catalog: %d" % len(listed))
    for served in ("describe", "remove_words", "create_interview_short",
                   "tighten_pauses", "import_srt", "export_fcpxml", "undo",
                   "render_motion_frame", "generate_captions", "list_fonts"):
        check(served in listed, "the slim engine serves " + served)
    # What reads media, encodes a film or drives a program.
    for refused in ("ingest_media", "transcribe_media", "align_words",
                    "analyze_speech_onset", "inspect_cut", "read_frame",
                    "review_cuts", "check_timeline", "export_timeline",
                    "render_motion_video", "check_caption_legibility",
                    "send_to_resolve", "after_set_text"):
        check(refused not in listed, "the slim engine does not list " + refused)

    if static and sys.platform.startswith("linux"):
        completed = subprocess.run(["ldd", binary], capture_output=True,
                                   text=True)
        said = completed.stdout + completed.stderr
        check("not a dynamic executable" in said or "statically linked" in said,
              "the executable needs no shared library: " + said.strip()[:300])

    with tempfile.TemporaryDirectory() as directory:
        session = Session(binary, directory)
        try:
            answer = session.request("initialize", {
                "protocolVersion": "2025-06-18", "capabilities": {},
                "clientInfo": {"name": "slim-engine-test", "version": "1"}})
            check("result" in answer,
                  "the server initializes: " + str(answer)[:200])
            session.notify("notifications/initialized")

            answer = session.request("tools/list")
            served = [tool["name"]
                      for tool in answer.get("result", {}).get("tools", [])]
            check(sorted(served) == sorted(listed),
                  "the server serves what --tools lists: %d and %d"
                  % (len(served), len(listed)))

            project = os.path.join(directory, "Test.cutmachine-project")
            _, error, text = session.call(
                "create_project", {"path": project, "name": "Test"})
            check(not error, "create_project: " + text[:300])
            video_tracks = []
            try:
                video_tracks = [track["id"]
                                for track in json.loads(text)["tracks"]
                                if track["kind"] == "video"]
            except (ValueError, KeyError, TypeError):
                pass
            check(len(video_tracks) == 1,
                  "the project has a video track: " + text[:300])

            _, error, text = session.call(
                "add_timeline", {"name": "Short", "width": 1080,
                                 "height": 1920,
                                 "frame_rate": {"num": 25, "den": 1}})
            check(not error, "add_timeline: " + text[:300])
            _, error, text = session.call("list_timelines", {})
            check(not error and "Short" in text,
                  "list_timelines shows the new one: " + text[:300])

            # An edit of the active timeline, and its undo.
            def caption_tracks():
                _, failed, said = session.call(
                    "describe", {"only": ["timeline"], "kinds": ["caption"]})
                check(not failed, "describe: " + said[:300])
                return said.count('"kind":"caption"')

            before = caption_tracks()
            _, error, text = session.call("add_track", {"kind": "caption"})
            check(not error, "add_track: " + text[:300])
            check(caption_tracks() == before + 1,
                  "describe shows the caption track added")
            _, error, text = session.call("undo", {})
            check(not error, "undo: " + text[:300])
            check(caption_tracks() == before,
                  "undo took the caption track back")

            # A motion card, written without its renderer: the composition
            # and a clip with its own props, kept in the package.
            _, error, text = session.call(
                "add_motion_template", {"template": "carton", "name": "Card"})
            check(not error, "add_motion_template: " + text[:300])
            composition = ""
            try:
                composition = json.loads(text)["composition_id"]
            except (ValueError, KeyError, TypeError):
                pass
            if video_tracks and composition:
                _, error, text = session.call("insert_motion_clip", {
                    "track_id": video_tracks[0],
                    "composition_id": composition,
                    "timeline_in": {"value": 0, "rate": 25},
                    "props": {"titre": "Slim"}})
                check(not error, "insert_motion_clip: " + text[:300])

            answer, error, text = session.call(
                "inspect_cut", {"clip_id": "A1"})
            check(error or "error" in answer,
                  "inspect_cut is refused: " + str(answer)[:300])
            check("slim" in json.dumps(answer),
                  "the refusal names the slim profile: " + str(answer)[:300])
        finally:
            session.close()

        # Another server, as a session that receives the package would
        # start one: the card is there, with its props.
        session = Session(binary, directory)
        try:
            session.request("initialize", {
                "protocolVersion": "2025-06-18", "capabilities": {},
                "clientInfo": {"name": "slim-engine-test", "version": "1"}})
            session.notify("notifications/initialized")
            _, error, text = session.call("open_project", {"path": project})
            check(not error, "open_project: " + text[:300])
            _, error, text = session.call("list_motion_compositions", {})
            check(not error and '"name":"Card"' in text.replace(" ", ""),
                  "the composition is kept: " + text[:300])
            _, error, text = session.call(
                "describe", {"only": ["timeline"], "kinds": ["video"]})
            said = text.replace(" ", "")
            check(not error and '"composition_id"' in said and
                  '"motion_props":{"titre":"Slim"}' in said,
                  "the motion clip is kept with its props: " + text[:400])

            # TX7 -- drawn here, in Inter, which the executable carries:
            # the frame comes back as a PNG with its text's geometry.
            composition = ""
            try:
                composition = json.loads(
                    session.call("list_motion_compositions", {})[2]
                )["compositions"][0]["id"]
            except (ValueError, KeyError, IndexError, TypeError):
                pass
            answer, error, text = session.call(
                "render_motion_frame",
                {"composition_id": composition, "frame": 40})
            pictures = [part.get("data", "") for part in
                        answer.get("result", {}).get("content", [])
                        if part.get("type") == "image"]
            png = base64.b64decode(pictures[0]) if pictures else b""
            check(not error and png.startswith(b"\x89PNG\r\n\x1a\n") and
                  len(png) > 2000 and '"lines"' in text.replace(" ", ""),
                  "a frame of the card is drawn, its text laid out: " +
                  text[:300])
            _, error, text = session.call("list_fonts", {"query": "inter"})
            check(not error and '"Inter"' in text,
                  "the fonts it carries are listed: " + text[:300])
        finally:
            session.close()

        # A video is encoded by an ffmpeg program, which the engine runs
        # where the machine has one; without it, nothing is written.
        if shutil.which("ffmpeg") is None:
            movie = os.path.join(directory, "card.mp4")
            status, output = run(binary, "--render-motion-video", project,
                                 movie, "--composition", composition or "x")
            check(status != 0 and not os.path.exists(movie),
                  "without an ffmpeg program, no video: " + output[:300])

    if failures:
        print("%d failure(s)" % len(failures))
        return 1
    print("slim engine: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
