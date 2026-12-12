// DC3 -- docs/roadmap/DECOUPAGE-2026-10.md, step 5. See MenuRules.h.

#include "MenuRules.h"

#include "ClipGradeCopy.h"
#include "MediaPanelModel.h"

namespace ui::menu_rules {

namespace {

// The history last edited while it has an entry, otherwise the one that
// has: the rule an undo and a redo share, over different counts.
std::optional<History> HistoryWithEntries(History lastEdited,
                                          size_t timelineEntries,
                                          size_t projectEntries) {
    if (lastEdited == History::Project && projectEntries > 0)
        return History::Project;
    if (timelineEntries > 0) return History::Timeline;
    if (projectEntries > 0) return History::Project;
    return std::nullopt;
}

}  // namespace

std::optional<History> UndoHistory(History lastEdited, size_t timelineApplied,
                                   size_t projectApplied) {
    return HistoryWithEntries(lastEdited, timelineApplied, projectApplied);
}

std::optional<History> RedoHistory(History lastEdited, size_t timelineUndone,
                                   size_t projectUndone) {
    return HistoryWithEntries(lastEdited, timelineUndone, projectUndone);
}

bool CutsInside(const DocumentClip& clip, const RationalTime& at) {
    return at > clip.timeline_in && at < clip.timeline_in.add(clip.duration);
}

const DocumentClip* ClipToCutAt(const Document& document, const Ulid& clipId,
                                const RationalTime& at) {
    if (clipId.empty()) return nullptr;
    const DocumentClip* clip = document.FindClip(clipId);
    return clip != nullptr && CutsInside(*clip, at) ? clip : nullptr;
}

const DocumentClip* GradeSourceClip(const Document& document,
                                    const std::vector<Ulid>& selected) {
    if (selected.size() != 1) return nullptr;
    const DocumentClip* clip = document.FindClip(selected.front());
    if (clip == nullptr || !ClipGradeRefusal(document, *clip).empty())
        return nullptr;
    return clip;
}

bool MayHavePicture(const LibraryMedia& media) {
    return !media.metadata_complete || media.has_video;
}

ColorInputCount CountColorInput(const Document& document,
                                const std::vector<Ulid>& mediaIds,
                                size_t choiceIndex) {
    ColorInputCount count;
    for (const Ulid& id : mediaIds) {
        const LibraryMedia* media = document.FindLibraryMedia(id);
        if (media == nullptr || !MayHavePicture(*media)) continue;
        ++count.pictures;
        if (ui::media_panel::ColorInputChoiceOf(*media) == choiceIndex)
            ++count.matching;
    }
    return count;
}

CheckMark ColorInputMark(const ColorInputCount& count) {
    if (count.matching == 0) return CheckMark::Off;
    return count.matching == count.pictures ? CheckMark::On : CheckMark::Mixed;
}

}  // namespace ui::menu_rules
