// DC3 -- docs/roadmap/DECOUPAGE-2026-10.md. The window's book of background
// media tasks after a relink, and the media panel's lines for a relink in
// batch (PendingMediaTasks.h): until DC3 they were written in the window's
// relink handlers, which the window test never runs.

#include "PendingMediaTasks.h"

#include <map>
#include <set>
#include <string>
#include <vector>

#include "TestSupport.h"

namespace {

const Ulid kA = "01K00000000000000000000001";
const Ulid kB = "01K00000000000000000000002";
const Ulid kTimeline = "01K0000000000000000000000L";

}  // namespace

int main() {
    using namespace ui::media_tasks;

    Test("the tasks derived from a relinked rush are forgotten", [] {
        std::map<Ulid, PendingProxy> proxies{{"T1", {kA, "/a.mov"}},
                                             {"T2", {kB, "/b.mov"}},
                                             {"T3", {kA, "/a2.mov"}}};
        Check(ForgetTasksOfMedia(proxies, {}).empty() && proxies.size() == 3,
              "no rush relinked, nothing forgotten");
        const std::vector<Ulid> forgotten = ForgetTasksOfMedia(proxies, {kA});
        Check(forgotten == std::vector<Ulid>{"T1", "T3"},
              "A's two tasks are handed back, in the book's order");
        Check(proxies.size() == 1 && proxies.count("T2") == 1,
              "B's task stays");

        std::map<Ulid, PendingWaveform> waveforms{{"W1", {kA, "/a"}},
                                                  {"W2", {kB, "/b"}}};
        Check(ForgetTasksOfMedia(waveforms, {kA, kB}).size() == 2 &&
                  waveforms.empty(),
              "a batch forgets every rush it relinked");
    });

    Test("a relinked rush leaves its timeline transcription", [] {
        std::map<Ulid, PendingTranscription> transcriptions{
            {"T1", {kA, kTimeline, "B1", "/a.json"}},
            {"T2", {kB, kTimeline, "B1", "/b.json"}},
            {"T3", {kA, "", "", "/a.json"}},
            {"T4", {kA, kTimeline, "B-gone", "/a.json"}},
            {"T5", {kB, kTimeline, "B2", "/b.json"}}};
        std::map<Ulid, PendingTimelineTranscription> timelines;
        timelines["B1"].timeline_id = kTimeline;
        timelines["B1"].task_ids = {"T1", "T2"};
        timelines["B2"].timeline_id = kTimeline;
        timelines["B2"].task_ids = {"T5"};

        const std::vector<Ulid> forgotten =
            ForgetTranscriptionsOfMedia(transcriptions, timelines, {kA});
        Check(forgotten == std::vector<Ulid>{"T1", "T3", "T4"},
              "A's transcriptions are handed back, with or without a batch");
        Check(transcriptions.size() == 2 && transcriptions.count("T2") == 1 &&
                  transcriptions.count("T5") == 1,
              "B's stay");
        Check(timelines["B1"].task_ids == std::set<Ulid>{"T2"} &&
                  timelines["B1"].error == kRelinkedDuringTranscription,
              "the batch loses A's task and says why it will not complete");
        Check(timelines["B2"].task_ids == std::set<Ulid>{"T5"} &&
                  timelines["B2"].error.empty(),
              "a batch without the rush is untouched");
        Check(timelines.size() == 2,
              "a batch already gone is not brought back");
    });

    Test("the media panel's lines for a relink in batch", [] {
        Check(BatchRelinkSearchLine(1) == "Recherche de 1 média offline…",
              "one rush searched");
        Check(BatchRelinkSearchLine(3) == "Recherche de 3 médias offline…",
              "three rushes searched");
        BatchRelinkResult result;
        result.unmatched = 1;
        result.ambiguous = 0;
        result.incompatible = 2;
        Check(BatchRelinkSummary(0, result, false) ==
                  "Aucun média reconnecté · 1 introuvable · 0 ambigus · 2 "
                  "incompatibles",
              "nothing relinked, the sound not mentioned: " +
                  BatchRelinkSummary(0, result, false));
        Check(BatchRelinkSummary(1, result, true) ==
                  "1 média reconnecté · 1 introuvable · 0 ambigus · 2 "
                  "incompatibles",
              "one rush relinked");
        Check(BatchRelinkSummary(2, result, false) ==
                  "2 médias reconnectés · 1 introuvable · 0 ambigus · 2 "
                  "incompatibles · audio indisponible",
              "two rushes relinked, the sound not reopened");
    });

    return failures == 0 ? 0 : 1;
}
