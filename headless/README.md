# The engine without a window (Linux)

The engine, its command line and its MCP server, built without AppKit,
Metal or any Apple framework, for a machine with no window: a Linux
container, a CI runner, an agent session in the cloud.

This is not a second build kept by hand. The `CMakeLists.txt` here reads
from the root one:

- the sources of `cutmachine_model` (the `add_library(cutmachine_model
  ...)` block);
- the URL, the SHA-256 and the `SOURCE_SUBDIR` of whisper.cpp,
  OpenColorIO, Yoga, zstd, HarfBuzz, libunibreak, Strudel and Fraction.js,
  given to `FetchContent_Declare` as they are there (zstd through the same
  recipe, `cmake/CutmachineZstd.cmake`: the decoder reads Resolve grades,
  the single-threaded encoder writes the project archive; Strudel and
  Fraction.js are fetched for the sound tools, not compiled);
- the test suites (`portable_tests.py`), C++ executables as well as Python
  or CMake scripts, declared by hand or through `cutmachine_add_test`
  (`cmake/CutmachineAddTest.cmake`).

One file is replaced:

- `src/app/main.mm` (AppKit) becomes `src/agent/HeadlessMain.cc`. It hands
  the command line to `RunCliCommand` (`src/agent/CliMain.h`): every
  command exists here, read the same way.

`CommonCrypto` (SHA-256) is provided by OpenSSL, through a header that is
only on this build's include path (`compat/`).

## Building

System dependencies (Ubuntu 24.04): `cmake`, `ninja-build`, `clang`,
`pkg-config`, `ffmpeg` and its development libraries (`libavformat-dev`,
`libavcodec-dev`, `libavutil-dev`, `libswresample-dev`, `libswscale-dev`),
`libsqlite3-dev`, `libssl-dev`, what OpenColorIO takes from the system
(`libyaml-cpp-dev`, `libexpat1-dev`, `libimath-dev`, `libpystring-dev`,
`zlib1g-dev`), Python 3 and git.

The first configuration needs the network: CMake downloads the eight
dependencies and checks their SHA-256.
`-DFETCHCONTENT_SOURCE_DIR_<NAME>=<folder>` (`WHISPERCPP`, `OPENCOLORIO`,
`YOGA`, `ZSTD`, `HARFBUZZ`, `LIBUNIBREAK`, `STRUDEL`, `FRACTIONJS`)
replaces a download with a local copy, whose checksum is then not checked.
Where a network policy refuses GitHub's `.tar.gz` archives, as some cloud
agent sessions do, each dependency can be fetched with git at its pinned
commit and passed that way: the build compiles, but nothing then proves
the copies are the archives byte for byte.

The project archive asks the system's SQLite for `VACUUM INTO`,
`RETURNING`, `json_each` inside a trigger and functions declared
`SQLITE_INNOCUOUS`: version 3.45, Ubuntu 24.04's, has them.

```sh
cmake -S headless -B build-headless -G Ninja \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DBUILD_TESTING=ON -DHEADLESS_ALL_SUITES=ON
cmake --build build-headless
ctest --test-dir build-headless --output-on-failure
```

The suites the main build labels `portable` carry the same label here
(`ctest -L portable`). `-DHEADLESS_ALL_SUITES=ON` also declares every other
suite that does without Apple code, under the `engine` label. This is what
the `headless-linux` job of `.github/workflows/ctest.yml` does.

### In Docker, from a Mac

```sh
docker run -d --init --name cm-headless ubuntu:24.04 sleep infinity
# install the packages above in the container, then copy the tree into it:
git ls-files -co --exclude-standard | grep -v '^build' \
  | COPYFILE_DISABLE=1 tar --no-mac-metadata -cf - -T - \
  | docker exec -i cm-headless sh -c 'mkdir -p /src && tar -xf - -C /src'
```

Three traps:

- **`--init`**: without an init process, an orphaned server stays a
  zombie, its project lock looks held by a live process, and
  `cutmachine_acp_agent_tests` fails;
- **macOS metadata**: without `COPYFILE_DISABLE=1` and
  `--no-mac-metadata`, `tar` adds a `._*` file beside every file; the
  architecture guard then reads a binary `._*.cc`, and the motion template
  catalogue takes a `._bandeau.json` for a template;
- **`__muloti4`**: on an Apple Silicon Mac the container is arm64, where
  clang hands the checked 128-bit multiplication of `ClipSpeed.cc` to
  compiler-rt, which the linker does not take by default. Install
  `libclang-rt-18-dev` and configure with
  `-DCMAKE_EXE_LINKER_FLAGS="--rtlib=compiler-rt --unwindlib=libgcc"`. On
  x86-64, the architecture of GitHub's runner, clang computes it inline.

`git init` and a commit in the copy give `--version` a commit to name.

## The slim engine

A single-file executable, without FFmpeg or whisper.cpp, that a cloud
session runs without installing anything: it edits a project prepared by
the full build and never reads a picture or a sound.

```sh
cmake -S headless -B build-slim -G Ninja \
  -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
  -DCMAKE_BUILD_TYPE=Release -DCUTMACHINE_SLIM=ON -DBUILD_TESTING=ON
cmake --build build-slim --target cutmachine
ctest --test-dir build-slim -L slim --output-on-failure
```

FFmpeg's headers are still needed (the `-dev` packages above), not its
libraries: `slim/NullFfmpeg.c` and `slim/NullWhisper.cc` replace them with
functions that fail and say why. OpenColorIO is built with its own
dependencies, so the packages it takes from the system are no longer used.
On Linux, linking is static (`-DCUTMACHINE_STATIC=OFF` turns it off); the
CI's `slim-linux` job uploads the binary as an artifact
(`cutmachine-slim-linux-x86_64`).

The slim engine serves the `slim` profile by default: the tools that read
only the project package (timelines, cuts on words, caption text, clip
settings, stored analyses, interchange formats, motion compositions). It
measures and draws text itself: `render_motion_frame`,
`check_motion_safe_area`, `humanize_motion_composition`, `list_fonts`,
`generate_captions` and `translate_captions` are among them. Inter is
inside the binary, so it draws with no font folder beside it. A picture or
a video placed in a composition is read by FFmpeg, which it does not have:
refused by name. The project arrives transcribed, aligned and with its
speech onsets analysed (`analyze_speech_onset`), without its media or its
`*.lock` folder.

## What does not exist here

- **Faces** (Vision). The tools that need them refuse by name
  (`UnsupportedOperation`). The `cli`, `mcp`, `export`,
  `caption_generation` suites and the others that still link
  `cutmachine_vision` are not declared here. Captions and motion are drawn
  by the engine, as on the Mac: their suites (`motion_render`,
  `motion_media`, `caption_render`) run here.
- **The hardware encoder** (VideoToolbox): export goes through
  `--software` (libx264, libx265). Without `--software`, it is refused
  before FFmpeg starts (`FfmpegCapabilityMissing`). Motion video rendering
  (`--render-motion-video`, `render_motion_video`) has no such option: on
  Linux it encodes with libx264 by itself.
- **Paid generation** (fal.ai): no HTTPS transport either.
  `propose_generation` answers (`ready.transport: false`), `generate_media`
  refuses by name, without spending anything.
- **Local preferences**: the strict timeline mode is turned on only by
  `--mcp-serve --require-timeline` or by `open_project`'s
  `require_timeline`.

User data goes under `~/.local/share/cutmachine` (project archive, motion
library) and the log under `~/.local/state/cutmachine`
(`src/engine/UserDirectories.h`).
