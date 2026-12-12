#include "EditLog.h"
#include "Ingest.h"
#include "MediaTaskManager.h"
#include "Proxy.h"
#include "TestSupport.h"
#include "Ulid.h"

#include <cstdlib>
#include <filesystem>
#include <iostream>

namespace {

std::string Quote(const std::filesystem::path& path) {
    std::string result = "'";
    for (char character : path.string())
        result += character == '\'' ? "'\\''" : std::string(1, character);
    return result + "'";
}

}  // namespace

int main() {
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / (GenerateUlid() + "-proxy");
    const std::filesystem::path source = root / "source.mp4";
    const std::filesystem::path proxy =
        MediaProxyPath(root, "01K00000000000000000000001");
    std::filesystem::create_directories(root);
    const std::string generate =
        Quote(FFMPEG_EXECUTABLE) +
        " -hide_banner -loglevel error -f lavfi -i "
        "'testsrc2=size=320x180:rate=25:duration=0.4' -f lavfi -i "
        "'sine=frequency=440:sample_rate=48000:duration=0.4' "
        "-c:v libx264 -pix_fmt yuv420p -c:a aac -shortest -y " +
        Quote(source);
    if (std::system(generate.c_str()) != 0) {
        std::cerr << "FAIL: unable to generate proxy fixture\n";
        return 1;
    }

    // #338 -- a completed cache must not steal undo or erase redo, including
    // while an agent intervention is open.
    Document document;
    const std::string before = document.SaveToString();
    EditLog log;
    EditError editError = EditError::None;
    std::string message;
    AddBinOperation add;
    add = {"01K00000000000000000000002", "Rushes", ""};
    Check(log.Apply(document, add, editError, message), "add a bin");
    const std::string edited = document.SaveToString();
    Check(log.Undo(document, editError, message),
          "undo before proxy completes");
    const auto applied = log.AppliedCount();
    Check(!MediaProxyAvailable(root, "01K00000000000000000000001"),
          "missing cache is unavailable");
    const auto intervention = MarkIntervention(document.sequence.id, log);
    MediaTaskManager manager;
    ProxySettings settings;
    settings.max_width = 160;
    settings.ffmpeg_path = FFMPEG_EXECUTABLE;
    manager.Enqueue(MediaTaskKind::Proxy, "proxy fixture",
                    [&](MediaTaskContext& context, std::string& error) {
                        return GenerateMediaProxy(source.string(),
                                                  proxy.string(), {10, 25},
                                                  settings, context, error);
                    });
    if (!manager.WaitForIdle(30000)) {
        std::cerr << "FAIL: proxy task timed out\n";
        return 1;
    }
    const auto tasks = manager.Snapshot();
    LibraryMedia metadata;
    std::string error;
    const bool probed = ProbeMediaMetadata(proxy.string(), metadata, error);
    const bool ok = tasks.size() == 1 &&
                    tasks[0].state == MediaTaskState::Succeeded && probed &&
                    metadata.width == 160 && metadata.height == 90 &&
                    !metadata.has_audio;
    Check(MediaProxyAvailable(root, "01K00000000000000000000001"),
          "completed cache is available without a document attachment");
    Check(document.SaveToString() == before && log.AppliedCount() == applied,
          "cache completion leaves document and history untouched");
    size_t grouped = 99;
    Check(log.GroupSince(document, intervention, "agent", grouped, editError,
                         message) &&
              grouped == 0 && log.UndoneCount() == 1,
          "proxy completion adds nothing to an agent intervention");
    Check(log.Redo(document, editError, message) &&
              document.SaveToString() == edited,
          "redo survives background proxy completion");
    std::filesystem::remove(proxy);
    Check(!MediaProxyAvailable(root, "01K00000000000000000000001"),
          "deletion immediately invalidates availability");
    Check(log.Undo(document, editError, message) &&
              document.SaveToString() == before,
          "next undo still targets the user's edit");
    std::filesystem::remove_all(root);
    if (!ok || failures) {
        std::cerr << "FAIL: proxy output invalid: " << error << '\n';
        return 1;
    }
    std::cout << "PASS: silent ProRes proxy generated through media tasks\n";
    return 0;
}
