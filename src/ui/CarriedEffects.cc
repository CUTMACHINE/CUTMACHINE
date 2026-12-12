#include "CarriedEffects.h"

#include "ColorEffects.h"
#include "InspectorGradeControls.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numeric>

namespace ui::effects {

namespace {

// The scalar stages of « Correction colorimétrique », in the panel's order
// (InspectorGradeControls.h, GradeControls).
const std::vector<std::string>& ColorCorrectionStages() {
    static const std::vector<std::string> kStages = {
        "color.exposure",   "color.contrast",    "color.saturation",
        "color.vibrance",   "color.temperature", "color.tint",
        "color.highlights", "color.shadows",     "color.hue",
    };
    return kStages;
}

// A tenth of a percent, the step a mask row commits at: 1/1000 of the
// picture, as the opacity's thousandth.
constexpr int32_t kMaskStep = 1000;

EffectParamValue MaskFraction(float percent) {
    const int64_t thousandths =
        static_cast<int64_t>(std::llround(static_cast<double>(percent) * 10.0));
    const int64_t common =
        std::gcd(thousandths < 0 ? -thousandths : thousandths,
                 static_cast<int64_t>(kMaskStep));
    if (common == 0) return {0, 1};
    return {static_cast<int32_t>(thousandths / common),
            static_cast<int32_t>(kMaskStep / common)};
}

float Percent(const EffectParamValue& value) {
    if (value.den <= 0) return 0.0f;
    return static_cast<float>(static_cast<double>(value.num) * 100.0 /
                              value.den);
}

}  // namespace

const std::vector<ClipEffectKind>& EffectOrder() {
    static const std::vector<ClipEffectKind> kOrder = {
        ClipEffectKind::Blur,
        ClipEffectKind::ResolveNode,
        ClipEffectKind::ColorCorrection,
        ClipEffectKind::Wheels,
        ClipEffectKind::Curves,
        ClipEffectKind::HueCurves,
        ClipEffectKind::Mask,
        ClipEffectKind::PersonMatte,
    };
    return kOrder;
}

std::optional<ClipEffectKind> GradeEffectOfStage(const std::string& type) {
    if (FindColorEffectRegistryEntry(type) == nullptr) return std::nullopt;
    if (type == "color.resolve_primaries") return ClipEffectKind::ResolveNode;
    if (type == "color.wheels") return ClipEffectKind::Wheels;
    if (type == "color.curves") return ClipEffectKind::Curves;
    if (type == "color.hue_curves") return ClipEffectKind::HueCurves;
    const auto& scalars = ColorCorrectionStages();
    if (std::find(scalars.begin(), scalars.end(), type) != scalars.end())
        return ClipEffectKind::ColorCorrection;
    return std::nullopt;
}

bool CarriesEffect(const DocumentClip& clip, ClipEffectKind kind) {
    switch (kind) {
        case ClipEffectKind::Blur:
            return clip.blur.num != 0;
        case ClipEffectKind::Mask:
            return clip.mask.shape == kClipMaskRectangle ||
                   clip.mask.shape == kClipMaskEllipse;
        case ClipEffectKind::PersonMatte:
            return clip.mask.shape == kClipMaskPerson;
        case ClipEffectKind::ResolveNode:
        case ClipEffectKind::ColorCorrection:
        case ClipEffectKind::Wheels:
        case ClipEffectKind::Curves:
        case ClipEffectKind::HueCurves:
            for (const ClipEffect& effect : clip.effects)
                if (GradeEffectOfStage(effect.type) == kind) return true;
            return false;
    }
    return false;
}

std::vector<ClipEffectKind> CarriedEffects(const DocumentClip& clip) {
    std::vector<ClipEffectKind> carried;
    for (const ClipEffectKind kind : EffectOrder())
        if (CarriesEffect(clip, kind)) carried.push_back(kind);
    return carried;
}

const char* ClipEffectTitle(ClipEffectKind kind) {
    switch (kind) {
        case ClipEffectKind::Blur:
            return "Flou gaussien";
        case ClipEffectKind::ResolveNode:
            return "Nœud Resolve";
        case ClipEffectKind::ColorCorrection:
            return "Correction colorimétrique";
        case ClipEffectKind::Wheels:
            return "Roues (lift, gamma, gain, offset)";
        case ClipEffectKind::Curves:
            return "Courbes";
        case ClipEffectKind::HueCurves:
            return "Courbes de teinte";
        case ClipEffectKind::Mask:
            return "Masque";
        case ClipEffectKind::PersonMatte:
            return "Détourage";
    }
    return "";
}

bool IsGradeEffect(ClipEffectKind kind) {
    switch (kind) {
        case ClipEffectKind::ResolveNode:
        case ClipEffectKind::ColorCorrection:
        case ClipEffectKind::Wheels:
        case ClipEffectKind::Curves:
        case ClipEffectKind::HueCurves:
            return true;
        case ClipEffectKind::Blur:
        case ClipEffectKind::Mask:
        case ClipEffectKind::PersonMatte:
            return false;
    }
    return false;
}

std::string GradeEffectStageType(ClipEffectKind kind) {
    switch (kind) {
        case ClipEffectKind::ColorCorrection:
            return ColorCorrectionStages().front();
        case ClipEffectKind::Wheels:
            return "color.wheels";
        case ClipEffectKind::Curves:
            return "color.curves";
        case ClipEffectKind::HueCurves:
            return "color.hue_curves";
        case ClipEffectKind::Blur:
        case ClipEffectKind::ResolveNode:
        case ClipEffectKind::Mask:
        case ClipEffectKind::PersonMatte:
            return {};
    }
    return {};
}

std::vector<ClipEffect> WithGradeEffect(const std::vector<ClipEffect>& effects,
                                        ClipEffectKind kind) {
    std::vector<ClipEffect> added = effects;
    const std::string type = GradeEffectStageType(kind);
    if (!type.empty()) ui::inspector::AddGradeStage(added, type);
    return added;
}

std::vector<ClipEffect> WithoutGradeEffect(
    const std::vector<ClipEffect>& effects, ClipEffectKind kind) {
    std::vector<ClipEffect> kept;
    for (const ClipEffect& effect : effects)
        if (GradeEffectOfStage(effect.type) != kind) kept.push_back(effect);
    return kept;
}

bool InspectorShowsEffect(ClipEffectKind kind,
                          const std::vector<ClipEffectKind>& carried,
                          bool colorPage) {
    if (std::find(carried.begin(), carried.end(), kind) != carried.end())
        return true;
    return colorPage && IsGradeEffect(kind) &&
           kind != ClipEffectKind::ResolveNode;
}

CompositionRows CompositionRowsFor(const DocumentClip& clip,
                                   const DocumentTrack* track) {
    CompositionRows rows;
    const bool picture = track != nullptr && track->kind == "video" &&
                         clip.caption_group_id.empty();
    rows.opacity = picture;
    rows.framing = picture && ui::inspector::CanFrameClip(clip, track);
    return rows;
}

bool ClipTakesGrade(const Document& document, const DocumentClip& clip,
                    const DocumentTrack* track) {
    if (track == nullptr || track->kind != "video" || IsMotionClip(clip) ||
        !clip.caption_group_id.empty())
        return false;
    return !(document.color_management.enabled &&
             document.IsGraphicsMedia(clip.source_id));
}

EffectEdit RemoveEffect(const Document& document, const Ulid& clipId,
                        ClipEffectKind kind) {
    EffectEdit edit;
    const DocumentClip* clip = document.FindClip(clipId);
    const DocumentTrack* track =
        clip != nullptr ? document.FindTrackForClip(clipId) : nullptr;
    if (clip == nullptr || track == nullptr) {
        edit.refusal = "Ce plan n’existe plus";
        return edit;
    }
    const std::string title = ClipEffectTitle(kind);
    if (!CarriesEffect(*clip, kind)) {
        edit.refusal = "Ce plan ne porte pas cet effet : " + title;
        return edit;
    }
    if (track->locked) {
        edit.refusal = "Cette piste est verrouillée";
        return edit;
    }
    switch (kind) {
        case ClipEffectKind::Blur:
            edit.operation = SetClipBlurOperation{clip->id, {0, 1}};
            break;
        case ClipEffectKind::Mask:
        case ClipEffectKind::PersonMatte:
            edit.operation = SetClipMaskOperation{clip->id, ClipMask{}};
            break;
        case ClipEffectKind::ResolveNode:
        case ClipEffectKind::ColorCorrection:
        case ClipEffectKind::Wheels:
        case ClipEffectKind::Curves:
        case ClipEffectKind::HueCurves: {
            SetClipEffectsOperation operation;
            operation.clip_id = clip->id;
            operation.effects = WithoutGradeEffect(clip->effects, kind);
            edit.operation = std::move(operation);
            break;
        }
    }
    edit.summary = "Retiré du plan : " + title;
    return edit;
}

ClipMask DefaultClipMask() {
    ClipMask mask;
    mask.shape = kClipMaskEllipse;
    mask.center_x = {1, 2};
    mask.center_y = {1, 2};
    mask.width = {1, 2};
    mask.height = {1, 2};
    mask.feather = {1, 5};
    return mask;
}

const std::vector<MaskControlSpec>& MaskControls() {
    static const std::vector<MaskControlSpec> kControls = {
        {MaskControl::CenterX, "Centre X", 0.0f, 100.0f,
         "Le centre de la forme, en % de la largeur de l’image depuis la "
         "gauche"},
        {MaskControl::CenterY, "Centre Y", 0.0f, 100.0f,
         "Le centre de la forme, en % de la hauteur de l’image depuis le "
         "haut"},
        {MaskControl::Width, "Largeur", 1.0f, 200.0f,
         "La largeur de la forme, en % de celle de l’image"},
        {MaskControl::Height, "Hauteur", 1.0f, 200.0f,
         "La hauteur de la forme, en % de celle de l’image"},
        {MaskControl::Feather, "Adoucissement", 0.0f, 100.0f,
         "Le bord adouci vers l’intérieur, en % du chemin vers le centre"},
    };
    return kControls;
}

float MaskControlPercent(const ClipMask& mask, MaskControl control) {
    switch (control) {
        case MaskControl::CenterX:
            return Percent(mask.center_x);
        case MaskControl::CenterY:
            return Percent(mask.center_y);
        case MaskControl::Width:
            return Percent(mask.width);
        case MaskControl::Height:
            return Percent(mask.height);
        case MaskControl::Feather:
            return Percent(mask.feather);
    }
    return 0.0f;
}

ClipMask WithMaskControl(ClipMask mask, MaskControl control, float percent) {
    if (!std::isfinite(percent)) return mask;
    switch (control) {
        case MaskControl::CenterX:
            mask.center_x = MaskFraction(std::clamp(percent, -100.0f, 200.0f));
            break;
        case MaskControl::CenterY:
            mask.center_y = MaskFraction(std::clamp(percent, -100.0f, 200.0f));
            break;
        case MaskControl::Width:
            mask.width = MaskFraction(std::clamp(percent, 0.1f, 400.0f));
            break;
        case MaskControl::Height:
            mask.height = MaskFraction(std::clamp(percent, 0.1f, 400.0f));
            break;
        case MaskControl::Feather:
            mask.feather = MaskFraction(std::clamp(percent, 0.0f, 100.0f));
            break;
    }
    return mask;
}

}  // namespace ui::effects
