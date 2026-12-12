// FC7, ST3 -- CLI persistence belongs to the surface, above the EDL codec.
#include "Cli.h"
#include "Edl.h"
#include "ProjectStorage.h"

namespace {
using mcp_json::Value;
bool LoadTimelineDocument(const std::string& projectPath,
                          const std::string& timelineId, Document& document,
                          std::string& output, int& status) {
    Project project;
    std::string error;
    if (!LoadStoredProject(projectPath, project, error)) {
        status = FailCliCommand("InvalidDocument", error, output);
        return false;
    }
    const Ulid selected =
        timelineId.empty() ? project.active_timeline_id : timelineId;
    if (!project.FindTimeline(selected)) {
        status =
            FailCliCommand("UnknownSequence",
                           "unknown timeline_id '" + selected + "'", output);
        return false;
    }
    document = project.MakeDocument(selected);
    return true;
}

}  // namespace

int ExportEdlCommand(const std::string& projectPath, const std::string& path,
                     std::string& output, const std::string& timelineId,
                     const std::string& startTimecode) {
    Document document;
    int status = 0;
    if (!LoadTimelineDocument(projectPath, timelineId, document, output,
                              status))
        return status;
    EdlExportOptions options;
    options.start_timecode = startTimecode;
    std::string errorName;
    std::string error;
    if (!ExportEdlFiles(document, path, options, output, errorName, error))
        return FailCliCommand(errorName, error, output);
    return 0;
}

int ExportEdlMarkersCommand(const std::string& projectPath,
                            const std::string& path, std::string& output,
                            const std::string& timelineId, EdlMarkerStyle style,
                            const std::string& startTimecode) {
    Document document;
    int status = 0;
    if (!LoadTimelineDocument(projectPath, timelineId, document, output,
                              status))
        return status;
    std::string errorName;
    std::string error;
    if (!ExportEdlMarkersFile(document, path, style, startTimecode, output,
                              errorName, error))
        return FailCliCommand(errorName, error, output);
    return 0;
}

int ImportEdlMarkersCommand(const std::string& projectPath,
                            const std::string& edlPath, std::string& output,
                            const std::string& timelineId,
                            const std::string& startTimecode) {
    Document document;
    int status = 0;
    if (!LoadTimelineDocument(projectPath, timelineId, document, output,
                              status))
        return status;
    std::string text;
    std::string error;
    if (!ReadTextFile(edlPath, text, error))
        return FailCliCommand("IoError", error, output);
    EdlMarkerImport imported;
    if (!BuildEdlMarkerImport(document, text, startTimecode, imported, error))
        return FailCliCommand("ValidationFailed", error, output);
    Value report;
    std::string parseError;
    Value::Parse(EdlMarkerImportReportJson(imported, edlPath), report,
                 parseError);
    if (imported.operations.empty()) {
        Value result = Value::MakeObject();
        result.Set("ok", Value::MakeBool(true));
        result.Set("applied", Value::MakeBool(false));
        result.Set("edl_markers", std::move(report));
        output = result.Dump() + "\n";
        return 0;
    }
    std::string applied;
    const int result = ApplyOperationCommand(
        projectPath, SerializeOperation(EdlMarkerImportOperation(imported)),
        applied, timelineId);
    if (result != 0) {
        output = applied;
        return result;
    }
    Value answer;
    if (!Value::Parse(applied, answer, parseError) || !answer.IsObject()) {
        output = applied;
        return result;
    }
    answer.Set("edl_markers", std::move(report));
    output = answer.Dump() + "\n";
    return 0;
}
