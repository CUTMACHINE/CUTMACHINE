# Architecture

`src/` holds seven modules, one directory each, read off
the include graph rather than the file names: a file belongs where what it
includes, and what includes it, put it. `tests/architecture_tests.py` holds
the rule below. A header is included by its bare name (`#include
"Document.h"`); each module sees its own header directory and those below
it. File names remain unique across `src/`.

| Module | What it holds |
|---|---|
| `engine` | The document and its algebra: exact time, identifiers, the `Document`, its operations and journal, the project, its formats and storage, and the document-side data of clips and motion compositions. |
| `media` | What reads, measures and writes media, mostly through FFmpeg: decoding helpers, audio DSP, export and its verification, transcription and speech, picture and colour analysis, captions, interchange formats (EDL, Resolve, OTIO, FCPXML). |
| `motion` | Motion graphics above export: the template library, the After Effects bridge, placement, safe areas, humanizing. |
| `ui` | The interface's policy in portable C++, tested without AppKit: the theme, the panels' layout, the timeline's drawn and clickable geometry, the inspector's models, playback's read-ahead plan. |
| `agent` | The surfaces that drive the engine: the command line, the MCP server and its tools, the ACP client, the chat session, the optional production connector. |
| `platform` | The Apple side of the seams the model declares: Vision, `NSURLSession` and the Keychain, JavaScriptCore. Motion and captions left it for the model with TEXTE-2026-12 TX7. |
| `app` | The macOS window: AppKit, Metal, playback and its decoders, `AppDelegate` and its categories, the window test's seam. |

## The rule

A file includes only headers of its own module or of a module before it in
this order:

    engine < media < motion < ui < agent < platform < app

No file of `engine`, `media`, `motion`, `ui` or `agent` includes an Apple
framework. `CommonCrypto` is the one exception: the build without a window
answers it with OpenSSL (`headless/compat/`).

The guard allows no includes against this order. Shared charter data and
its read-only colour/font policy live in `engine/MotionKit.h`; marker
values in `engine/MarkerStyle.h`; the journal's input data in
`ui/AgentEvent.h`. The EDL command wrappers live in `agent/EdlCommands.cc`.
Storage exposes a commit observer and setup exposes an optional connection
probe: the integration installs them at startup, so neither lower module
includes the integration's implementation.

## Compilation boundaries

`cmake/CutmachineModelModules.cmake` partitions the single model source
inventory into object libraries, one per module. Each compiles with only
its own header directory and those below it, plus vendor headers. An
include of a higher module therefore fails compilation as well as the
architecture guard. Both the macOS and headless builds use this function;
`headless/` still reads its sources from the main build's inventory.

`cutmachine_model` collects these objects into the compatibility archive
that existing executables and tests link. Vision's face finder remains in
`cutmachine_vision` (motion and captions joined the model with TEXTE-2026-12
TX7), and the window in `cutmachine_app_objects`.
This separates compilation; it does not claim independently linkable
static libraries or a build-time improvement.

Two placements follow what compiles a file rather than what it is about:
`DecodeWorker`, `FrameCache`, `AudioDecode` and `PerformanceMetrics` are
portable C++, but `DecodeWorker.h` includes `MediaSource.h` (Objective-C++),
so playback stays in `app`; `ReadAhead.cc` lives with its header in `ui`
while the app's library compiles it.
