// IE2 -- docs/roadmap/INSPECTEUR-2026-11.md. What a clip carries that the
// Inspector gives a section, in the fixed order; the × that removes one,
// applied and undone to the same bytes; the mask rows' exact values.

#include "CarriedEffects.h"
#include "ColorEffects.h"
#include "EditLog.h"
#include "Operations.h"

#include <functional>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <variant>

#include "TestSupport.h"

namespace {

using namespace ui::effects;

constexpr const char* kSource = "01K90000000000000000000001";
constexpr const char* kTrack = "01K90000000000000000000002";
constexpr const char* kClip = "01K90000000000000000000003";

Document Fixture() {
    Document document;
    document.sequence.frame_rate = {25, 1};
    document.sources = {{kSource, "A.MP4", {25, 1}, {1000, 25}}};
    DocumentClip clip;
    clip.id = kClip;
    clip.source_id = kSource;
    clip.source_in = {100, 25};
    clip.duration = {50, 25};
    clip.timeline_in = {0, 25};
    DocumentTrack video;
    video.id = kTrack;
    video.kind = "video";
    video.index = 0;
    video.clips = {clip};
    document.sequence.tracks = {video};
    return document;
}

ClipEffect Stage(const char* id, const char* type) {
    ClipEffect effect;
    effect.id = id;
    effect.type = type;
    return effect;
}

std::vector<std::string> Types(const std::vector<ClipEffect>& effects) {
    std::vector<std::string> types;
    for (const ClipEffect& effect : effects) types.push_back(effect.type);
    return types;
}

// The edit applied, then undone and redone: the bytes before and after.
void RoundTrip(Document document, const Operation& operation,
               const std::string& label,
               const std::function<bool(const Document&)>& after) {
    EditLog log;
    EditError error = EditError::None;
    std::string message;
    const std::string before = document.SaveToString();
    Check(log.Apply(document, operation, error, message),
          label + ": applies: " + message);
    const std::string changed = document.SaveToString();
    Check(after(document), label + ": the document says what was done");
    const std::string json = SerializeOperation(log.AppliedEntries().back().op);
    Operation parsed = RemoveClipOperation{};
    Check(DeserializeOperation(json, parsed, error, message) &&
              SerializeOperation(parsed) == json,
          label + ": the journal entry round-trips canonically: " + json);
    Check(
        log.Undo(document, error, message) && document.SaveToString() == before,
        label + ": undo gives back the same bytes");
    Check(log.Redo(document, error, message) &&
              document.SaveToString() == changed,
          label + ": redo gives back the same bytes");
}

}  // namespace

int main() {
    Test("a clip carries what the document says, in the fixed order", [] {
        const Document bare = Fixture();
        Check(CarriedEffects(*bare.FindClip(kClip)).empty(),
              "a clip nothing was done to carries no effect");

        DocumentClip clip = *bare.FindClip(kClip);
        clip.blur = {10, 1};
        clip.mask = DefaultClipMask();
        // Written in another order than the panel's, and with a stage this
        // build does not render.
        clip.effects = {
            Stage("01K900000000000000000000E1", "color.hue_curves"),
            Stage("01K900000000000000000000E2", "color.wheels"),
            Stage("01K900000000000000000000E3", "color.lut"),
            Stage("01K900000000000000000000E4", "color.exposure"),
            Stage("01K900000000000000000000E5", "color.resolve_primaries"),
            Stage("01K900000000000000000000E6", "color.contrast")};
        const std::vector<ClipEffectKind> carried = CarriedEffects(clip);
        const std::vector<ClipEffectKind> expected = {
            ClipEffectKind::Blur,
            ClipEffectKind::ResolveNode,
            ClipEffectKind::ColorCorrection,
            ClipEffectKind::Wheels,
            ClipEffectKind::HueCurves,
            ClipEffectKind::Mask};
        Check(carried == expected,
              "blur, the grade's families, then the mask: the renderers' "
              "order, not the stack's; an unknown stage is not listed");

        clip.mask.shape = kClipMaskPerson;
        clip.mask.center_x = {1, 2};
        clip.mask.width = {1, 1};
        clip.mask.height = {1, 1};
        clip.mask.feather = {0, 1};
        Check(CarriesEffect(clip, ClipEffectKind::PersonMatte) &&
                  !CarriesEffect(clip, ClipEffectKind::Mask),
              "a person mask is the « Détourage », not the « Masque »");
    });

    Test("every stage the engine renders belongs to one family", [] {
        for (const ColorEffectRegistryEntry& entry : ColorEffectRegistry()) {
            const std::optional<ClipEffectKind> family =
                GradeEffectOfStage(entry.type);
            Check(family.has_value() && IsGradeEffect(*family),
                  std::string(entry.type) +
                      " has a section in the Inspector: a stage added to "
                      "the registry without one would never be shown");
        }
        Check(!GradeEffectOfStage("color.lut").has_value() &&
                  !GradeEffectOfStage("blur").has_value(),
              "what the engine does not render belongs to none");
        std::set<std::string> titles;
        for (const ClipEffectKind kind : EffectOrder())
            titles.insert(ClipEffectTitle(kind));
        Check(titles.size() == EffectOrder().size() && !titles.count(""),
              "every section has a title of its own");
    });

    Test(
        "the Couleur page shows every grading tool, the others what is "
        "carried",
        [] {
            const std::vector<ClipEffectKind> carried = {
                ClipEffectKind::Blur, ClipEffectKind::Curves};
            Check(
                InspectorShowsEffect(ClipEffectKind::Blur, carried, false) &&
                    InspectorShowsEffect(ClipEffectKind::Curves, carried,
                                         false) &&
                    !InspectorShowsEffect(ClipEffectKind::Wheels, carried,
                                          false) &&
                    !InspectorShowsEffect(ClipEffectKind::Mask, carried, false),
                "off the Couleur page, only what the clip carries");
            Check(
                InspectorShowsEffect(ClipEffectKind::Wheels, {}, true) &&
                    InspectorShowsEffect(ClipEffectKind::ColorCorrection, {},
                                         true) &&
                    InspectorShowsEffect(ClipEffectKind::HueCurves, {}, true) &&
                    !InspectorShowsEffect(ClipEffectKind::ResolveNode, {},
                                          true) &&
                    !InspectorShowsEffect(ClipEffectKind::Blur, {}, true),
                "on the Couleur page, every grading tool but an imported "
                "Resolve node, and no other effect not carried");
        });

    Test("a grading tool is added as its neutral stage, at its place", [] {
        const std::vector<ClipEffect> saturated = {
            Stage("01K900000000000000000000E1", "color.saturation")};
        Check(Types(WithGradeEffect(saturated, ClipEffectKind::Wheels)) ==
                  std::vector<std::string>{"color.wheels", "color.saturation"},
              "the wheels go before the saturation, GR1's canonical order");
        const std::vector<ClipEffect> corrected =
            WithGradeEffect({}, ClipEffectKind::ColorCorrection);
        Check(Types(corrected) == std::vector<std::string>{"color.exposure"} &&
                  corrected.front().params.empty(),
              "the colour correction is an exposure stage at its default");
        Check(WithGradeEffect(saturated, ClipEffectKind::Blur).size() == 1 &&
                  WithGradeEffect(saturated, ClipEffectKind::ResolveNode)
                          .size() == 1,
              "the blur and an imported node add no stage");
        const std::vector<ClipEffect> stack = {
            Stage("01K900000000000000000000E1", "color.shadows"),
            Stage("01K900000000000000000000E2", "color.exposure"),
            Stage("01K900000000000000000000E3", "color.wheels"),
            Stage("01K900000000000000000000E4", "color.contrast"),
            Stage("01K900000000000000000000E5", "color.lut"),
            Stage("01K900000000000000000000E6", "color.curves"),
            Stage("01K900000000000000000000E7", "color.saturation")};
        Check(
            Types(WithoutGradeEffect(stack, ClipEffectKind::ColorCorrection)) ==
                std::vector<std::string>{"color.wheels", "color.lut",
                                         "color.curves"},
            "removing the colour correction takes every scalar stage, "
            "the rest kept in order");
    });

    Test(
        "the × of each section is one existing operation, undone to the "
        "same bytes",
        [] {
            Document document = Fixture();
            DocumentClip& clip = document.sequence.tracks[0].clips[0];
            clip.blur = {10, 1};
            clip.mask = DefaultClipMask();
            ClipEffect exposure =
                Stage("01K900000000000000000000E1", "color.exposure");
            exposure.params["amount"] = {1, 2};
            clip.effects = {
                exposure, Stage("01K900000000000000000000E2", "color.wheels"),
                Stage("01K900000000000000000000E3", "color.curves")};
            std::string message;
            Check(document.Validate(message),
                  "the fixture is valid: " + message);

            const EffectEdit blur =
                RemoveEffect(document, kClip, ClipEffectKind::Blur);
            Check(
                blur.operation && std::holds_alternative<SetClipBlurOperation>(
                                      *blur.operation),
                "the blur goes by SetClipBlur");
            if (blur.operation)
                RoundTrip(
                    document, *blur.operation, "removing the blur",
                    [](const Document& after) {
                        const DocumentClip* edited = after.FindClip(kClip);
                        return edited->blur.num == 0 &&
                               CarriesEffect(*edited, ClipEffectKind::Mask);
                    });
            const EffectEdit mask =
                RemoveEffect(document, kClip, ClipEffectKind::Mask);
            Check(
                mask.operation && std::holds_alternative<SetClipMaskOperation>(
                                      *mask.operation),
                "the mask goes by SetClipMask");
            if (mask.operation)
                RoundTrip(document, *mask.operation, "removing the mask",
                          [](const Document& after) {
                              return after.FindClip(kClip)->mask.shape.empty();
                          });
            const EffectEdit wheels =
                RemoveEffect(document, kClip, ClipEffectKind::Wheels);
            Check(wheels.operation &&
                      std::holds_alternative<SetClipEffectsOperation>(
                          *wheels.operation),
                  "a grading family goes by SetClipEffects");
            if (wheels.operation)
                RoundTrip(document, *wheels.operation, "removing the wheels",
                          [](const Document& after) {
                              return Types(after.FindClip(kClip)->effects) ==
                                     std::vector<std::string>{"color.exposure",
                                                              "color.curves"};
                          });
            Check(blur.summary == "Retiré du plan : Flou gaussien",
                  "the status line says what went: " + blur.summary);

            const EffectEdit absent =
                RemoveEffect(document, kClip, ClipEffectKind::HueCurves);
            Check(!absent.operation && !absent.refusal.empty(),
                  "an effect the clip does not carry is not removed");
            const EffectEdit unknown = RemoveEffect(
                document, "01K9000000000000000000ZZZZ", ClipEffectKind::Blur);
            Check(!unknown.operation && !unknown.refusal.empty(),
                  "a clip that is gone is refused");
            Document locked = document;
            locked.sequence.tracks[0].locked = true;
            const EffectEdit onLocked =
                RemoveEffect(locked, kClip, ClipEffectKind::Blur);
            Check(!onLocked.operation &&
                      onLocked.refusal.find("verrouillée") != std::string::npos,
                  "a locked track's clips keep their effects: " +
                      onLocked.refusal);
        });

    Test("the mask rows set exact, reduced fractions the engine takes", [] {
        std::string error;
        const ClipMask fallback = DefaultClipMask();
        Check(ClipMaskIsValid(fallback, error) &&
                  fallback.shape == kClipMaskEllipse,
              "the default mask is a valid ellipse: " + error);
        Check(MaskControlPercent(fallback, MaskControl::Width) == 50.0f &&
                  MaskControlPercent(fallback, MaskControl::Feather) == 20.0f,
              "its rows read 50 % wide and 20 % soft");
        const ClipMask third =
            WithMaskControl(fallback, MaskControl::Width, 33.33f);
        Check(third.width.num == 333 && third.width.den == 1000 &&
                  third.height.num == 1 && third.height.den == 2,
              "a row writes a tenth of a percent, the others kept");
        const ClipMask half =
            WithMaskControl(fallback, MaskControl::Feather, 50.0f);
        Check(half.feather.num == 1 && half.feather.den == 2,
              "reduced: 50 % is 1/2");
        const ClipMask thin =
            WithMaskControl(fallback, MaskControl::Height, 0.0f);
        Check(thin.height.num == 1 && thin.height.den == 1000 &&
                  ClipMaskIsValid(thin, error),
              "a size never reaches 0, which the engine refuses");
        const ClipMask far =
            WithMaskControl(fallback, MaskControl::CenterX, -500.0f);
        Check(far.center_x.num == -1 && far.center_x.den == 1 &&
                  ClipMaskIsValid(far, error),
              "a centre stops at the engine's bound");
        Check(MaskControls().size() == 5, "five rows: centre, size, softness");
    });

    // IE7 -- carried is not graded: a stage at its neutral is there, and
    // changes nothing.
    Test("a stage at its neutral is carried, and changes nothing", [] {
        ColorGradeContext context;
        context.as_shot_kelvin = 5600;
        const auto stage = [](const char* type,
                              std::map<std::string, EffectParamValue> params) {
            ClipEffect effect;
            effect.type = type;
            effect.params = std::move(params);
            return effect;
        };
        const std::vector<std::pair<ClipEffect, bool>> cases = {
            {stage("color.exposure", {}), false},
            {stage("color.exposure", {{"amount", {0, 1}}}), false},
            {stage("color.exposure", {{"amount", {1, 1000}}}), true},
            {stage("color.contrast", {{"pivot", {1, 3}}}), false},
            {stage("color.contrast", {{"amount", {1, 4}}}), true},
            {stage("color.saturation", {{"amount", {-1, 2}}}), true},
            {stage("color.temperature", {}), false},
            {stage("color.temperature", {{"kelvin", {5600, 1}}}), false},
            {stage("color.temperature", {{"kelvin", {3200, 1}}}), true},
            {stage("color.hue", {{"degrees", {360, 1}}}), false},
            {stage("color.hue", {{"degrees", {30, 1}}}), true},
            {stage("color.wheels", {}), false},
            {stage("color.wheels", {{"lift_r", {0, 1}}}), false},
            {stage("color.wheels", {{"gain_master", {1, 10}}}), true},
            {stage("color.curves", {}), false},
            {stage("color.curves", {{"master_x0", {0, 1}},
                                    {"master_y0", {0, 1}},
                                    {"master_x1", {1, 2}},
                                    {"master_y1", {3, 5}},
                                    {"master_x2", {1, 1}},
                                    {"master_y2", {1, 1}}}),
             true},
            {stage("color.hue_curves", {}), false},
            {stage("color.lut", {{"amount", {1, 1}}}), false},
        };
        for (const auto& [effect, changes] : cases) {
            std::string params;
            for (const auto& [name, value] : effect.params)
                params += " " + name + "=" + std::to_string(value.num) + "/" +
                          std::to_string(value.den);
            Check(ColorStageChangesPicture(effect, context) == changes,
                  effect.type + params +
                      (changes ? " changes the picture" : " changes nothing"));
        }
        Check(
            !ColorStackChangesPicture(
                {cases[0].first, cases[11].first, cases[14].first}, context) &&
                ColorStackChangesPicture({cases[0].first, cases[2].first},
                                         context),
            "a stack changes the picture when one of its stages does");

        // On a clip: the white balance its media was shot at is neutral.
        Document document = Fixture();
        LibraryMedia media;
        media.id = kSource;
        media.path = "A.MP4";
        media.white_balance_kelvin = 3200;
        document.library = {media};
        DocumentClip& clip = document.sequence.tracks[0].clips[0];
        Check(!ClipGradeChangesPicture(document, clip),
              "a clip without stages is not graded");
        clip.effects = {stage("color.temperature", {{"kelvin", {3200, 1}}})};
        Check(!ClipGradeChangesPicture(document, clip),
              "a white balance at the media's as-shot value is no grade");
        clip.effects = {stage("color.temperature", {{"kelvin", {5600, 1}}})};
        Check(ClipGradeChangesPicture(document, clip), "one away from it is");
    });

    Test("Composition shows what the renderer applies", [] {
        Document document = Fixture();
        const DocumentTrack& video = document.sequence.tracks[0];
        const DocumentClip& picture = video.clips[0];
        const CompositionRows rows = CompositionRowsFor(picture, &video);
        Check(rows.opacity && rows.framing,
              "a media's picture: its opacity and its framing");
        DocumentClip motion = picture;
        motion.source_id.clear();
        motion.composition_id = "01K90000000000000000000040";
        const CompositionRows motionRows = CompositionRowsFor(motion, &video);
        Check(motionRows.opacity && !motionRows.framing,
              "a motion clip: its opacity, which the export applies, and no "
              "framing, which it is laid out without");
        DocumentTrack sound = video;
        sound.kind = "audio";
        const CompositionRows soundRows = CompositionRowsFor(picture, &sound);
        DocumentTrack captions = video;
        captions.kind = "caption";
        DocumentClip carton = picture;
        carton.caption_group_id = "01K90000000000000000000050";
        const CompositionRows cartonRows =
            CompositionRowsFor(carton, &captions);
        Check(!soundRows.opacity && !soundRows.framing && !cartonRows.opacity &&
                  !cartonRows.framing,
              "a sound and a carton: neither");
        Check(ClipTakesGrade(document, picture, &video) &&
                  !ClipTakesGrade(document, motion, &video) &&
                  !ClipTakesGrade(document, picture, &sound),
              "a media's picture takes a grade; a motion clip and a sound "
              "do not");
        LibraryMedia graphic;
        graphic.id = kSource;
        graphic.path = "A.MP4";
        graphic.color_input.graphics = true;
        document.library = {graphic};
        Check(ClipTakesGrade(document, picture, &video),
              "a graphic takes one without colour management");
        document.color_management.enabled = true;
        Check(!ClipTakesGrade(document, picture, &video),
              "and none under it, where it is placed as authored");
    });

    if (failures == 0) std::cout << "carried_effects: all checks passed\n";
    return failures == 0 ? 0 : 1;
}
