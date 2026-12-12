#include "ClipAttributePaste.h"

#include "ClipGradeCopy.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace {

struct AttributeName {
    ClipAttribute attribute;
    const char* name;
};

constexpr AttributeName kAttributeNames[] = {
    {ClipAttribute::Framing, "framing"},
    {ClipAttribute::Opacity, "opacity"},
    {ClipAttribute::Blur, "blur"},
    {ClipAttribute::Mask, "mask"},
    {ClipAttribute::Animation, "animation"},
    {ClipAttribute::Grade, "grade"},
    {ClipAttribute::Gain, "gain"},
    {ClipAttribute::Fades, "fades"},
    {ClipAttribute::Speed, "speed"},
};

// Two exact fractions alike, whatever their terms: 1/2 and 2/4 are one
// value. The document stores them reduced; a copy need not be.
bool SameValue(const EffectParamValue& left, const EffectParamValue& right) {
    return static_cast<__int128>(left.num) * right.den ==
           static_cast<__int128>(right.num) * left.den;
}

bool SameTime(const RationalTime& left, const RationalTime& right) {
    return left.compare(right) == 0;
}

bool SameFraming(const ClipFraming& left, const ClipFraming& right) {
    return left.mode == right.mode && SameValue(left.scale, right.scale) &&
           SameValue(left.position_x, right.position_x) &&
           SameValue(left.position_y, right.position_y) &&
           SameValue(left.crop_left, right.crop_left) &&
           SameValue(left.crop_right, right.crop_right) &&
           SameValue(left.crop_top, right.crop_top) &&
           SameValue(left.crop_bottom, right.crop_bottom);
}

bool SameMask(const ClipMask& leftMask, const ClipMask& rightMask) {
    const ClipMask left = ReduceClipMask(leftMask);
    const ClipMask right = ReduceClipMask(rightMask);
    return left.shape == right.shape && left.inverted == right.inverted &&
           SameValue(left.center_x, right.center_x) &&
           SameValue(left.center_y, right.center_y) &&
           SameValue(left.width, right.width) &&
           SameValue(left.height, right.height) &&
           SameValue(left.feather, right.feather);
}

// Keys alike: the same times, values and curves. Ids do not count, as a
// grade's do not (ClipGradeCopy.cc): what the picture does is the same.
bool SameKeys(const std::vector<ClipKeyframe>& left,
              const std::vector<ClipKeyframe>& right) {
    if (left.size() != right.size()) return false;
    for (size_t index = 0; index < left.size(); ++index) {
        const ClipKeyframe& a = left[index];
        const ClipKeyframe& b = right[index];
        if (!SameTime(a.time, b.time) || !SameValue(a.value, b.value) ||
            a.interpolation != b.interpolation ||
            !SameValue(a.easing_x1, b.easing_x1) ||
            !SameValue(a.easing_y1, b.easing_y1) ||
            !SameValue(a.easing_x2, b.easing_x2) ||
            !SameValue(a.easing_y2, b.easing_y2))
            return false;
    }
    return true;
}

bool SameAnimation(const std::vector<ClipParameterAnimation>& left,
                   const std::vector<ClipParameterAnimation>& right) {
    if (left.size() != right.size()) return false;
    for (size_t index = 0; index < left.size(); ++index) {
        if (left[index].parameter != right[index].parameter ||
            !SameKeys(left[index].keyframes, right[index].keyframes))
            return false;
    }
    return true;
}

// Floor of numerator / denominator, denominator positive, for negative
// numerators too: a key before the clip's head stays before it.
__int128 FloorDivide(__int128 numerator, __int128 denominator) {
    __int128 quotient = numerator / denominator;
    if (numerator % denominator != 0 && numerator < 0) --quotient;
    return quotient;
}

// The keys of a clip `from` long, for a clip `to` long. Copied as they are,
// so at the same distance from the head, unless `stretch`: then the
// source's first frame maps to the target's first and its last frame to the
// target's last -- frame f goes to f * (B - 1) / (A - 1), A and B the two
// lengths in frames -- so a fade that ends on the source's last frame ends
// on the target's, rather than one frame past it once shrunk (frames run
// 0 to N - 1; a key past them shapes the curve but is never shown). Each
// lands on the nearest frame of `rate` (ties go later): a key belongs to
// the frame it is shown on (ClipKeyframeFrame), and a stretched one between
// two frames would only be harder to find in the Inspector. A key landing
// on the frame of the key before it gives way to it, since times must
// strictly increase. A one-frame source has nothing to stretch.
std::vector<ClipKeyframe> RetimedKeys(const std::vector<ClipKeyframe>& keys,
                                      const RationalTime& from,
                                      const RationalTime& to,
                                      const MediaRate& rate, bool stretch) {
    if (!stretch || keys.empty() || from.value <= 0 || from.rate <= 0 ||
        to.rate <= 0 || rate.num <= 0 || rate.den <= 0 || SameTime(from, to))
        return keys;
    // A frames = aN / aD, B frames = bN / bD.
    const __int128 aN = static_cast<__int128>(from.value) * rate.num;
    const __int128 aD = static_cast<__int128>(from.rate) * rate.den;
    const __int128 bN = static_cast<__int128>(to.value) * rate.num;
    const __int128 bD = static_cast<__int128>(to.rate) * rate.den;
    if (aN - aD <= 0 || bN - bD < 0) return keys;
    std::vector<ClipKeyframe> retimed;
    retimed.reserve(keys.size());
    for (const ClipKeyframe& key : keys) {
        // f = t * num / den frames; f * (B - 1) / (A - 1).
        const __int128 numerator =
            static_cast<__int128>(key.time.value) * rate.num * (bN - bD) * aD;
        const __int128 denominator =
            static_cast<__int128>(key.time.rate) * rate.den * bD * (aN - aD);
        const __int128 frame =
            FloorDivide(2 * numerator + denominator, 2 * denominator);
        ClipKeyframe moved = key;
        moved.time =
            RationalTime(static_cast<int64_t>(frame) * rate.den, rate.num);
        if (!retimed.empty() && !(retimed.back().time < moved.time)) continue;
        retimed.push_back(std::move(moved));
    }
    return retimed;
}

std::vector<ClipParameterAnimation> RetimedAnimation(
    const std::vector<ClipParameterAnimation>& animation,
    const RationalTime& from, const RationalTime& to, const MediaRate& rate,
    bool stretch) {
    std::vector<ClipParameterAnimation> retimed = animation;
    for (ClipParameterAnimation& entry : retimed)
        entry.keyframes = RetimedKeys(entry.keyframes, from, to, rate, stretch);
    return retimed;
}

bool Overlaps(const DocumentClip& left, const DocumentClip& right) {
    return left.timeline_in < right.timeline_in.add(right.duration) &&
           right.timeline_in < left.timeline_in.add(left.duration);
}

// The first clip of `clip`'s link group, on a track of `kind`, that
// overlaps it: the other half of an A/V pair at its place. Overlap rather
// than the same span, so that a J or an L cut still pairs.
const DocumentClip* LinkedAtPlace(const Document& document,
                                  const DocumentClip& clip,
                                  const std::string& kind) {
    if (clip.link_group_id.empty()) return nullptr;
    for (const DocumentTrack& track : document.sequence.tracks) {
        if (track.kind != kind) continue;
        for (const DocumentClip& member : track.clips) {
            if (member.id != clip.id &&
                member.link_group_id == clip.link_group_id &&
                Overlaps(member, clip))
                return &member;
        }
    }
    return nullptr;
}

// The rank of `trackId` among the audio tracks, by index, as the window's
// clipboard counts it (kind_ordinal): 0 for A1.
size_t AudioTrackRank(const Document& document, const Ulid& trackId) {
    std::vector<const DocumentTrack*> tracks;
    for (const DocumentTrack& track : document.sequence.tracks)
        if (track.kind == "audio") tracks.push_back(&track);
    std::stable_sort(tracks.begin(), tracks.end(),
                     [](const DocumentTrack* left, const DocumentTrack* right) {
                         return left->index < right->index;
                     });
    for (size_t rank = 0; rank < tracks.size(); ++rank)
        if (tracks[rank]->id == trackId) return rank;
    return 0;
}

// Every clip of `clip`'s link group on an audio track that overlaps it,
// with its track's rank: a synced shot has two, the camera's and the
// recorder's.
std::vector<ClipAttributeSound> LinkedSoundsAtPlace(const Document& document,
                                                    const DocumentClip& clip) {
    std::vector<ClipAttributeSound> sounds;
    if (clip.link_group_id.empty()) return sounds;
    for (const DocumentTrack& track : document.sequence.tracks) {
        if (track.kind != "audio") continue;
        for (const DocumentClip& member : track.clips) {
            if (member.id != clip.id &&
                member.link_group_id == clip.link_group_id &&
                Overlaps(member, clip))
                sounds.push_back({member, AudioTrackRank(document, track.id)});
        }
    }
    std::stable_sort(
        sounds.begin(), sounds.end(),
        [](const ClipAttributeSound& left, const ClipAttributeSound& right) {
            return left.audio_track < right.audio_track;
        });
    return sounds;
}

bool OneOf(const std::vector<ClipAttribute>& attributes,
           ClipAttribute attribute) {
    return std::find(attributes.begin(), attributes.end(), attribute) !=
           attributes.end();
}

void Record(std::vector<ClipAttributePaste::Clip>& list, const Ulid& clipId,
            ClipAttribute attribute) {
    auto found = std::find_if(list.begin(), list.end(),
                              [&](const ClipAttributePaste::Clip& item) {
                                  return item.clip_id == clipId;
                              });
    if (found == list.end()) {
        list.push_back({clipId, {}});
        found = std::prev(list.end());
    }
    found->attributes.push_back(attribute);
}

// One attribute of one clip; a sound attribute names the source's sound it
// takes, by its place in `ClipAttributeSource::sounds`.
struct Unit {
    Ulid clip_id;
    ClipAttribute attribute = ClipAttribute::Framing;
    size_t sound = 0;
};

// A unit not yet in, with what refused it last.
struct PendingUnit {
    Unit unit;
    std::string refusal;
};

// The operation that gives `unit.clip_id`, as `scratch` holds it now, the
// source's attribute: none when it already holds it. False, with why, when
// the attribute cannot go there whatever the other attributes do; a refusal
// that may depend on them is the operation's, met when it is tried.
bool BuildUnit(const Document& scratch, const ClipAttributeSource& source,
               const Unit& unit, const ClipAttributePasteOptions& options,
               std::optional<Operation>& operation, std::string& reason) {
    operation.reset();
    const DocumentClip* target = scratch.FindClip(unit.clip_id);
    if (target == nullptr) {
        reason = "the clip is gone";
        return false;
    }
    const MediaRate& rate = scratch.sequence.frame_rate;
    const DocumentClip* picture = source.picture ? &*source.picture : nullptr;
    const DocumentClip* sound = unit.sound < source.sounds.size()
                                    ? &source.sounds[unit.sound].clip
                                    : nullptr;
    if (ClipAttributeIsSound(unit.attribute) && sound == nullptr) {
        reason = "the clip copied has no sound for it";
        return false;
    }
    switch (unit.attribute) {
        case ClipAttribute::Framing:
            if (!SameFraming(target->framing, picture->framing))
                operation = SetClipFramingOperation{
                    {ClipFramingAssignment{target->id, picture->framing}}};
            return true;
        case ClipAttribute::Opacity:
            if (!SameValue(target->opacity, picture->opacity))
                operation =
                    SetClipOpacityOperation{target->id, picture->opacity};
            return true;
        case ClipAttribute::Blur:
            if (!SameValue(target->blur, picture->blur))
                operation = SetClipBlurOperation{target->id, picture->blur};
            return true;
        case ClipAttribute::Mask:
            if (picture->mask.shape == kClipMaskPerson &&
                options.media_has_person_matte &&
                !options.media_has_person_matte(target->source_id)) {
                reason =
                    "its media has no person matte yet: "
                    "analyze_person_matte computes it";
                return false;
            }
            if (!SameMask(target->mask, picture->mask))
                operation = SetClipMaskOperation{target->id, picture->mask};
            return true;
        case ClipAttribute::Animation: {
            std::vector<ClipParameterAnimation> animation = RetimedAnimation(
                picture->animation, picture->duration, target->duration, rate,
                options.stretch_keyframes);
            if (!SameAnimation(target->animation, animation))
                operation = SetClipAnimationOperation{{ClipAnimationAssignment{
                    target->id, std::move(animation)}}};
            return true;
        }
        case ClipAttribute::Grade: {
            ClipGradePaste grade;
            if (!BuildClipGradePasteOfStack(scratch, picture->effects,
                                            {target->id}, grade, reason))
                return false;
            if (!grade.skipped.empty()) {
                reason = grade.skipped.front().reason;
                return false;
            }
            operation = std::move(grade.operation);
            return true;
        }
        case ClipAttribute::Gain:
            if (!SameValue(target->audio_gain_db, sound->audio_gain_db))
                operation = SetClipAudioOperation{
                    target->id, sound->audio_gain_db, target->audio_fade_in,
                    target->audio_fade_out};
            return true;
        case ClipAttribute::Fades:
            if (target->duration < sound->audio_fade_in ||
                target->duration < sound->audio_fade_out) {
                reason = "the fades are longer than the clip";
                return false;
            }
            // Issue #398 -- a fade is its length and its curve.
            if (!SameTime(target->audio_fade_in, sound->audio_fade_in) ||
                !SameTime(target->audio_fade_out, sound->audio_fade_out) ||
                target->audio_fade_in_curve != sound->audio_fade_in_curve ||
                target->audio_fade_out_curve != sound->audio_fade_out_curve)
                operation = SetClipAudioOperation{target->id,
                                                  target->audio_gain_db,
                                                  sound->audio_fade_in,
                                                  sound->audio_fade_out,
                                                  sound->audio_fade_in_curve,
                                                  sound->audio_fade_out_curve};
            return true;
        case ClipAttribute::Speed: {
            const DocumentClip& from =
                picture != nullptr ? *picture : source.sounds.front().clip;
            std::vector<ClipKeyframe> ramp =
                RetimedKeys(from.speed_ramp, from.duration, target->duration,
                            rate, options.stretch_keyframes);
            if (!SameValue(target->speed, from.speed) ||
                !SameKeys(target->speed_ramp, ramp))
                operation = SetClipSpeedOperation{target->id, from.speed,
                                                  std::move(ramp)};
            return true;
        }
    }
    reason = "unknown attribute";
    return false;
}

}  // namespace

const std::vector<ClipAttribute>& AllClipAttributes() {
    static const std::vector<ClipAttribute> all = [] {
        std::vector<ClipAttribute> list;
        for (const AttributeName& entry : kAttributeNames)
            list.push_back(entry.attribute);
        return list;
    }();
    return all;
}

std::vector<ClipAttribute> DefaultClipAttributes() {
    std::vector<ClipAttribute> attributes;
    for (ClipAttribute attribute : AllClipAttributes())
        if (attribute != ClipAttribute::Speed) attributes.push_back(attribute);
    return attributes;
}

const char* ClipAttributeName(ClipAttribute attribute) {
    for (const AttributeName& entry : kAttributeNames)
        if (entry.attribute == attribute) return entry.name;
    return "";
}

bool ParseClipAttributeName(const std::string& name, ClipAttribute& attribute) {
    for (const AttributeName& entry : kAttributeNames) {
        if (name == entry.name) {
            attribute = entry.attribute;
            return true;
        }
    }
    return false;
}

bool ClipAttributeIsSound(ClipAttribute attribute) {
    return attribute == ClipAttribute::Gain ||
           attribute == ClipAttribute::Fades;
}

bool ClipAttributeSourceOf(const Document& document, const Ulid& clipId,
                           ClipAttributeSource& source, std::string& error) {
    source = ClipAttributeSource{};
    error.clear();
    const DocumentClip* clip = document.FindClip(clipId);
    const DocumentTrack* track =
        clip != nullptr ? document.FindTrackForClip(clipId) : nullptr;
    if (clip == nullptr || track == nullptr) {
        error = "unknown clip_id '" + clipId + "'";
        return false;
    }
    if (track->kind == "video") {
        source.picture = *clip;
        source.sounds = LinkedSoundsAtPlace(document, *clip);
        return true;
    }
    if (track->kind == "audio") {
        source.sounds = {{*clip, AudioTrackRank(document, track->id)}};
        if (const DocumentClip* linked =
                LinkedAtPlace(document, *clip, "video"))
            source.picture = *linked;
        return true;
    }
    error = "clip '" + clipId + "' is on a " + track->kind +
            " track, which carries none of the attributes a paste copies";
    return false;
}

bool ClipAttributeSourceOfCopies(const std::vector<ClipAttributeCopy>& copies,
                                 ClipAttributeSource& source,
                                 std::string& error) {
    source = ClipAttributeSource{};
    error.clear();
    for (const ClipAttributeCopy& copy : copies) {
        if (copy.track_kind == "video") {
            source.picture = copy.clip;
            break;
        }
    }
    for (const ClipAttributeCopy& copy : copies) {
        if (copy.track_kind != "audio") continue;
        if (!source.picture) {
            source.sounds = {{copy.clip, copy.kind_ordinal}};
            break;
        }
        if (!copy.clip.link_group_id.empty() &&
            copy.clip.link_group_id == source.picture->link_group_id &&
            Overlaps(copy.clip, *source.picture))
            source.sounds.push_back({copy.clip, copy.kind_ordinal});
    }
    std::stable_sort(
        source.sounds.begin(), source.sounds.end(),
        [](const ClipAttributeSound& left, const ClipAttributeSound& right) {
            return left.audio_track < right.audio_track;
        });
    if (!source.picture && source.sounds.empty()) {
        error = "no clip of a video or an audio track was copied";
        return false;
    }
    return true;
}

std::string ClipAttributeSourceRefusal(const Document& document,
                                       const ClipAttributeSource& source,
                                       ClipAttribute attribute) {
    const DocumentClip* picture = source.picture ? &*source.picture : nullptr;
    switch (attribute) {
        case ClipAttribute::Framing:
        case ClipAttribute::Blur:
        case ClipAttribute::Mask:
            if (picture == nullptr) return "the clip copied has no picture";
            if (IsMotionClip(*picture))
                return "a motion clip has no framing, blur or mask of its "
                       "own: its composition draws them";
            if (!picture->caption_group_id.empty())
                return "a carton has no framing, blur or mask";
            return std::string();
        case ClipAttribute::Opacity:
        case ClipAttribute::Animation:
            return picture == nullptr ? "the clip copied has no picture"
                                      : std::string();
        case ClipAttribute::Grade:
            // ClipGradeRefusal's terms; the clip is a video track's by
            // construction, and a copy may no longer be in the document.
            if (picture == nullptr) return "the clip copied has no picture";
            if (IsMotionClip(*picture))
                return "a motion clip is drawn by the engine and carries no "
                       "grade";
            if (document.color_management.enabled &&
                document.IsGraphicsMedia(picture->source_id))
                return "its media is a graphic: under colour management it "
                       "is placed as authored and takes no grade";
            return std::string();
        case ClipAttribute::Gain:
        case ClipAttribute::Fades:
            return !source.sounds.empty()
                       ? std::string()
                       : "the clip copied has no sound linked to it";
        case ClipAttribute::Speed: {
            const DocumentClip* from =
                picture != nullptr
                    ? picture
                    : (!source.sounds.empty() ? &source.sounds.front().clip
                                              : nullptr);
            if (from == nullptr) return "the clip copied has no picture";
            if (IsMotionClip(*from))
                return "a motion clip's speed is its composition's";
            return std::string();
        }
    }
    return "unknown attribute";
}

bool BuildClipAttributePaste(const Document& document,
                             const ClipAttributeSource& source,
                             const std::vector<Ulid>& clipIds,
                             const ClipAttributePasteOptions& options,
                             ClipAttributePaste& paste, std::string& error) {
    paste = ClipAttributePaste{};
    error.clear();
    if (clipIds.empty()) {
        error = "name the clips to paste the attributes onto";
        return false;
    }
    if (options.attributes.empty()) {
        error = "name the attributes to paste";
        return false;
    }
    for (size_t index = 0; index < options.attributes.size(); ++index) {
        const ClipAttribute attribute = options.attributes[index];
        if (std::find(
                options.attributes.begin(),
                options.attributes.begin() + static_cast<std::ptrdiff_t>(index),
                attribute) !=
            options.attributes.begin() + static_cast<std::ptrdiff_t>(index)) {
            error = std::string("attribute '") + ClipAttributeName(attribute) +
                    "' is named twice";
            return false;
        }
        const std::string refusal =
            ClipAttributeSourceRefusal(document, source, attribute);
        if (!refusal.empty()) {
            error = std::string("no ") + ClipAttributeName(attribute) +
                    " to copy: " + refusal;
            return false;
        }
    }
    for (const Ulid& clipId : clipIds) {
        if (document.FindClip(clipId) == nullptr) {
            error = "unknown clip_id '" + clipId + "'";
            return false;
        }
    }

    // Each attribute is tried on this copy, in turn; what applies here is
    // what the step will apply, in the same order, on the same document.
    Document scratch = document;  // document view, not an edit
    std::vector<Operation> steps;
    std::vector<Ulid> reached;
    // Refused as soon as the step passes the bound, rather than after every
    // clip of a long selection has been tried on a copy of the document.
    const auto tooMany = [&] {
        if (steps.size() <= kMaxBatchOperations) return false;
        error = "the paste changes more than " +
                std::to_string(kMaxBatchOperations) +
                " settings, and one undo step holds at most " +
                std::to_string(kMaxBatchOperations) +
                ": paste onto fewer clips at a time";
        paste = ClipAttributePaste{};
        return true;
    };
    for (const Ulid& clipId : clipIds) {
        if (std::find(reached.begin(), reached.end(), clipId) != reached.end())
            continue;
        // The target: the clip named, and the clips linked to it at its
        // place, a video clip before its sounds whichever was named.
        const DocumentClip* named = document.FindClip(clipId);
        std::vector<const DocumentClip*> place{named};
        if (!named->link_group_id.empty()) {
            for (const DocumentTrack& track : document.sequence.tracks) {
                for (const DocumentClip& member : track.clips) {
                    if (member.id != named->id &&
                        member.link_group_id == named->link_group_id &&
                        Overlaps(member, *named))
                        place.push_back(&member);
                }
            }
        }
        std::vector<const DocumentClip*> pictures;
        std::vector<const DocumentClip*> sounds;
        for (const DocumentClip* member : place) {
            if (std::find(reached.begin(), reached.end(), member->id) !=
                reached.end())
                continue;
            reached.push_back(member->id);
            const DocumentTrack* track = document.FindTrackForClip(member->id);
            if (track != nullptr && track->kind == "video")
                pictures.push_back(member);
            else if (track != nullptr && track->kind == "audio")
                sounds.push_back(member);
        }

        std::vector<Unit> units;
        for (const DocumentClip* picture : pictures)
            for (ClipAttribute attribute : AllClipAttributes())
                if (OneOf(options.attributes, attribute) &&
                    attribute != ClipAttribute::Speed &&
                    !ClipAttributeIsSound(attribute))
                    units.push_back({picture->id, attribute});
        // Each sound takes the source's sound on its track's rank, or the
        // only one when both sides hold one.
        for (const DocumentClip* sound : sounds) {
            std::optional<size_t> from;
            const DocumentTrack* track = document.FindTrackForClip(sound->id);
            const size_t rank =
                track != nullptr ? AudioTrackRank(document, track->id) : 0;
            if (source.sounds.size() == 1 && sounds.size() == 1) {
                from = 0;
            } else {
                for (size_t index = 0; index < source.sounds.size(); ++index)
                    if (source.sounds[index].audio_track == rank) {
                        from = index;
                        break;
                    }
            }
            for (ClipAttribute attribute : AllClipAttributes()) {
                if (!OneOf(options.attributes, attribute) ||
                    !ClipAttributeIsSound(attribute))
                    continue;
                if (from)
                    units.push_back({sound->id, attribute, *from});
                else
                    paste.skipped.push_back(
                        {sound->id, attribute,
                         "the clip copied has no sound on A" +
                             std::to_string(rank + 1) +
                             ", the track of this one"});
            }
        }
        // Speed once per target: its link group follows it.
        const DocumentClip* primary =
            !pictures.empty() ? pictures.front()
                              : (!sounds.empty() ? sounds.front() : nullptr);
        if (primary != nullptr &&
            OneOf(options.attributes, ClipAttribute::Speed))
            units.push_back({primary->id, ClipAttribute::Speed});
        // What the target has no side for is said once, on the clip named.
        for (ClipAttribute attribute : options.attributes) {
            const bool sound = ClipAttributeIsSound(attribute);
            const bool speed = attribute == ClipAttribute::Speed;
            if (speed ? primary == nullptr
                      : (sound ? sounds.empty() : pictures.empty())) {
                const DocumentTrack* track = document.FindTrackForClip(clipId);
                const std::string kind = track != nullptr ? track->kind : "";
                paste.skipped.push_back(
                    {clipId, attribute,
                     speed ? "a clip of a " + kind + " track has no speed"
                     : sound
                         ? "no sound: the clip is on a " + kind +
                               " track and no sound is linked to it there"
                         : "no picture: the clip is on a " + kind +
                               " track and no picture is linked to it there"});
            }
        }

        // Tried in turn; one the operations refuse is tried again once the
        // others are in, for as long as a pass adds one.
        const size_t stepsBefore = steps.size();
        std::vector<PendingUnit> pending;
        for (const Unit& unit : units) pending.push_back({unit, ""});
        bool progress = true;
        while (!pending.empty() && progress) {
            progress = false;
            std::vector<PendingUnit> refused;
            for (const PendingUnit& item : pending) {
                const Unit& unit = item.unit;
                std::optional<Operation> operation;
                std::string why;
                if (!BuildUnit(scratch, source, unit, options, operation,
                               why)) {
                    paste.skipped.push_back(
                        {unit.clip_id, unit.attribute, why});
                    continue;
                }
                if (!operation) {
                    Record(paste.unchanged, unit.clip_id, unit.attribute);
                    progress = true;
                    continue;
                }
                // A speed reaches the whole link group (ApplySetClipSpeed):
                // the members it changes are said as pasted too.
                std::vector<DocumentClip> group;
                const DocumentClip* target = scratch.FindClip(unit.clip_id);
                if (unit.attribute == ClipAttribute::Speed &&
                    target != nullptr && !target->link_group_id.empty())
                    for (const DocumentTrack& track : scratch.sequence.tracks)
                        for (const DocumentClip& member : track.clips)
                            if (member.id != unit.clip_id &&
                                member.link_group_id == target->link_group_id)
                                group.push_back(member);
                Operation trial = *operation;
                Operation inverse;
                EditError editError = EditError::None;
                std::string refusal;
                if (!ApplyOperation(scratch, trial, inverse, editError,
                                    refusal)) {
                    refused.push_back({unit, refusal});
                    continue;
                }
                steps.push_back(std::move(*operation));
                Record(paste.pasted, unit.clip_id, unit.attribute);
                for (const DocumentClip& before : group) {
                    const DocumentClip* after = scratch.FindClip(before.id);
                    if (after != nullptr &&
                        (!SameValue(after->speed, before.speed) ||
                         !SameKeys(after->speed_ramp, before.speed_ramp)))
                        Record(paste.pasted, before.id, unit.attribute);
                }
                progress = true;
            }
            pending = std::move(refused);
        }
        for (const PendingUnit& item : pending)
            paste.skipped.push_back(
                {item.unit.clip_id, item.unit.attribute, item.refusal});
        if (steps.size() > stepsBefore) ++paste.targets_pasted;
        if (tooMany()) return false;
    }

    if (steps.size() == 1) {
        paste.operation = std::move(steps.front());
    } else if (!steps.empty()) {
        paste.operation =
            Operation{BatchOperation{"coller les attributs", std::move(steps)}};
    }
    return true;
}
