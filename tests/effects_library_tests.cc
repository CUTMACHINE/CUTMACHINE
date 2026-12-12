// EF1 -- docs/roadmap/EFFETS-2026-10.md. Where an effect dropped on the
// timeline lands, and the operation it applies.

#include "EditLog.h"
#include "EffectsLibrary.h"
#include "Stabilization.h"

#include <iostream>
#include <optional>
#include <string>
#include <variant>

#include "TestSupport.h"

namespace {

// Two adjacent shots at 25 fps, then a gap, then a third, on a picture
// track and its sound track. Each rush is 40 seconds long, so every clip
// has handles either side except where its source_in says otherwise.
Document Fixture() {
    Document document;
    document.sequence.frame_rate = {25, 1};
    document.sources = {
        {"01K90000000000000000000001", "A.MP4", {25, 1}, {1000, 25}},
    };
    const auto clip = [](const char* id, int64_t sourceIn, int64_t duration,
                         int64_t timelineIn) {
        DocumentClip made;
        made.id = id;
        made.source_id = "01K90000000000000000000001";
        made.source_in = {sourceIn, 25};
        made.duration = {duration, 25};
        made.timeline_in = {timelineIn, 25};
        return made;
    };
    DocumentTrack video;
    video.id = "01K90000000000000000000002";
    video.kind = "video";
    video.index = 0;
    video.clips = {clip("01K90000000000000000000003", 100, 50, 0),
                   clip("01K90000000000000000000004", 300, 50, 50),
                   clip("01K90000000000000000000005", 500, 50, 150)};
    DocumentTrack sound = video;
    sound.id = "01K90000000000000000000006";
    sound.kind = "audio";
    sound.index = 1;
    sound.clips = {clip("01K90000000000000000000007", 100, 50, 0),
                   clip("01K90000000000000000000008", 4, 50, 50)};
    document.sequence.tracks = {video, sound};
    return document;
}

bool Applies(Document& document, const Operation& operation,
             std::string& message) {
    EditLog log;
    EditError error = EditError::None;
    return log.Apply(document, operation, error, message);
}

}  // namespace

int main() {
    using namespace ui::effects;
    const Effect* dissolve = FindEffect("cross_dissolve");
    const Effect* black = FindEffect("dip_to_black");
    const Effect* fade = FindEffect("cross_fade");
    Check(dissolve && black && fade && FindEffect("nothing") == nullptr,
          "the catalogue names its effects by a stable id");
    if (!dissolve || !black || !fade) return 1;

    const Document document = Fixture();
    const Ulid video = "01K90000000000000000000002";
    const Ulid sound = "01K90000000000000000000006";

    // The nearer edge of the clip under the pointer.
    const DropTarget tail =
        FindDropTarget(document, *dissolve, video, {40, 25});
    const DropTarget head =
        FindDropTarget(document, *dissolve, video, {55, 25});
    Check(tail.valid && head.valid &&
              tail.left_clip_id == "01K90000000000000000000003" &&
              tail.right_clip_id == "01K90000000000000000000004" &&
              head.left_clip_id == tail.left_clip_id &&
              head.right_clip_id == tail.right_clip_id &&
              tail.cut == RationalTime{50, 25},
          "either side of a cut, the drop finds the same cut");

    const DropTarget lonely =
        FindDropTarget(document, *dissolve, video, {90, 25});
    Check(
        !lonely.valid && lonely.refusal.find("bord") != std::string::npos,
        "a dissolve refuses an edge with nothing beyond it: " + lonely.refusal);
    const DropTarget gap =
        FindDropTarget(document, *dissolve, video, {120, 25});
    Check(!gap.valid, "a drop in a gap lands nowhere");
    const DropTarget wrongTrack =
        FindDropTarget(document, *fade, video, {40, 25});
    Check(!wrongTrack.valid &&
              wrongTrack.refusal.find("piste son") != std::string::npos,
          "a cross fade is refused on a picture track");

    // A dissolve: one second at 25 fps, shortened to an even 24, centred.
    {
        const DropEdit edit = EditForDrop(document, *dissolve, tail);
        const auto* add =
            edit.operation
                ? std::get_if<AddTransitionOperation>(&*edit.operation)
                : nullptr;
        Check(add != nullptr && add->transition.type == "cross_dissolve" &&
                  add->transition.duration == RationalTime{24, 25} &&
                  add->transition.alignment == TransitionAlignment::Center,
              "a dissolve dropped on a cut lasts a second, centred");
        Document applied = document;
        std::string message;
        Check(edit.operation && Applies(applied, *edit.operation, message),
              "the dissolve applies: " + message);

        // Dropped again with another type, the cut's transition is
        // replaced, its length kept.
        const DropEdit replace = EditForDrop(
            applied, *black, FindDropTarget(applied, *black, video, {40, 25}));
        const auto* update =
            replace.operation
                ? std::get_if<UpdateTransitionOperation>(&*replace.operation)
                : nullptr;
        Check(update != nullptr && update->type == "dip_to_color" &&
                  update->color == "#000000" &&
                  update->duration == RationalTime{24, 25},
              "a second drop replaces the type and keeps the length");
        const DropEdit same =
            EditForDrop(applied, *dissolve,
                        FindDropTarget(applied, *dissolve, video, {40, 25}));
        Check(!same.operation && !same.refusal.empty(),
              "the same effect twice is refused");
    }

    // A dip at the edge of the track: an opening fade from black.
    {
        const DropTarget opening =
            FindDropTarget(document, *black, video, {5, 25});
        const DropEdit edit = EditForDrop(document, *black, opening);
        const auto* add =
            edit.operation
                ? std::get_if<AddTransitionOperation>(&*edit.operation)
                : nullptr;
        Check(
            opening.valid && opening.left_clip_id.empty() && add &&
                add->transition.alignment == TransitionAlignment::StartAtCut &&
                add->transition.duration == RationalTime{25, 25},
            "a fade to black dropped on a track's first shot opens it");
        Document applied = document;
        std::string message;
        Check(edit.operation && Applies(applied, *edit.operation, message),
              "the opening applies: " + message);
    }

    // A cross fade: shortened to the incoming sound's four frames of handle.
    {
        const DropEdit edit = EditForDrop(
            document, *fade, FindDropTarget(document, *fade, sound, {45, 25}));
        const auto* add =
            edit.operation
                ? std::get_if<AddTransitionOperation>(&*edit.operation)
                : nullptr;
        Check(add != nullptr && add->transition.type == "cross_fade" &&
                  add->transition.duration == RationalTime{8, 25},
              "a cross fade is shortened to the handles either side");
        Document applied = document;
        std::string message;
        Check(edit.operation && Applies(applied, *edit.operation, message),
              "the cross fade applies: " + message);

        Document bare = document;
        bare.sequence.tracks[1].clips[1].source_in = {0, 25};
        const DropEdit none = EditForDrop(
            bare, *fade, FindDropTarget(bare, *fade, sound, {45, 25}));
        Check(
            !none.operation && none.refusal.find("images") != std::string::npos,
            "with no handle, the drop says why: " + none.refusal);
    }

    // EF3 -- the Gaussian blur lands on the clip under the pointer, the
    // whole clip, and sets its blur to the default once.
    {
        const Effect* blur = FindEffect("gaussian_blur");
        Check(blur != nullptr && IsClipEffect(*blur) &&
                  !IsClipEffect(*dissolve) &&
                  std::string(CategoryTitle(blur->category)) == "Effets vidéo",
              "the blur is a clip effect, listed under « Effets vidéo »");
        if (blur == nullptr) return 1;

        DocumentSequence vertical;
        vertical.width = 1080;
        vertical.height = 1920;
        DocumentSequence uhd;
        uhd.width = 3840;
        uhd.height = 2160;
        DocumentSequence hd;
        hd.width = 1280;
        hd.height = 720;
        const EffectParamValue onVertical = DefaultClipBlur(vertical);
        const EffectParamValue onUhd = DefaultClipBlur(uhd);
        const EffectParamValue onHd = DefaultClipBlur(hd);
        Check(DefaultClipBlur(document.sequence).num == 10 &&
                  DefaultClipBlur(document.sequence).den == 1 &&
                  onVertical.num == 10 && onVertical.den == 1 &&
                  onUhd.num == 20 && onUhd.den == 1 && onHd.num == 20 &&
                  onHd.den == 3,
              "the default blur is a 108th of the frame's short side, exact");

        // Anywhere on the clip, not its nearest cut.
        const DropTarget early =
            FindDropTarget(document, *blur, video, {2, 25});
        const DropTarget late =
            FindDropTarget(document, *blur, video, {48, 25});
        Check(early.valid && late.valid &&
                  early.clip_id == "01K90000000000000000000003" &&
                  late.clip_id == early.clip_id && early.left_clip_id.empty() &&
                  early.right_clip_id.empty(),
              "the blur's target is the clip under the pointer, whole");
        const DropTarget onSound =
            FindDropTarget(document, *blur, sound, {10, 25});
        Check(!onSound.valid &&
                  onSound.refusal.find("plan vidéo") != std::string::npos,
              "a sound clip takes no blur: " + onSound.refusal);
        const DropTarget inGap =
            FindDropTarget(document, *blur, video, {120, 25});
        Check(!inGap.valid && inGap.clip_id.empty(),
              "a blur dropped in a gap lands nowhere");

        const DropEdit edit = EditForDrop(document, *blur, early);
        const auto* set =
            edit.operation ? std::get_if<SetClipBlurOperation>(&*edit.operation)
                           : nullptr;
        Check(set != nullptr && set->clip_id == early.clip_id &&
                  set->blur.num == 10 && set->blur.den == 1 &&
                  edit.summary == "Flou gaussien · 10 px",
              "the drop sets the default blur, one operation: " + edit.summary);
        Document applied = document;
        std::string message;
        Check(edit.operation && Applies(applied, *edit.operation, message) &&
                  applied.FindClip(early.clip_id)->blur.num == 10,
              "the blur applies: " + message);
        const DropEdit again = EditForDrop(
            applied, *blur, FindDropTarget(applied, *blur, video, {20, 25}));
        Check(!again.operation &&
                  again.refusal.find("Inspecteur") != std::string::npos,
              "a second drop on a blurred clip is refused, not stacked: " +
                  again.refusal);

        // A selected clip, wherever the playhead is.
        const DropTarget selected =
            ClipEffectTarget(document, *blur, "01K90000000000000000000005");
        Check(
            selected.valid &&
                selected.clip_id == "01K90000000000000000000005" &&
                !ClipEffectTarget(document, *blur, "01K90000000000000000000007")
                     .valid,
            "a selected picture clip is a target, a selected sound is not");

        Document locked = document;
        locked.sequence.tracks[0].locked = true;
        Check(!FindDropTarget(locked, *blur, video, {2, 25}).valid,
              "a locked track's clips take no blur");
        Document zoomed = document;
        ClipKeyframe first;
        first.id = "01K90000000000000000000K01";
        first.time = {0, 25};
        first.value = {1, 1};
        ClipKeyframe second = first;
        second.id = "01K90000000000000000000K02";
        second.time = {10, 25};
        second.value = {6, 5};
        ClipParameterAnimation scale;
        scale.parameter = ClipAnimatedParameter::FramingScale;
        scale.keyframes = {first, second};
        zoomed.sequence.tracks[0].clips[0].animation = {scale};
        const DropTarget moving = FindDropTarget(zoomed, *blur, video, {2, 25});
        Check(!moving.valid &&
                  moving.refusal.find("cadrage") != std::string::npos,
              "a clip whose framing moves takes no blur: " + moving.refusal);
    }

    // IE4 -- docs/roadmap/INSPECTEUR-2026-11.md. The mask, the matte, the
    // stabilisation and the grading tools, each on the whole clip.
    {
        const Ulid first = "01K90000000000000000000003";
        for (const Effect& effect : Catalog()) {
            if (!IsClipEffect(effect)) continue;
            const std::optional<ClipEffectKind> kind = EffectKindOf(effect);
            Check(kind.has_value() == (std::string(effect.id) != "stabilize"),
                  std::string(effect.id) +
                      ": every clip effect but the stabilisation gives the "
                      "clip a section of the Inspector");
            if (kind)
                Check(EffectAdding(*kind) == &effect,
                      std::string(effect.id) + " is the row adding it");
        }
        Check(EffectAdding(ClipEffectKind::ResolveNode) == nullptr,
              "no row adds an imported Resolve node");
        const Effect* mask = FindEffect("mask");
        const Effect* matte = FindEffect("person_matte");
        const Effect* steady = FindEffect("stabilize");
        const Effect* wheels = FindEffect("color_wheels");
        const Effect* corrector = FindEffect("color_correction");
        Check(
            mask && matte && steady && wheels && corrector &&
                std::string(CategoryTitle(wheels->category)) == "Étalonnage" &&
                IsClipEffect(*wheels),
            "the grading tools are clip effects, under « Étalonnage »");
        if (!mask || !matte || !steady || !wheels || !corrector) return 1;

        const auto roundTrip = [](Document document, const Operation& op,
                                  const std::string& label) {
            EditLog log;
            EditError error = EditError::None;
            std::string message;
            const std::string before = document.SaveToString();
            Check(log.Apply(document, op, error, message),
                  label + " applies: " + message);
            const std::string after = document.SaveToString();
            Check(log.Undo(document, error, message) &&
                      document.SaveToString() == before &&
                      log.Redo(document, error, message) &&
                      document.SaveToString() == after,
                  label + " undoes and redoes to the same bytes");
            return after;
        };

        // The mask: the default ellipse, once; then the matte is refused.
        const DropEdit masked = EditForDrop(
            document, *mask, ClipEffectTarget(document, *mask, first));
        const auto* setMask =
            masked.operation
                ? std::get_if<SetClipMaskOperation>(&*masked.operation)
                : nullptr;
        Check(setMask != nullptr && setMask->mask.shape == "ellipse" &&
                  masked.analysis == DropAnalysis::None,
              "« Masque » lays the default ellipse, one operation");
        Document withMask = document;
        std::string message;
        if (masked.operation) {
            roundTrip(document, *masked.operation, "the mask");
            Applies(withMask, *masked.operation, message);
        }
        const DropEdit maskAgain = EditForDrop(
            withMask, *mask, ClipEffectTarget(withMask, *mask, first));
        const DropEdit matteOnMask = EditForDrop(
            withMask, *matte, ClipEffectTarget(withMask, *matte, first));
        Check(
            !maskAgain.operation && !matteOnMask.operation &&
                matteOnMask.refusal.find("un seul masque") != std::string::npos,
            "a masked clip takes neither a second mask nor the matte: " +
                matteOnMask.refusal);

        // The matte: the person mask, once the media's matte is read.
        const DropEdit roto = EditForDrop(
            document, *matte, ClipEffectTarget(document, *matte, first));
        const auto* setPerson =
            roto.operation ? std::get_if<SetClipMaskOperation>(&*roto.operation)
                           : nullptr;
        Check(setPerson != nullptr && setPerson->mask.shape == "person" &&
                  roto.analysis == DropAnalysis::PersonMatte,
              "« Détourage » names the matte to read, then the person mask");

        // The stabilisation: an analysis, no operation until it is read.
        const DropEdit steadied = EditForDrop(
            document, *steady, ClipEffectTarget(document, *steady, first));
        Check(!steadied.operation &&
                  steadied.analysis == DropAnalysis::Stabilization &&
                  steadied.refusal.empty(),
              "« Stabilisation » reads the clip's movement first");
        Document blurred = document;
        blurred.sequence.tracks[0].clips[0].blur = {10, 1};
        const DropTarget onBlurred = ClipEffectTarget(blurred, *steady, first);
        Check(!onBlurred.valid &&
                  onBlurred.refusal.find("flou") != std::string::npos,
              "a blurred clip is not stabilised: its picture keeps one "
              "size: " +
                  onBlurred.refusal);
        Document fast = document;
        fast.sequence.tracks[0].clips[0].speed = {2, 1};
        Check(!ClipEffectTarget(fast, *steady, first).valid,
              "a clip with a speed is not stabilised");
        Document otherRate = document;
        otherRate.sources[0].rate = {50, 1};
        Check(!ClipEffectTarget(otherRate, *steady, first).valid,
              "a rush at another cadence is not stabilised");

        // A grading tool: its neutral stage, once.
        const DropEdit graded = EditForDrop(
            document, *wheels, ClipEffectTarget(document, *wheels, first));
        const auto* setEffects =
            graded.operation
                ? std::get_if<SetClipEffectsOperation>(&*graded.operation)
                : nullptr;
        Check(setEffects != nullptr && setEffects->effects.size() == 1 &&
                  setEffects->effects.front().type == "color.wheels",
              "« Roues » lays a wheels stage at its neutral");
        Document withWheels = document;
        if (graded.operation) {
            roundTrip(document, *graded.operation, "the wheels");
            Applies(withWheels, *graded.operation, message);
        }
        const DropEdit wheelsAgain = EditForDrop(
            withWheels, *wheels, ClipEffectTarget(withWheels, *wheels, first));
        Check(!wheelsAgain.operation &&
                  wheelsAgain.refusal.find("Inspecteur") != std::string::npos,
              "a second « Roues » is refused, not stacked: " +
                  wheelsAgain.refusal);
        const DropEdit both =
            EditForDrop(withWheels, *corrector,
                        ClipEffectTarget(withWheels, *corrector, first));
        const auto* bothEffects =
            both.operation
                ? std::get_if<SetClipEffectsOperation>(&*both.operation)
                : nullptr;
        Check(bothEffects != nullptr && bothEffects->effects.size() == 2 &&
                  bothEffects->effects[0].type == "color.exposure" &&
                  bothEffects->effects[1].type == "color.wheels",
              "the colour correction joins the wheels at its canonical "
              "place, before them");
        Check(!ClipEffectTarget(document, *wheels, "01K90000000000000000000007")
                   .valid,
              "a sound clip takes no grading tool");
        // IE7 -- nor a motion clip (no colour stage, ValidateMotionClip),
        // nor a graphic under colour management (DEC31).
        Document titled = document;
        DocumentClip& title = titled.sequence.tracks[0].clips[2];
        title.source_id.clear();
        title.composition_id = "01K90000000000000000000040";
        const DropTarget onTitle = ClipEffectTarget(titled, *wheels, title.id);
        Check(!onTitle.valid &&
                  onTitle.refusal.find("motion") != std::string::npos,
              "a motion clip takes no grading tool: " + onTitle.refusal);
        Document managed = document;
        LibraryMedia graphic;
        graphic.id = "01K90000000000000000000001";
        graphic.path = "A.MP4";
        graphic.color_input.graphics = true;
        managed.library = {graphic};
        managed.color_management.enabled = true;
        const DropTarget onGraphic = ClipEffectTarget(managed, *wheels, first);
        Check(!onGraphic.valid &&
                  onGraphic.refusal.find("graphisme") != std::string::npos,
              "a graphic under colour management takes none: " +
                  onGraphic.refusal);

        // IE1 -- what the status line says while the pointer hovers.
        const DropTarget dissolveCut =
            FindDropTarget(document, *dissolve, video, {40, 25});
        const DropPreview overCut =
            PreviewDrop(document, *dissolve, dissolveCut);
        Check(overCut.accepted &&
                  overCut.line.find("raccord") != std::string::npos,
              "over a cut the drop takes, the line says what it will do: " +
                  overCut.line);
        const Effect* blur = FindEffect("gaussian_blur");
        Document blurredFirst = document;
        blurredFirst.sequence.tracks[0].clips[0].blur = {10, 1};
        const DropPreview overBlurred =
            PreviewDrop(blurredFirst, *blur,
                        FindDropTarget(blurredFirst, *blur, video, {10, 25}));
        Check(!overBlurred.accepted &&
                  overBlurred.line.find("déjà flouté") != std::string::npos,
              "over a blurred clip a blur is refused before the drop: " +
                  overBlurred.line);
        const DropPreview overGap =
            PreviewDrop(document, *dissolve,
                        FindDropTarget(document, *dissolve, video, {120, 25}));
        Check(!overGap.accepted && !overGap.line.empty(),
              "over a gap, the reason");
        const DropPreview overSteady = PreviewDrop(
            document, *steady, ClipEffectTarget(document, *steady, first));
        Check(overSteady.accepted, "a stabilisation to read is accepted");

        // IE5 -- once read, the edit is built on the document as it is then.
        const AnalysedSource read = AnalysedSourceOf(*document.FindClip(first));
        const DropEdit matteLaid =
            EditAfterAnalysis(document, *matte, first, read, {});
        const auto* laidMask =
            matteLaid.operation
                ? std::get_if<SetClipMaskOperation>(&*matteLaid.operation)
                : nullptr;
        Check(laidMask != nullptr && laidMask->mask.shape == "person" &&
                  matteLaid.analysis == DropAnalysis::None,
              "the matte read, the person mask is the edit");
        const DropEdit matteLate =
            EditAfterAnalysis(withMask, *matte, first, read, {});
        Check(!matteLate.operation && !matteLate.refusal.empty(),
              "a clip masked meanwhile takes no matte: " + matteLate.refusal);
        const DropEdit steadyLate =
            EditAfterAnalysis(blurred, *steady, first, read, {});
        Check(!steadyLate.operation &&
                  steadyLate.refusal.find("flou") != std::string::npos,
              "a clip blurred meanwhile is not stabilised: " +
                  steadyLate.refusal);
        const DropEdit gone = EditAfterAnalysis(
            document, *steady, "01K9000000000000000000ZZZZ", read, {});
        Check(!gone.operation && !gone.refusal.empty(),
              "a clip gone meanwhile is not stabilised");

        // A rush the size of a picture, whose clip shakes by a few pixels.
        Document shaky = document;
        LibraryMedia media;
        media.id = "01K90000000000000000000001";
        media.path = "A.MP4";
        media.filename = "A.MP4";
        media.codec = "h264";
        media.orientation = "landscape";
        media.has_video = true;
        media.width = 1280;
        media.height = 720;
        media.rate = {25, 1};
        media.duration = {1000, 25};
        media.metadata_complete = true;
        shaky.library = {media};
        shaky.sequence.width = 1280;
        shaky.sequence.height = 720;
        std::vector<StabilizationSample> motion(50);
        for (size_t frame = 1; frame < motion.size(); ++frame) {
            motion[frame].measured = true;
            motion[frame].translation_x =
                (frame % 2 == 0 ? 4.0 : -4.0) / 1280.0;
            motion[frame].translation_y = (frame % 3 == 0 ? 3.0 : -1.5) / 720.0;
        }
        const DropEdit keys =
            EditAfterAnalysis(shaky, *steady, first, read, motion);
        const auto* batch = keys.operation
                                ? std::get_if<BatchOperation>(&*keys.operation)
                                : nullptr;
        Check(batch != nullptr && !batch->operations.empty() &&
                  keys.summary.find("Stabilisation") == 0,
              "the motion read, the framing's keys are one batch: " +
                  keys.summary + keys.refusal);
        if (keys.operation) {
            const std::string after =
                roundTrip(shaky, *keys.operation, "the stabilisation");
            Document steadied;
            std::string reread;
            Check(Document::LoadFromString(after, steadied, reread) &&
                      !steadied.FindClip(first)->animation.empty(),
                  "the steadied clip carries keys of its framing: " + reread);
        }

        // The motion is one sample per picture read: a clip slipped while it
        // was read shows other pictures, and takes no keys; the matte is of
        // the whole rush, so a slip does not matter to it, another rush does.
        Document slipped = shaky;
        slipped.FindClip(first)->source_in =
            slipped.FindClip(first)->source_in.add(RationalTime{10, 25});
        const DropEdit steadySlipped =
            EditAfterAnalysis(slipped, *steady, first, read, motion);
        Check(!steadySlipped.operation &&
                  steadySlipped.refusal.find("a changé") != std::string::npos,
              "a clip slipped meanwhile is not stabilised: " +
                  steadySlipped.refusal);
        const DropEdit matteSlipped =
            EditAfterAnalysis(slipped, *matte, first, read, {});
        Check(matteSlipped.operation.has_value(),
              "a clip slipped meanwhile still takes its rush's matte: " +
                  matteSlipped.refusal);
        Document replaced = document;
        replaced.FindClip(first)->source_id = "01K900000000000000000000ZZ";
        const DropEdit matteReplaced =
            EditAfterAnalysis(replaced, *matte, first, read, {});
        Check(!matteReplaced.operation && !matteReplaced.refusal.empty(),
              "a clip on another rush meanwhile takes no matte");
    }

    if (failures == 0) std::cout << "effects_library: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
