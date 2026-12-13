#include "EffectsLibrary.h"

#include "ClipSpeed.h"
#include "MotionClip.h"
#include "TransitionRender.h"
#include "Ulid.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <numeric>

namespace ui::effects {

const std::vector<Effect>& Catalog() {
    static const std::vector<Effect> kCatalog = {
        {"cross_dissolve", "Fondu enchaîné", Category::VideoTransition,
         kTransitionCrossDissolve, "#000000",
         "Le plan suivant apparaît sur le précédent"},
        {"dip_to_black", "Fondu au noir", Category::VideoTransition,
         kTransitionDipToColor, "#000000",
         "Un passage par le noir ; au bord d’une piste, une ouverture ou "
         "une fermeture"},
        {"dip_to_white", "Fondu au blanc", Category::VideoTransition,
         kTransitionDipToColor, "#ffffff",
         "Un passage par le blanc ; au bord d’une piste, une ouverture ou "
         "une fermeture"},
        {"cross_fade", "Fondu croisé +3 dB", Category::AudioTransition,
         kTransitionCrossFade, "#000000",
         "Le son suivant monte pendant que le précédent descend, à "
         "puissance constante"},
        // EF3 -- the blur, its strength set in the Inspector.
        {"gaussian_blur", "Flou gaussien", Category::VideoEffect, "", "",
         "Floute l’image du plan ; l’intensité se règle dans l’Inspecteur "
         "(Flou)"},
        // IE4 -- what the engine already did without a button.
        {"mask", "Masque", Category::VideoEffect, "", "",
         "Découpe l’image du plan dans une forme (ellipse ou rectangle) ; "
         "les pistes du dessous se voient autour"},
        {"person_matte", "Détourage", Category::VideoEffect, "", "",
         "Garde les personnes du plan, image par image (Vision, sur ce Mac) ; "
         "le premier calcul d’un rush prend un moment"},
        {"stabilize", "Stabilisation", Category::VideoEffect, "", "",
         "Retire le tremblement d’un plan tenu à la main : des clés de "
         "cadrage (translation seule), lues dans le rush"},
        {"color_correction", "Correction colorimétrique", Category::Grade, "",
         "",
         "Exposition, contraste, saturation, température, teinte, hautes "
         "lumières, ombres"},
        {"color_wheels", "Roues", Category::Grade, "", "",
         "Lift, gamma, gain et offset, avec leurs curseurs par canal"},
        {"color_curves", "Courbes", Category::Grade, "", "",
         "Courbes maître, rouge, vert et bleu"},
        {"hue_curves", "Courbes de teinte", Category::Grade, "", "",
         "Teinte, saturation ou luminance lues selon la teinte, la "
         "luminance ou la saturation"},
    };
    return kCatalog;
}

const Effect* FindEffect(const std::string& id) {
    for (const Effect& effect : Catalog())
        if (id == effect.id) return &effect;
    return nullptr;
}

const char* CategoryTitle(Category category) {
    switch (category) {
        case Category::VideoTransition:
            return "Transitions vidéo";
        case Category::AudioTransition:
            return "Transitions audio";
        case Category::VideoEffect:
            return "Effets vidéo";
        case Category::Grade:
            return "Étalonnage";
    }
    return "";
}

bool IsClipEffect(const Effect& effect) {
    return effect.category == Category::VideoEffect ||
           effect.category == Category::Grade;
}

std::optional<ClipEffectKind> EffectKindOf(const Effect& effect) {
    const std::string id = effect.id;
    if (id == "gaussian_blur") return ClipEffectKind::Blur;
    if (id == "mask") return ClipEffectKind::Mask;
    if (id == "person_matte") return ClipEffectKind::PersonMatte;
    if (id == "color_correction") return ClipEffectKind::ColorCorrection;
    if (id == "color_wheels") return ClipEffectKind::Wheels;
    if (id == "color_curves") return ClipEffectKind::Curves;
    if (id == "hue_curves") return ClipEffectKind::HueCurves;
    return std::nullopt;
}

const Effect* EffectAdding(ClipEffectKind kind) {
    for (const Effect& effect : Catalog())
        if (EffectKindOf(effect) == kind) return &effect;
    return nullptr;
}

EffectParamValue DefaultClipBlur(const DocumentSequence& sequence) {
    const int64_t side = std::min(sequence.width, sequence.height);
    if (side <= 0) return {10, 1};
    int64_t num = side;
    int64_t den = 108;
    const int64_t common = std::gcd(num, den);
    num /= common;
    den /= common;
    // Never past the bound Document::Validate holds.
    if (num > static_cast<int64_t>(kMaxClipBlur) * den)
        return {kMaxClipBlur, 1};
    return {static_cast<int32_t>(num), static_cast<int32_t>(den)};
}

const char* CategoryTrackKind(Category category) {
    return category == Category::AudioTransition ? "audio" : "video";
}

namespace {

bool IsDip(const Effect& effect) {
    return std::string(effect.transition_type) == kTransitionDipToColor;
}

int64_t Frames(const RationalTime& time, const MediaRate& rate) {
    return time.to_frames(rate.num, rate.den);
}

bool AnimatesFraming(const DocumentClip& clip) {
    for (const ClipParameterAnimation& entry : clip.animation)
        if (entry.parameter != ClipAnimatedParameter::Opacity) return true;
    return false;
}

// EF3 -- why a clip takes no blur, in the interface's French; empty when it
// does. The same refusals Document::Validate makes, said before the drop
// rather than after it. IE4 -- and those of every clip effect of the tab:
// Document::Validate's for the mask and the matte, SampleClipMotion's for
// the stabilisation, plus the one the two together would break (a blurred
// picture keeps one size, which stabilisation keys change).
std::string ClipEffectRefusal(const Document& document, const Effect& effect,
                              const DocumentTrack& track,
                              const DocumentClip& clip) {
    if (track.kind != "video")
        return "Un effet vidéo se pose sur un plan vidéo";
    if (track.locked) return "Cette piste est verrouillée";
    const std::string id = effect.id;
    if (id == "gaussian_blur") {
        if (IsMotionClip(clip))
            return "Un plan de motion se floute dans sa composition";
        if (AnimatesFraming(clip))
            return "Un plan dont le cadrage est animé ne prend pas de flou";
    } else if (id == "mask" || id == "person_matte") {
        if (IsMotionClip(clip))
            return "Un plan de motion dessine ses propres formes";
        if (id == "person_matte") {
            const LibraryMedia* media =
                document.FindLibraryMedia(clip.source_id);
            if (media != nullptr && media->color_input.graphics)
                return "Un graphisme n’a pas de personnes filmées à détourer";
        }
    } else if (effect.category == Category::Grade) {
        // ValidateMotionClip: a composition is drawn in display sRGB, which
        // no stage of the stack was tuned for. DEC31: a graphic under
        // colour management is placed as authored, and the export refuses
        // a grade on it.
        if (IsMotionClip(clip))
            return "Un plan de motion ne prend pas d’étalonnage : sa "
                   "composition se règle elle-même";
        if (document.color_management.enabled &&
            document.IsGraphicsMedia(clip.source_id))
            return "Un graphisme sous gestion couleur est posé tel quel : "
                   "il ne prend pas d’étalonnage";
    } else if (id == "stabilize") {
        if (IsMotionClip(clip) ||
            document.FindSource(clip.source_id) == nullptr)
            return "Ce plan n’a pas de rush où lire un mouvement";
        if (ClipHasSpeed(clip))
            return "Un plan dont la vitesse change ne se stabilise pas : "
                   "stabilisez-le avant de changer sa vitesse";
        if (clip.blur.num != 0)
            return "Un plan flouté garde un cadrage fixe : retirez le flou "
                   "pour le stabiliser";
        const DocumentSource* source = document.FindSource(clip.source_id);
        const MediaRate& rate = document.sequence.frame_rate;
        if (static_cast<int64_t>(source->rate.num) * rate.den !=
            static_cast<int64_t>(rate.num) * source->rate.den)
            return "Ce rush n’est pas à la cadence de la séquence : ses "
                   "images répétées se liraient comme des secousses";
    }
    return {};
}

}  // namespace

DropTarget ClipEffectTarget(const Document& document, const Effect& effect,
                            const Ulid& clipId) {
    DropTarget target;
    const DocumentClip* clip = document.FindClip(clipId);
    const DocumentTrack* track =
        clip != nullptr ? document.FindTrackForClip(clipId) : nullptr;
    if (!IsClipEffect(effect) || clip == nullptr || track == nullptr) {
        target.refusal = "Sélectionnez un plan vidéo";
        return target;
    }
    target.track_id = track->id;
    target.clip_id = clip->id;
    target.refusal = ClipEffectRefusal(document, effect, *track, *clip);
    target.valid = target.refusal.empty();
    return target;
}

DropTarget FindDropTarget(const Document& document, const Effect& effect,
                          const Ulid& trackId, const RationalTime& time) {
    DropTarget target;
    target.track_id = trackId;
    const DocumentTrack* track = document.FindTrack(trackId);
    // EF3 -- a clip effect: the clip under the pointer, the whole of it.
    if (IsClipEffect(effect)) {
        if (track == nullptr || track->kind != "video") {
            target.refusal = "Un effet vidéo se pose sur un plan vidéo";
            return target;
        }
        for (const DocumentClip& clip : track->clips) {
            if (clip.timeline_in <= time &&
                time < clip.timeline_in.add(clip.duration))
                return ClipEffectTarget(document, effect, clip.id);
        }
        target.refusal = "Déposez l’effet sur un plan";
        return target;
    }
    const bool audio = effect.category == Category::AudioTransition;
    if (track == nullptr || track->kind != CategoryTrackKind(effect.category)) {
        target.refusal = audio ? "Un fondu croisé se pose sur une piste son"
                               : "Une transition vidéo se pose sur une piste "
                                 "vidéo";
        return target;
    }
    if (track->locked) {
        target.refusal = "Cette piste est verrouillée";
        return target;
    }
    std::vector<const DocumentClip*> clips;
    for (const DocumentClip& clip : track->clips) clips.push_back(&clip);
    std::stable_sort(clips.begin(), clips.end(),
                     [](const DocumentClip* left, const DocumentClip* right) {
                         return left->timeline_in < right->timeline_in;
                     });
    size_t under = clips.size();
    for (size_t index = 0; index < clips.size(); ++index) {
        const RationalTime end =
            clips[index]->timeline_in.add(clips[index]->duration);
        if (clips[index]->timeline_in <= time && time < end) {
            under = index;
            break;
        }
    }
    if (under == clips.size()) {
        target.refusal = "Déposez la transition sur un plan, près du raccord";
        return target;
    }
    const DocumentClip& clip = *clips[under];
    const RationalTime end = clip.timeline_in.add(clip.duration);
    const RationalTime offset = time.sub(clip.timeline_in);
    if (offset.add(offset) < clip.duration) {
        target.cut = clip.timeline_in;
        target.right_clip_id = clip.id;
        if (under > 0 && clips[under - 1]->timeline_in.add(
                             clips[under - 1]->duration) == clip.timeline_in)
            target.left_clip_id = clips[under - 1]->id;
    } else {
        target.cut = end;
        target.left_clip_id = clip.id;
        if (under + 1 < clips.size() && clips[under + 1]->timeline_in == end)
            target.right_clip_id = clips[under + 1]->id;
    }
    if ((target.left_clip_id.empty() || target.right_clip_id.empty()) &&
        !IsDip(effect)) {
        target.refusal =
            "Rien de l’autre côté de ce raccord : seul un fondu au noir ou au "
            "blanc se pose au bord d’une piste";
        return target;
    }
    target.valid = true;
    return target;
}

namespace {

// IE4 -- a clip effect other than the blur, on a clip that takes it
// (ClipEffectRefusal). Each is refused on a clip that already carries it,
// as the blur is, so that a second drop neither stacks nor resets what a
// hand set: the Inspector is where it changes. A clip takes one mask, so
// the shape and the matte refuse each other.
DropEdit ClipEffectEdit(const Effect& effect, const DocumentClip& clip) {
    DropEdit edit;
    const std::string id = effect.id;
    const std::string title = effect.title;
    if (id == "stabilize") {
        edit.analysis = DropAnalysis::Stabilization;
        edit.summary = title + " · lecture du mouvement du plan";
        return edit;
    }
    const std::optional<ClipEffectKind> kind = EffectKindOf(effect);
    if (!kind) {
        edit.refusal = "Effet inconnu";
        return edit;
    }
    if (CarriesEffect(clip, *kind)) {
        edit.refusal =
            "Ce plan porte déjà cet effet : réglez-le dans "
            "l’Inspecteur (" +
            title + ")";
        return edit;
    }
    if (*kind == ClipEffectKind::Mask) {
        if (CarriesEffect(clip, ClipEffectKind::PersonMatte)) {
            edit.refusal =
                "Ce plan est détouré : un plan prend un seul masque, retirez "
                "le détourage d’abord";
            return edit;
        }
        edit.operation = SetClipMaskOperation{clip.id, DefaultClipMask()};
        edit.summary = title + " · ellipse au centre de l’image";
        return edit;
    }
    if (*kind == ClipEffectKind::PersonMatte) {
        if (CarriesEffect(clip, ClipEffectKind::Mask)) {
            edit.refusal =
                "Ce plan a un masque : un plan prend un seul masque, "
                "retirez-le d’abord";
            return edit;
        }
        ClipMask mask;
        mask.shape = kClipMaskPerson;
        edit.operation = SetClipMaskOperation{clip.id, mask};
        edit.analysis = DropAnalysis::PersonMatte;
        edit.summary = title + " · les personnes du plan";
        return edit;
    }
    if (IsGradeEffect(*kind)) {
        SetClipEffectsOperation operation;
        operation.clip_id = clip.id;
        operation.effects = WithGradeEffect(clip.effects, *kind);
        edit.operation = std::move(operation);
        edit.summary = title + " · ajouté au plan, à régler dans l’Inspecteur";
        return edit;
    }
    edit.refusal = "Effet inconnu";
    return edit;
}

}  // namespace

DropPreview PreviewDrop(const Document& document, const Effect& effect,
                        const DropTarget& target) {
    DropPreview preview;
    if (!target.valid) {
        preview.line = target.refusal;
        return preview;
    }
    const DropEdit edit = EditForDrop(document, effect, target);
    preview.accepted =
        edit.operation.has_value() || edit.analysis != DropAnalysis::None;
    preview.line = preview.accepted
                       ? std::string(effect.title) +
                             (IsClipEffect(effect)
                                  ? " · relâchez pour le poser sur ce plan"
                                  : " · relâchez pour le poser sur ce "
                                    "raccord")
                       : edit.refusal;
    return preview;
}

AnalysedSource AnalysedSourceOf(const DocumentClip& clip) {
    return {clip.source_id, clip.source_in, clip.duration};
}

DropEdit EditAfterAnalysis(const Document& document, const Effect& effect,
                           const Ulid& clipId, const AnalysedSource& read,
                           const std::vector<StabilizationSample>& motion) {
    DropEdit edit;
    const DropTarget target = ClipEffectTarget(document, effect, clipId);
    if (!target.valid) {
        edit.refusal = std::string(effect.title) + " : " + target.refusal;
        return edit;
    }
    const std::string id = effect.id;
    const DocumentClip* clip = document.FindClip(clipId);
    const bool sameRush = clip != nullptr && clip->source_id == read.source_id;
    const bool sameStretch = sameRush && clip->source_in == read.source_in &&
                             clip->duration == read.duration;
    if (!sameRush || (id == "stabilize" && !sameStretch)) {
        edit.refusal = std::string(effect.title) +
                       " : le plan a changé pendant la lecture (glissé, "
                       "raccourci ou remplacé), redéposez l’effet";
        return edit;
    }
    if (id == "person_matte") {
        edit = EditForDrop(document, effect, target);
        edit.analysis = DropAnalysis::None;
        return edit;
    }
    if (id != "stabilize") {
        edit.refusal = "Effet sans analyse";
        return edit;
    }
    std::vector<Operation> operations;
    StabilizationResult result;
    bool modeChanged = false;
    std::string error;
    if (!BuildStabilizationOperations(
            document, clipId, motion, StabilizationSettings{}, std::nullopt,
            GenerateUlid, operations, result, modeChanged, error)) {
        edit.refusal = "Stabilisation impossible : " + error;
        return edit;
    }
    edit.operation = BatchOperation{"stabilisation", std::move(operations)};
    char line[160];
    std::snprintf(line, sizeof(line),
                  "Stabilisation · tremblement de %.1f px ramené à %.1f px, "
                  "zoom %.3f",
                  result.shake_before_rms, result.shake_after_rms,
                  static_cast<double>(result.scale.num) / result.scale.den);
    edit.summary = line;
    return edit;
}

DropEdit EditForDrop(const Document& document, const Effect& effect,
                     const DropTarget& target) {
    DropEdit edit;
    if (!target.valid) {
        edit.refusal = target.refusal;
        return edit;
    }
    const std::string title = effect.title;
    if (IsClipEffect(effect) && std::string(effect.id) != "gaussian_blur") {
        const DocumentClip* clip = document.FindClip(target.clip_id);
        if (clip == nullptr) {
            edit.refusal = "Ce plan n’existe plus";
            return edit;
        }
        return ClipEffectEdit(effect, *clip);
    }
    // EF3 -- the blur on the clip. A second drop does not stack a second
    // blur, nor put the first back to the default under the hand that set
    // it: the Inspector is where a blur changes.
    if (IsClipEffect(effect)) {
        const DocumentClip* clip = document.FindClip(target.clip_id);
        if (clip == nullptr) {
            edit.refusal = "Ce plan n’existe plus";
            return edit;
        }
        if (clip->blur.num != 0) {
            edit.refusal =
                "Ce plan est déjà flouté : réglez son flou dans l’Inspecteur";
            return edit;
        }
        const EffectParamValue blur = DefaultClipBlur(document.sequence);
        edit.operation = SetClipBlurOperation{clip->id, blur};
        char amount[32];
        std::snprintf(amount, sizeof(amount), "%.3g",
                      static_cast<double>(blur.num) / blur.den);
        edit.summary = title + " · " + amount + " px";
        return edit;
    }
    for (const DocumentTransition& existing : document.sequence.transitions) {
        if (existing.track_id != target.track_id ||
            existing.left_clip_id != target.left_clip_id ||
            existing.right_clip_id != target.right_clip_id)
            continue;
        if (existing.type == effect.transition_type &&
            existing.color == effect.color) {
            edit.refusal = "Ce raccord a déjà un " + title;
            return edit;
        }
        edit.operation = UpdateTransitionOperation{
            existing.id, effect.transition_type, existing.duration,
            existing.alignment, effect.color};
        edit.summary = title + " · remplace la transition du raccord";
        return edit;
    }

    const MediaRate rate = document.sequence.frame_rate;
    const DocumentClip* left = target.left_clip_id.empty()
                                   ? nullptr
                                   : document.FindClip(target.left_clip_id);
    const DocumentClip* right = target.right_clip_id.empty()
                                    ? nullptr
                                    : document.FindClip(target.right_clip_id);
    // One second, Resolve's default, in whole frames.
    const int64_t second = std::max<int64_t>(
        2, (static_cast<int64_t>(rate.num) + rate.den / 2) / rate.den);
    DocumentTransition transition;
    transition.track_id = target.track_id;
    transition.left_clip_id = target.left_clip_id;
    transition.right_clip_id = target.right_clip_id;
    transition.type = effect.transition_type;
    transition.color = effect.color;
    int64_t frames = 0;
    if (!IsDip(effect)) {
        if (left == nullptr || right == nullptr) {
            edit.refusal = "Ce raccord n’a pas deux plans";
            return edit;
        }
        if (ClipHasSpeed(*left) || ClipHasSpeed(*right)) {
            edit.refusal =
                "Un plan dont la vitesse change ne prend pas de " + title;
            return edit;
        }
        // The frames each side holds past the cut: what the transition
        // reads (TransitionRender.h).
        const std::optional<DocumentSource> leftSource =
            ClipSource(document, *left);
        if (!leftSource) {
            edit.refusal = "Le média du plan sortant est introuvable";
            return edit;
        }
        const int64_t leftHandle = Frames(
            leftSource->duration.sub(left->source_in.add(left->duration)),
            rate);
        const int64_t rightHandle = Frames(right->source_in, rate);
        const int64_t half = std::min({second / 2, leftHandle, rightHandle});
        if (half < 1) {
            edit.refusal =
                "Il manque des images de chaque côté du raccord "
                "pour ce fondu";
            return edit;
        }
        frames = half * 2;
    } else if (left != nullptr && right != nullptr) {
        // A dip reads no handle; it stays on the two clips it covers.
        const int64_t half = std::min({second / 2, Frames(left->duration, rate),
                                       Frames(right->duration, rate)});
        frames = half * 2;
    } else {
        const DocumentClip* covered = left != nullptr ? left : right;
        if (covered == nullptr) {
            edit.refusal = "Ce raccord n’a pas de plan";
            return edit;
        }
        frames = std::min(second, Frames(covered->duration, rate));
        transition.alignment = left == nullptr ? TransitionAlignment::StartAtCut
                                               : TransitionAlignment::EndAtCut;
    }
    if (frames < 1) {
        edit.refusal = "Le plan est trop court pour ce fondu";
        return edit;
    }
    transition.duration = RationalTime{frames * rate.den, rate.num};
    edit.operation = AddTransitionOperation{transition};
    edit.summary = title + " · " + std::to_string(frames) + " images";
    return edit;
}

}  // namespace ui::effects
