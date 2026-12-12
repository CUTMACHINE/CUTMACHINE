// OR4 -- docs/roadmap/DONNEES-2026-10.md. A montage checked against a named
// policy: what the policy reads as, how the end of the film is composed
// frame by frame, and the verdict on file measures handed in. Portable: no
// AppKit, no Metal, and FFmpeg is never run here (the file is measured in
// the MCP and CLI suites).

#include "TimelineCheck.h"

#include "Json.h"
#include "MotionTemplates.h"
#include "ShotPrint.h"
#include "TransitionRender.h"

#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "TestSupport.h"

namespace {

using mcp_json::Value;

const Ulid kSource = "01KA0000000000000000000001";
const Ulid kPictureTrack = "01KA0000000000000000000002";
const Ulid kSoundTrack = "01KA0000000000000000000003";
const Ulid kFirst = "01KA0000000000000000000004";
const Ulid kSecond = "01KA0000000000000000000005";
const Ulid kFirstSound = "01KA0000000000000000000006";
const Ulid kSecondSound = "01KA0000000000000000000007";
const Ulid kLink = "01KA0000000000000000000008";
const Ulid kSequence = "01KA0000000000000000000009";
const Ulid kTransition = "01KA000000000000000000000A";

// An interview cut in two: two 100-frame shots of one rush on V1, their
// sound under them on A1, all four in one link group, in sync. A film of
// 200 frames at 25 i/s.
Document Interview() {
    Document document;
    document.sequence.id = kSequence;
    document.sequence.frame_rate = MediaRate{25, 1};
    DocumentSource source;
    source.id = kSource;
    source.path = "itw.mov";
    source.rate = MediaRate{25, 1};
    source.duration = RationalTime(1000, 25);
    document.sources.push_back(source);

    DocumentTrack picture;
    picture.id = kPictureTrack;
    picture.kind = "video";
    picture.index = 0;
    DocumentClip first;
    first.id = kFirst;
    first.source_id = kSource;
    first.source_in = RationalTime(100, 25);
    first.duration = RationalTime(100, 25);
    first.timeline_in = RationalTime(0, 25);
    first.link_group_id = kLink;
    DocumentClip second = first;
    second.id = kSecond;
    second.source_in = RationalTime(400, 25);
    second.timeline_in = RationalTime(100, 25);
    picture.clips = {first, second};

    DocumentTrack sound;
    sound.id = kSoundTrack;
    sound.kind = "audio";
    sound.index = 1;
    DocumentClip firstSound = first;
    firstSound.id = kFirstSound;
    DocumentClip secondSound = second;
    secondSound.id = kSecondSound;
    sound.clips = {firstSound, secondSound};

    document.sequence.tracks = {picture, sound};
    return document;
}

// GF8 -- a 1:1 declined from a 9:16: one 3840x2160 rush filled into a
// 1080x1080 sequence on V1 for 50 frames, at `positionX`.
const Ulid kWideSource = "01KA00000000000000000000W1";
const Ulid kWideClip = "01KA00000000000000000000W2";
const Ulid kWideTrack = "01KA00000000000000000000W3";
const Ulid kInsetClip = "01KA00000000000000000000W4";
const Ulid kInsetTrack = "01KA00000000000000000000W5";

Document Declined(EffectParamValue positionX,
                  FramingMode mode = FramingMode::Fill) {
    Document document;
    document.sequence.id = kSequence;
    document.sequence.frame_rate = MediaRate{25, 1};
    document.sequence.width = 1080;
    document.sequence.height = 1080;
    DocumentSource source;
    source.id = kWideSource;
    source.path = "wide.mov";
    source.rate = MediaRate{25, 1};
    source.duration = RationalTime(500, 25);
    document.sources.push_back(source);
    LibraryMedia media;
    media.id = kWideSource;
    media.path = "wide.mov";
    media.filename = "wide.mov";
    media.rate = MediaRate{25, 1};
    media.duration = RationalTime(500, 25);
    media.width = 3840;
    media.height = 2160;
    media.metadata_complete = true;
    document.library.push_back(media);
    DocumentTrack picture;
    picture.id = kWideTrack;
    picture.kind = "video";
    picture.index = 0;
    DocumentClip clip;
    clip.id = kWideClip;
    clip.source_id = kWideSource;
    clip.source_in = RationalTime(0, 25);
    clip.duration = RationalTime(50, 25);
    clip.timeline_in = RationalTime(0, 25);
    clip.framing.mode = mode;
    clip.framing.position_x = positionX;
    picture.clips = {clip};
    document.sequence.tracks = {picture};
    return document;
}

// GF8 -- `document` with one more media (`width` x `height`, its pixel
// format, probed or not) played by `clipId` over the whole film on a new
// track above the others.
void AddTopPicture(Document& document, const Ulid& mediaId, const Ulid& clipId,
                   const Ulid& trackId, int32_t width, int32_t height,
                   const std::string& pixelFormat, bool probed = true) {
    DocumentSource source;
    source.id = mediaId;
    source.path = mediaId + ".mov";
    source.rate = MediaRate{25, 1};
    source.duration = RationalTime(500, 25);
    document.sources.push_back(source);
    LibraryMedia media;
    media.id = mediaId;
    media.path = source.path;
    media.filename = source.path;
    media.rate = MediaRate{25, 1};
    media.duration = RationalTime(500, 25);
    media.width = width;
    media.height = height;
    media.pixel_format = pixelFormat;
    media.metadata_complete = probed;
    document.library.push_back(media);
    DocumentClip clip;
    clip.id = clipId;
    clip.source_id = mediaId;
    clip.source_in = RationalTime(0, 25);
    clip.duration = RationalTime(50, 25);
    clip.timeline_in = RationalTime(0, 25);
    DocumentTrack track;
    track.id = trackId;
    track.kind = "video";
    track.index = static_cast<int32_t>(document.sequence.tracks.size());
    track.clips = {clip};
    document.sequence.tracks.push_back(track);
}

const TimelineCheckResult* Find(const TimelineCheckReport& report,
                                const std::string& name) {
    for (const TimelineCheckResult& check : report.checks) {
        if (check.name == name) {
            return &check;
        }
    }
    return nullptr;
}

TimelineCheckStatus StatusOf(const TimelineCheckReport& report,
                             const std::string& name) {
    const TimelineCheckResult* check = Find(report, name);
    if (check == nullptr) {
        throw std::runtime_error("no check " + name);
    }
    return check->status;
}

TimelineCheckReport Run(const Document& document,
                        const TimelinePolicy& policy = TimelinePolicy{},
                        const TimelineFileMeasures* file = nullptr) {
    TimelineCheckReport report;
    std::string error;
    if (!CheckTimeline(document, policy, file, report, error)) {
        throw std::runtime_error("CheckTimeline refused: " + error);
    }
    return report;
}

TimelinePolicy Parse(const std::string& json) {
    Value value;
    std::string error;
    if (!Value::Parse(json, value, error)) {
        throw std::runtime_error("bad test JSON: " + error);
    }
    TimelinePolicy policy;
    if (!ParseTimelinePolicy(value, policy, error)) {
        throw std::runtime_error("policy refused: " + error);
    }
    return policy;
}

std::string Refusal(const std::string& json) {
    Value value;
    std::string error;
    if (!Value::Parse(json, value, error)) {
        return "bad test JSON";
    }
    TimelinePolicy policy;
    return ParseTimelinePolicy(value, policy, error) ? std::string() : error;
}

DocumentTransition Closing(int64_t frames, const std::string& color) {
    DocumentTransition transition;
    transition.id = kTransition;
    transition.track_id = kPictureTrack;
    transition.left_clip_id = kSecond;
    transition.type = kTransitionDipToColor;
    transition.color = color;
    transition.duration = RationalTime(frames, 25);
    transition.alignment = TransitionAlignment::EndAtCut;
    return transition;
}

// DEC6 -- docs/roadmap/MOTION-BIBLIOTHEQUE-2026-10.md. A brand's charter,
// as the library would give it: blue and white, one font, captions.
MotionKitInfo BlueCharter() {
    MotionKitInfo kit;
    std::string error;
    if (!ParseMotionKit(
            "bleu",
            R"({"format":"brand-kit.v1","description":"Charte bleue.",)"
            R"("props":{"accent":"#0000FF","texte":"#FFFFFF",)"
            R"("fond":"#0000FF","police":"Avenir Next"},)"
            R"("captions":{"font_family":"Avenir Next","font_size":64,)"
            R"("color":"#FFFFFF","background_color":"#0000FF@0.8"}})",
            kit, error)) {
        throw std::runtime_error("charter refused: " + error);
    }
    return kit;
}

const Ulid kCaptionTrack = "01KA000000000000000000000B";
const Ulid kCarton = "01KA000000000000000000000C";
const Ulid kStyle = "01KA000000000000000000000D";
const Ulid kTitleTrack = "01KA000000000000000000000E";
const Ulid kTitle = "01KA000000000000000000000F";
const Ulid kComposition = "01KA000000000000000000000G";

// The interview with a carton in the charter's caption style and a card
// over its first two seconds: a blue fill, a white title in Avenir Next, a
// box that fades from blue to white (the mixes are nobody's choice), and a
// red box the instance hides.
Document Branded() {
    Document document = Interview();
    CaptionStyle style;
    style.id = kStyle;
    style.font_family = "Avenir Next";
    style.font_size = 64;
    style.color = "#FFFFFF";
    style.background_color = "#0000FF@0.8";
    document.sequence.caption_styles = {style};
    DocumentTrack captions;
    captions.id = kCaptionTrack;
    captions.kind = "caption";
    captions.index = 2;
    DocumentClip carton;
    carton.id = kCarton;
    carton.timeline_in = RationalTime(0, 25);
    carton.duration = RationalTime(50, 25);
    carton.caption_group_id = kStyle;
    carton.caption_text = "Bonjour";
    captions.clips = {carton};
    DocumentTrack titles;
    titles.id = kTitleTrack;
    titles.kind = "video";
    titles.index = 3;
    DocumentClip title;
    title.id = kTitle;
    title.composition_id = kComposition;
    title.source_in = RationalTime(0, 25);
    title.timeline_in = RationalTime(0, 25);
    title.duration = RationalTime(50, 25);
    titles.clips = {title};
    document.sequence.tracks.push_back(captions);
    document.sequence.tracks.push_back(titles);
    DocumentComposition composition;
    composition.id = kComposition;
    composition.name = "carton";
    std::string error;
    if (!Value::Parse(
            R"({"width":1080,"height":1920,"fps":25,"duration":50,)"
            R"("props":{"fond":{"type":"color","default":"#0000FF"},)"
            R"("texte":{"type":"color","default":"#FFFFFF"},)"
            R"("police":{"type":"text","default":"Avenir Next"},)"
            R"("alerte":{"type":"bool","default":false}},)"
            R"("root":{"type":"fill","style":{"backgroundColor":)"
            R"({"prop":"fond"}},"children":[)"
            R"({"type":"text","id":"titre","content":"Titre","style":)"
            R"({"fontFamily":{"prop":"police"},"color":{"prop":"texte"}}},)"
            R"({"type":"box","id":"fondu","animate":{"backgroundColor":)"
            R"({"interpolate":{"frames":[0,10],)"
            R"("values":["#0000FF","#FFFFFF"]}}}},)"
            R"({"type":"box","id":"alerte","visible":{"prop":"alerte"},)"
            R"("style":{"backgroundColor":"#FF0000"}}]}})",
            composition.definition, error)) {
        throw std::runtime_error("bad composition JSON: " + error);
    }
    document.compositions = {composition};
    return document;
}

TimelinePolicy WithCharter() {
    TimelinePolicy policy = Parse(R"({"kit":"bleu"})");
    policy.kit = BlueCharter();
    return policy;
}

// GF1 to GF5 -- docs/roadmap/GARDE-FOUS-2026-11.md.
const Ulid kCutawayTrack = "01KA00000000000000000000GA";
const Ulid kCutawaySource = "01KA00000000000000000000GB";
const Ulid kOtherCutawaySource = "01KA00000000000000000000GC";
const Ulid kCutaway = "01KA00000000000000000000GD";
const Ulid kOtherCutaway = "01KA00000000000000000000GE";

DocumentSource CutawaySource(const Ulid& id) {
    DocumentSource source;
    source.id = id;
    source.path = id + ".mov";
    source.rate = MediaRate{25, 1};
    source.duration = RationalTime(500, 25);
    return source;
}

// The interview with two cutaways over it on V2, at [first, firstEnd) and
// [second, secondEnd) of the film, the second from `secondSource`.
Document WithCutaways(int64_t first, int64_t firstEnd, int64_t second,
                      int64_t secondEnd,
                      const Ulid& secondSource = kOtherCutawaySource) {
    Document document = Interview();
    document.sources.push_back(CutawaySource(kCutawaySource));
    if (secondSource != kCutawaySource) {
        document.sources.push_back(CutawaySource(secondSource));
    }
    DocumentTrack cutaways;
    cutaways.id = kCutawayTrack;
    cutaways.kind = "video";
    cutaways.index = 2;
    DocumentClip a;
    a.id = kCutaway;
    a.source_id = kCutawaySource;
    a.source_in = RationalTime(10, 25);
    a.duration = RationalTime(firstEnd - first, 25);
    a.timeline_in = RationalTime(first, 25);
    DocumentClip b;
    b.id = kOtherCutaway;
    b.source_id = secondSource;
    b.source_in = RationalTime(200, 25);
    b.duration = RationalTime(secondEnd - second, 25);
    b.timeline_in = RationalTime(second, 25);
    cutaways.clips = {a, b};
    document.sequence.tracks.push_back(cutaways);
    return document;
}

TimelineWord Word(const std::string& text, int64_t start, int64_t end,
                  int64_t timelineFrame, bool voiced = true) {
    TimelineWord word;
    word.text = text;
    word.start_frame = start;
    word.end_frame = end;
    word.timeline_frame = timelineFrame;
    word.voiced = voiced;
    return word;
}

// The words of the interview's two sound clips, as ResolveTimelineWords
// would give them: "bonjour" in the first, "merci" in the second, whose
// source frames [lastStart, lastEnd) the caller chooses.
TimelineContentMeasures InterviewWords(int64_t lastStart = 450,
                                       int64_t lastEnd = 480) {
    TimelineContentMeasures content;
    content.words_measured = true;
    TimelineClipWords first;
    first.clip_id = kFirstSound;
    first.track_id = kSoundTrack;
    first.source_id = kSource;
    first.checked = true;
    first.timeline_in_frame = 0;
    first.timeline_end_frame = 100;
    first.source_in_frame = 100;
    first.source_end_frame = 200;
    first.words = {Word("bonjour", 120, 140, 20)};
    TimelineClipWords second = first;
    second.clip_id = kSecondSound;
    second.timeline_in_frame = 100;
    second.timeline_end_frame = 200;
    second.source_in_frame = 400;
    second.source_end_frame = 500;
    second.words = {Word("merci", lastStart, lastEnd, 100 + lastStart - 400)};
    content.words = {first, second};
    return content;
}

TimelineCheckReport RunWith(const Document& document,
                            const TimelinePolicy& policy,
                            const TimelineContentMeasures* content) {
    TimelineCheckReport report;
    std::string error;
    if (!CheckTimeline(document, policy, nullptr, report, error, content)) {
        throw std::runtime_error("CheckTimeline refused: " + error);
    }
    return report;
}

// A printer for the tests: the "picture" a renderer hands it is a source
// id, and each source has the print the test gave it.
std::map<std::string, std::vector<float>>& FakePrints() {
    static std::map<std::string, std::vector<float>> prints;
    return prints;
}

bool FakePrinter(const std::string& encoded, std::vector<float>& print,
                 std::string& name, std::string& error) {
    name = "fake-print";
    const auto found = FakePrints().find(encoded);
    if (found == FakePrints().end()) {
        error = "no print for '" + encoded + "'";
        return false;
    }
    print = found->second;
    return true;
}

TimelineContentMeasures PrintedShots(const Document& document) {
    TimelineContentMeasures content;
    std::string error;
    const ShotFrameRenderer render = [](const TimelineVisibleShot& shot,
                                        std::string& encoded, std::string&) {
        encoded = shot.source_id;
        return true;
    };
    SetShotPrinter(&FakePrinter);
    const bool measured =
        MeasureTimelineShots(document, render, content, error);
    SetShotPrinter(nullptr);
    if (!measured) throw std::runtime_error("shots not listed: " + error);
    return content;
}

// RT2 -- docs/roadmap/RETOURS-2026-12.md. WithCutaways with its two cutaway
// rushes in the library, 1920x1080, so their windows can be found.
Document WithMeasurableCutaways(int64_t first, int64_t firstEnd, int64_t second,
                                int64_t secondEnd) {
    Document document = WithCutaways(first, firstEnd, second, secondEnd);
    for (const Ulid& id : {kCutawaySource, kOtherCutawaySource}) {
        LibraryMedia media;
        media.id = id;
        media.path = id + ".mov";
        media.filename = id + ".mov";
        media.width = 1920;
        media.height = 1080;
        media.rate = MediaRate{25, 1};
        media.duration = RationalTime(500, 25);
        document.library.push_back(media);
    }
    return document;
}

// A whole analysis of a 20 s rush on a 4 samples/s grid, still and sharp,
// the camera panning over the samples [panFirst, panEnd).
ShotQualityReport CutawayReport(const Ulid& id, int64_t panFirst = 0,
                                int64_t panEnd = 0) {
    ShotQualityReport report;
    report.media_id = id;
    report.samples_per_second = 4;
    report.analysis_width = 384;
    report.analysis_height = 216;
    report.has_global_motion = true;
    report.median_sharpness = 1000;
    for (int64_t index = 0; index < 80; ++index) {
        ShotQualitySample sample;
        sample.time = {index, 4};
        sample.sharpness = 1000;
        sample.motion_blocks = index == 0 ? 0 : 9;
        sample.translation_x =
            index >= panFirst && index < panEnd ? 100000 : 2000;
        report.samples.push_back(sample);
    }
    report.end_sample = 80;
    return report;
}

TimelineContentMeasures CutawayCaches(
    std::map<Ulid, ShotQualityReport> reports) {
    TimelineContentMeasures content;
    content.shot_quality_read = true;
    content.shot_quality = std::move(reports);
    return content;
}

}  // namespace

int main() {
    Test("an unmeasured delivery cannot yield a complete verdict", [] {
        TimelineFileMeasures file;
        file.final_frames_black.assign(25, false);
        const auto incomplete = Run(Interview(), TimelinePolicy{}, &file);
        Check(incomplete.Passed() && !incomplete.Complete() &&
                  StatusOf(incomplete, "delivery_format") ==
                      TimelineCheckStatus::NotRun,
              "missing delivery measurements remain incomplete");
        file.delivery.measured = true;
        file.delivery.issues = {"dimensions"};
        const auto wrong = Run(Interview(), TimelinePolicy{}, &file);
        Check(!wrong.Passed() && StatusOf(wrong, "delivery_format") ==
                                     TimelineCheckStatus::Failed,
              "a measured wrong file fails even with clean document checks");
    });
    Test("DEC6: a policy names a charter by its library name", [] {
        const TimelinePolicy policy = Parse(R"({"kit":"bleu"})");
        Check(
            policy.kit_name == "bleu" && policy.name == "custom" && !policy.kit,
            "the name is read, the charter is the caller's to look up");
        Check(Refusal(R"({"kit":"../bleu"})")
                      .find("'policy.kit' must be the name of a charter") !=
                  std::string::npos,
              "a path is not a charter's name");
        TimelineCheckReport report;
        std::string error;
        Check(
            !CheckTimeline(Interview(), policy, nullptr, report, error) &&
                error.find("was not looked up") != std::string::npos,
            "a name left unresolved is refused, never judged empty: " + error);
        Check(StatusOf(Run(Interview()), "charter") ==
                  TimelineCheckStatus::NotRun,
              "without a kit, the charter check says it did not run");
    });

    Test("MW8: motion texts a process cannot draw are said unmeasured", [] {
        // A test binary has no motion renderer: the weights of Branded()'s
        // title cannot be read, and the report says so rather than listing
        // nothing as substituted.
        const Document document = Branded();
        TimelineContentMeasures content;
        MeasureTimelineMotionWeights(document, {}, content);
        Check(!content.motion_weights_measured &&
                  content.motion_weights_error.find("no motion renderer") !=
                      std::string::npos,
              "not measured, and why: " + content.motion_weights_error);
        TimelineCheckReport report;
        std::string error;
        Check(CheckTimeline(document, TimelinePolicy{}, nullptr, report, error,
                            &content),
              "checked: " + error);
        const std::string json = SerializeTimelineCheck(report);
        Check(
            json.find("\"motion_weights_substituted\"") == std::string::npos &&
                json.find("\"motion_weights_unmeasured\":\"this process "
                          "has no motion renderer") != std::string::npos &&
                report.Passed(),
            "said beside the checks, judged by none: " + json);
        Check(
            CheckTimeline(document, TimelinePolicy{}, nullptr, report, error) &&
                SerializeTimelineCheck(report).find(
                    "\"motion_weights_unmeasured\":\"the motion clips' "
                    "texts were not measured by this caller\"") !=
                    std::string::npos,
            "a caller that measures nothing is said too");
        // A film without motion: measured, nothing to name.
        TimelineContentMeasures none;
        MeasureTimelineMotionWeights(Interview(), {}, none);
        Check(none.motion_weights_measured && none.motion_weights.empty() &&
                  none.motion_weights_error.empty(),
              "nothing to measure is measured");
        Check(CheckTimeline(Interview(), TimelinePolicy{}, nullptr, report,
                            error) &&
                  SerializeTimelineCheck(report).find("motion_weights") ==
                      std::string::npos,
              "and a film without motion clips reads as before");
    });

    Test("DEC6: an export in the charter passes it", [] {
        const TimelineCheckReport report = Run(Branded(), WithCharter());
        const TimelineCheckResult* charter = Find(report, "charter");
        const std::string json = SerializeTimelineCheck(report);
        Check(charter != nullptr &&
                  charter->status == TimelineCheckStatus::Passed,
              "the charter's own style and piece pass: " + json);
        Check(json.find(R"("kit":{"name":"bleu","colors":["#0000ff",)"
                        R"("#ffffff"],"fonts":["Avenir Next"]},)"
                        R"("caption_styles":1,"motion_clips":1,)"
                        R"("outside_values":[],"outside":[])") !=
                  std::string::npos,
              "what was allowed and what was read: " + json);
        Check(json.find(R"("policy":{"name":"custom",)") != std::string::npos &&
                  json.find(R"("kit":"bleu"})") != std::string::npos,
              "the report names the charter it judged against: " + json);
    });

    Test("DEC6: a colour or a font outside the charter is named", [] {
        Document document = Branded();
        document.sequence.caption_styles[0].color = "#FF0000";
        document.sequence.caption_styles[0].outline_width = 4;
        document.sequence.caption_styles[0].outline_color = "black";
        document.sequence.tracks.back().clips[0].motion_props =
            Value::MakeObject();
        document.sequence.tracks.back().clips[0].motion_props.Set(
            "police", Value::MakeString("Comic Sans MS"));
        const TimelineCheckReport report = Run(document, WithCharter());
        const std::string json = SerializeTimelineCheck(report);
        Check(StatusOf(report, "charter") == TimelineCheckStatus::Failed &&
                  !report.Passed(),
              "outside the charter fails the export: " + json);
        Check(json.find(R"({"in":"caption_style","style_id":")" + kStyle +
                        R"(","setting":"color","value":"#FF0000",)"
                        R"("cartons":1,"first_clip_id":")" +
                        kCarton + "\"}") != std::string::npos,
              "the caption colour, with its style and a carton: " + json);
        Check(json.find(R"("setting":"outline_color","value":"black")") !=
                  std::string::npos,
              "an outline drawn in black, which the charter lacks: " + json);
        Check(json.find(R"({"in":"motion","clip_id":")" + kTitle +
                        R"(","composition_id":")" + kComposition +
                        R"(","node":"titre","property":"fontFamily",)"
                        R"("value":"Comic Sans MS"})") != std::string::npos,
              "the font an instance binds, with its clip and node: " + json);
        Check(json.find("#FF0000\"}") == std::string::npos &&
                  json.find("\"node\":\"alerte\"") == std::string::npos &&
                  json.find("\"node\":\"fondu\"") == std::string::npos,
              "a hidden node and a fade's mixes are not findings: " + json);
        Check(json.find("\"3 font(s) or colour(s) outside the charter "
                        "'bleu', in 3 place(s)") != std::string::npos,
              "the reason counts them: " + json);
        Check(json.find(R"("outside_values":[{"value":"#FF0000","places":1},)"
                        R"({"value":"black","places":1},)"
                        R"({"value":"Comic Sans MS","places":1}])") !=
                  std::string::npos,
              "each value once, with the places that write it: " + json);
    });

    Test("DEC6: what nobody set is the evaluator's default, and judged", [] {
        Document document = Branded();
        Value& definition = document.compositions[0].definition;
        std::string error;
        Check(Value::Parse(
                  R"({"width":1080,"height":1920,"fps":25,"duration":50,)"
                  R"("root":{"type":"fill","children":[)"
                  R"({"type":"text","id":"nu","content":"Titre"}]}})",
                  definition, error),
              "a bare text: " + error);
        const std::string json =
            SerializeTimelineCheck(Run(document, WithCharter()));
        Check(
            json.find(R"("node":"nu","property":"color","value":"#000000")") !=
                    std::string::npos &&
                json.find(R"("node":"nu","property":"fontFamily",)"
                          R"("value":"system-ui")") != std::string::npos,
            "a text with no colour is black, with no family system-ui: " +
                json);
    });

    Test("a clean interview passes, and says what it did not run", [] {
        const Document document = Interview();
        std::string error;
        Check(document.Validate(error), "fixture validates: " + error);
        const TimelineCheckReport report = Run(document);
        Check(report.Passed(), "nothing fails");
        Check(
            StatusOf(report, "links") == TimelineCheckStatus::Passed &&
                StatusOf(report, "sync") == TimelineCheckStatus::Passed &&
                StatusOf(report, "final_black") == TimelineCheckStatus::Passed,
            "links, sync and the end are judged on the document");
        Check(StatusOf(report, "duration") == TimelineCheckStatus::NotRun &&
                  StatusOf(report, "caption_contrast") ==
                      TimelineCheckStatus::NotRun,
              "no bounds and no file: two checks not run, not passed");
        const std::string json = SerializeTimelineCheck(report);
        Check(json.find("\"policy\":{\"name\":\"default\","
                        "\"final_black\":\"forbidden\","
                        "\"jump_cuts\":\"allowed\","
                        "\"minimum_contrast\":{\"num\":3,\"den\":1}}") !=
                  std::string::npos,
              "the report names the default policy: " + json);
        Check(json.find("\"passed\":true,\"failed\":[],\"not_run\":["
                        "\"duration\",\"caption_contrast\",\"charter\","
                        "\"jump_cuts\"]") != std::string::npos,
              "verdict, failures and checks not run up front: " + json);
        Check(json.find("{\"name\":\"links\",\"status\":\"passed\","
                        "\"pairs\":2,\"unlinked\":[]}") != std::string::npos,
              "each picture is paired with the sound it overlaps: " + json);
        Check(json.find("{\"name\":\"final_black\",\"status\":\"passed\","
                        "\"from_frame\":175,\"until_frame\":200,"
                        "\"document\":[]}") != std::string::npos,
              "the last second, 25 frames, has no black: " + json);
        Check(report.generated.empty() &&
                  json.find("\"generated\":[]") != std::string::npos,
              "nothing generated, said as an empty list: " + json);
    });

    // DEC36 -- docs/roadmap/GENERATIF-2026-10.md. The clips of a generated
    // media are listed for the agent's report, in track order, and fail
    // nothing.
    Test("a generated media's clips are listed, and judged by no check", [] {
        Document document = Interview();
        LibraryMedia media;
        media.id = kSource;
        media.path = "generated/itw.mp4";
        media.filename = "itw.mp4";
        media.rate = MediaRate{25, 1};
        media.duration = RationalTime(1000, 25);
        media.generation.service = "fal.ai";
        media.generation.model = "fal-ai/bria/expand";
        media.generation.kind = "expand_image";
        media.generation.created_at = "2026-10-24T01:02:03Z";
        document.library.push_back(media);
        const TimelineCheckReport report = Run(document);
        Check(report.Passed(), "a generated shot is no fault");
        Check(report.generated.size() == 4 &&
                  report.generated[0].clip_id == kFirst &&
                  report.generated[1].clip_id == kSecond &&
                  report.generated[2].clip_id == kFirstSound &&
                  report.generated[0].track_id == kPictureTrack &&
                  report.generated[1].timeline_in == RationalTime(100, 25) &&
                  report.generated[0].generation.model == "fal-ai/bria/expand",
              "every clip of the media, picture then sound");
        const std::string json = SerializeTimelineCheck(report);
        Check(json.find("\"generated\":[{\"clip_id\":\"" + kFirst +
                        "\",\"track_id\":\"" + kPictureTrack +
                        "\",\"media_id\":\"" + kSource +
                        "\",\"timeline_in\":{\"value\":0,\"rate\":25},"
                        "\"duration\":{\"value\":100,\"rate\":25},"
                        "\"service\":\"fal.ai\",\"model\":"
                        "\"fal-ai/bria/expand\",\"kind\":\"expand_image\","
                        "\"created_at\":\"2026-10-24T01:02:03Z\"}") !=
                      std::string::npos &&
                  json.find("\"passed\":true") != std::string::npos,
              "the report lists them: " + json);
    });

    Test("the policy reads as written, and refuses what it cannot", [] {
        Check(Parse("{}").name == "default", "an empty policy is the default");
        const TimelinePolicy bounded = Parse(
            "{\"duration_max\":{\"value\":60,\"rate\":1},"
            "\"final_black\":\"allowed\","
            "\"minimum_contrast\":{\"num\":9,\"den\":2}}");
        Check(bounded.name == "custom" && bounded.duration_max &&
                  *bounded.duration_max == RationalTime(60, 1) &&
                  bounded.final_black == FinalBlackRule::Allowed &&
                  bounded.minimum_contrast_num == 9 &&
                  bounded.minimum_contrast_den == 2,
              "a changed policy without a name is called custom");
        Check(Parse("{\"name\":\"reel 9:16\",\"final_black\":\"allowed\"}")
                      .name == "reel 9:16",
              "a name given is kept");
        Check(Parse("{\"name\":\"itw\"}").name == "itw",
              "even on the default values");
        Check(
            Refusal("{\"black\":\"no\"}") == "'policy' has unknown key 'black'",
            "an unknown key is refused by name");
        Check(Refusal("{\"duration_min\":{\"value\":30,\"rate\":1},"
                      "\"duration_max\":{\"value\":20,\"rate\":1}}") ==
                  "'policy.duration_min' is longer than "
                  "'policy.duration_max'",
              "bounds that cross");
        Check(Refusal("{\"duration_min\":{\"value\":-1,\"rate\":1}}") ==
                  "'policy.duration_min' must not be negative",
              "a negative duration");
        Check(Refusal("{\"final_black\":\"maybe\"}") ==
                  "'policy.final_black' must be \"forbidden\" or "
                  "\"allowed\"",
              "an unknown rule");
        Check(Refusal("{\"minimum_contrast\":{\"num\":1,\"den\":2}}") ==
                  "'policy.minimum_contrast' must lie between 1 and 21",
              "a contrast under one");
        Check(Refusal("{\"minimum_contrast\":3}") ==
                  "'policy.minimum_contrast' must be {\"num\",\"den\"}",
              "a contrast that is not a fraction");
        Check(Refusal("{\"final_window\":{\"value\":0,\"rate\":25}}") ==
                  "'policy.final_window' must be longer than zero",
              "an empty window");
        Check(Refusal("[]") == "'policy' must be a JSON object",
              "a policy that is not an object");
    });

    Test("picture and sound of one source, unlinked, are named", [] {
        Document document = Interview();
        document.sequence.tracks[1].clips[1].link_group_id.clear();
        const TimelineCheckReport report = Run(document);
        Check(!report.Passed() &&
                  StatusOf(report, "links") == TimelineCheckStatus::Failed,
              "an unlinked pair fails links");
        const std::string json = SerializeTimelineCheck(report);
        Check(json.find("\"unlinked\":[{\"video_clip_id\":\"" + kSecond +
                        "\",\"audio_clip_id\":\"" + kSecondSound +
                        "\",\"drift\":{\"value\":0,\"rate\":25}}]") !=
                  std::string::npos,
              "the pair is named with its drift, zero here: " + json);
        Check(json.find("\"failed\":[\"links\"]") != std::string::npos,
              "listed among the failures");

        // A muted track plays nothing: its clips pair with no picture.
        document.sequence.tracks[1].muted = true;
        Check(StatusOf(Run(document), "links") == TimelineCheckStatus::Passed,
              "a muted track is not delivered");
    });

    Test("a linked pair out of sync fails sync", [] {
        Document document = Interview();
        document.sequence.tracks[1].clips[1].source_in = RationalTime(402, 25);
        const TimelineCheckReport report = Run(document);
        Check(StatusOf(report, "sync") == TimelineCheckStatus::Failed &&
                  StatusOf(report, "links") == TimelineCheckStatus::Passed,
              "linked but two frames apart");
        const std::string json = SerializeTimelineCheck(report);
        Check(json.find("\"out_of_sync\":[{\"video_clip_id\":\"" + kSecond +
                        "\",\"audio_clip_id\":\"" + kSecondSound +
                        "\",\"drift\":{\"value\":-2,\"rate\":25}}]") !=
                  std::string::npos,
              "TimelineStats' drift, exact: " + json);
    });

    Test("the duration against the policy's bounds", [] {
        const Document document = Interview();
        Check(StatusOf(Run(document, Parse("{\"duration_max\":"
                                           "{\"value\":8,\"rate\":1}}")),
                       "duration") == TimelineCheckStatus::Passed,
              "eight seconds is not over eight");
        const TimelineCheckReport tooShort = Run(
            document, Parse("{\"duration_min\":{\"value\":201,\"rate\":25}}"));
        Check(StatusOf(tooShort, "duration") == TimelineCheckStatus::Failed,
              "one frame short of the minimum fails");
        Check(
            SerializeTimelineCheck(tooShort).find(
                "\"reason\":\"the timeline is shorter than duration_min\","
                "\"duration\":{\"value\":200,\"rate\":25},"
                "\"minimum\":{\"value\":201,\"rate\":25}") != std::string::npos,
            "with the duration and the bound");
        Check(StatusOf(Run(document, Parse("{\"duration_max\":"
                                           "{\"value\":199,\"rate\":25}}")),
                       "duration") == TimelineCheckStatus::Failed,
              "one frame over the maximum fails");
    });

    Test("a closing fade to black is a fade, frame by frame", [] {
        Document document = Interview();
        document.sequence.transitions = {Closing(50, "#000000")};
        std::string error;
        Check(document.Validate(error), "the closing validates: " + error);
        std::vector<EndingFrame> frames;
        Check(ClassifyEndingFrames(document, 148, 52, frames, error),
              "classified: " + error);
        // The veil starts at frame 150 at zero and rises to 49/50 on the
        // last frame: nearly, not quite, black (TransitionRender.h).
        Check(frames.size() == 52 && frames[0] == EndingFrame::Picture &&
                  frames[1] == EndingFrame::Picture &&
                  frames[2] == EndingFrame::Picture &&
                  frames[3] == EndingFrame::Fading &&
                  frames[51] == EndingFrame::Fading,
              "picture up to the veil's first visible frame, then a fade");
        const TimelineCheckReport report = Run(document);
        Check(StatusOf(report, "final_black") == TimelineCheckStatus::Failed,
              "the default policy forbids it");
        const std::string json = SerializeTimelineCheck(report);
        Check(json.find("\"document\":[{\"from_frame\":175,\"until_frame\":200,"
                        "\"kind\":\"fading\",\"cause\":\"dip_to_color\","
                        "\"transition_id\":\"" +
                        kTransition + "\"}]") != std::string::npos,
              "the run names the transition: " + json);
        Check(StatusOf(Run(document, Parse("{\"final_black\":\"allowed\"}")),
                       "final_black") == TimelineCheckStatus::Passed,
              "a policy that allows it passes, with the same evidence");
        const TimelineCheckReport wide =
            Run(document, Parse("{\"final_window\":{\"value\":3,\"rate\":1}}"));
        Check(
            SerializeTimelineCheck(wide).find(
                "\"from_frame\":125,\"until_frame\":200,\"document\":[{"
                "\"from_frame\":151,\"until_frame\":200,") != std::string::npos,
            "a wider window sees where the fade begins");
    });

    Test("a dip through white ends on white, not on black", [] {
        Document document = Interview();
        document.sequence.transitions = {Closing(50, "#ffffff")};
        Check(StatusOf(Run(document), "final_black") ==
                  TimelineCheckStatus::Passed,
              "not black");
    });

    Test("sound that outlasts the picture leaves black at the end", [] {
        Document document = Interview();
        document.sequence.tracks[1].clips[1].duration = RationalTime(110, 25);
        const TimelineCheckReport report = Run(document);
        Check(StatusOf(report, "final_black") == TimelineCheckStatus::Failed,
              "ten frames of nothing");
        Check(SerializeTimelineCheck(report).find(
                  "\"from_frame\":185,\"until_frame\":210,\"document\":[{"
                  "\"from_frame\":200,\"until_frame\":210,\"kind\":\"black\","
                  "\"cause\":\"nothing_on_screen\"}]") != std::string::npos,
              "the composite's black, named as nothing on screen");
    });

    Test("a clip that fades out over nothing is a fade to black", [] {
        Document document = Interview();
        DocumentClip& last = document.sequence.tracks[0].clips[1];
        ClipParameterAnimation fade;
        fade.parameter = ClipAnimatedParameter::Opacity;
        ClipKeyframe from;
        from.id = "01KA000000000000000000000B";
        from.time = RationalTime(90, 25);
        from.value = EffectParamValue{1, 1};
        ClipKeyframe to = from;
        to.id = "01KA000000000000000000000C";
        to.time = RationalTime(99, 25);
        to.value = EffectParamValue{0, 1};
        fade.keyframes = {from, to};
        last.animation = {fade};
        std::string error;
        Check(document.Validate(error), "the fade validates: " + error);
        std::vector<EndingFrame> frames;
        Check(ClassifyEndingFrames(document, 189, 11, frames, error),
              "classified: " + error);
        Check(frames.size() == 11 && frames[0] == EndingFrame::Picture &&
                  frames[1] == EndingFrame::Picture &&
                  frames[2] == EndingFrame::Fading &&
                  frames[9] == EndingFrame::Fading &&
                  frames[10] == EndingFrame::Black,
              "full at its first key, fading after, nothing at zero");
        const std::string json = SerializeTimelineCheck(Run(document));
        Check(json.find("{\"from_frame\":191,\"until_frame\":199,"
                        "\"kind\":\"fading\",\"cause\":\"clip_opacity\","
                        "\"clip_id\":\"" +
                        kSecond +
                        "\"},{\"from_frame\":199,\"until_frame\":200,"
                        "\"kind\":\"black\",\"cause\":\"clip_opacity\","
                        "\"clip_id\":\"" +
                        kSecond + "\"}") != std::string::npos,
              "both runs name the clip: " + json);

        // The same fade over a picture on V0 underneath is a blend of two
        // pictures, never black.
        DocumentTrack under;
        under.id = "01KA000000000000000000000D";
        under.kind = "video";
        under.index = -1;
        DocumentClip plate = document.sequence.tracks[0].clips[0];
        plate.id = "01KA000000000000000000000E";
        plate.link_group_id.clear();
        plate.duration = RationalTime(200, 25);
        under.clips = {plate};
        document.sequence.tracks.push_back(under);
        Check(StatusOf(Run(document), "final_black") ==
                  TimelineCheckStatus::Passed,
              "a picture underneath shows through");
    });

    Test("the window is whole frames, or refused", [] {
        const Document document = Interview();
        TimelineCheckReport report;
        std::string error;
        Check(!CheckTimeline(document,
                             Parse("{\"final_window\":{\"value\":1,"
                                   "\"rate\":30}}"),
                             nullptr, report, error) &&
                  error ==
                      "'policy.final_window' must be a whole number of "
                      "sequence frames",
              "a thirtieth of a second at 25 i/s is refused: " + error);
        int64_t frames = 0;
        DocumentSequence ntsc;
        ntsc.frame_rate = MediaRate{30000, 1001};
        Check(FinalWindowFrames(ntsc, TimelinePolicy{}, frames, error) &&
                  frames == 30,
              "one second at 29.97 rounds up to 30 frames");
    });

    Test("the global verdict distinguishes incomplete policy checks", [] {
        const auto document = Interview();
        TimelineFileMeasures file;
        file.delivery.measured = true;
        file.final_frames_black.assign(25, false);
        auto complete = Run(document, TimelinePolicy{}, &file);
        Check(complete.Passed() && complete.Complete() &&
                  SerializeTimelineCheck(complete).find(
                      R"("verdict":"passed")") != std::string::npos,
              "unrequested rules do not block a fully measured default policy");
        auto policy = Parse(R"({"cuts_in_words":"forbidden"})");
        auto incomplete = Run(document, policy, &file);
        Check(
            incomplete.Passed() && !incomplete.Complete() &&
                SerializeTimelineCheck(incomplete)
                        .find(R"("verdict":"incomplete")") != std::string::npos,
            "missing required words cannot yield a passed global verdict");
        file.final_frames_black.back() = true;
        auto failed = Run(document, policy, &file);
        Check(!failed.Passed() && !failed.Complete() &&
                  SerializeTimelineCheck(failed).find(
                      R"("verdict":"failed")") != std::string::npos,
              "a proved failure takes precedence over incomplete measurements");
    });

    Test("the delivered file is judged too", [] {
        const Document document = Interview();
        TimelineFileMeasures file;
        file.delivery.measured = true;
        file.final_frames_black.assign(25, false);
        file.final_frames_black[23] = true;
        file.final_frames_black[24] = true;
        CaptionLegibility legible;
        legible.clip_id = "01KA000000000000000000000F";
        legible.text = "bonjour";
        legible.frame = 40;
        legible.ring_pixels = 120;
        legible.contrast_median = 12.0;
        legible.contrast_low = 9.5;
        CaptionLegibility faint = legible;
        faint.clip_id = "01KA000000000000000000000G";
        faint.text = "chemise blanche";
        faint.contrast_median = 2.104;
        faint.contrast_low = 1.6;
        file.legibility = {legible, faint};
        const TimelineCheckReport report =
            Run(document, TimelinePolicy{}, &file);
        Check(StatusOf(report, "final_black") == TimelineCheckStatus::Failed,
              "black in the file fails though the document has none");
        Check(
            StatusOf(report, "caption_contrast") == TimelineCheckStatus::Failed,
            "one carton under 3:1");
        const std::string json = SerializeTimelineCheck(report);
        Check(json.find("\"file_measured\":true") != std::string::npos,
              "the report says a file was measured");
        Check(json.find("\"document\":[],\"file_frames\":25,\"file\":[{"
                        "\"from_frame\":198,\"until_frame\":200}]") !=
                  std::string::npos,
              "the file's black frames, aligned on the film's end: " + json);
        Check(json.find(
                  "\"cartons\":2,\"below_minimum\":[{\"clip_id\":\"" +
                  faint.clip_id +
                  "\",\"text\":\"chemise blanche\",\"frame\":40,"
                  "\"contrast_median\":2.100000,\"contrast_low\":1.600000}]") !=
                  std::string::npos,
              "only the faint carton is listed: " + json);

        TimelineFileMeasures unmeasured = file;
        unmeasured.final_frames_black.assign(25, false);
        unmeasured.legibility.clear();
        unmeasured.legibility_error = "no caption renderer";
        const TimelineCheckReport partial =
            Run(document, TimelinePolicy{}, &unmeasured);
        Check(partial.Passed() &&
                  StatusOf(partial, "caption_contrast") ==
                      TimelineCheckStatus::NotRun &&
                  Find(partial, "caption_contrast")->reason ==
                      "no caption renderer",
              "cartons that could not be measured are not run, with why");
    });

    // RT4 -- docs/roadmap/RETOURS-2026-12.md. Without a file, the cartons
    // measured on the timeline are judged by the same rule; a file, when
    // given, is judged instead.
    Test("the cartons are judged on the timeline without a file", [] {
        const Document document = Interview();
        CaptionLegibility legible;
        legible.clip_id = "01KA000000000000000000000F";
        legible.text = "bonjour";
        legible.frame = 40;
        legible.ring_pixels = 120;
        legible.contrast_median = 12.0;
        legible.contrast_low = 9.5;
        CaptionLegibility faint = legible;
        faint.clip_id = "01KA000000000000000000000G";
        faint.text = "chemise blanche";
        faint.contrast_median = 2.104;
        faint.contrast_low = 1.6;
        TimelineContentMeasures content;
        content.legibility_measured = true;
        content.legibility = {legible, faint};
        const TimelineCheckReport report =
            RunWith(document, TimelinePolicy{}, &content);
        const std::string json = SerializeTimelineCheck(report);
        Check(StatusOf(report, "caption_contrast") ==
                      TimelineCheckStatus::Failed &&
                  json.find("\"file_measured\":false") != std::string::npos,
              "a carton under 3:1 fails before any export: " + json);
        Check(json.find("\"measured_on\":\"timeline\",\"cartons\":2,"
                        "\"below_minimum\":[{\"clip_id\":\"" +
                        faint.clip_id + "\",\"text\":\"chemise blanche\"") !=
                  std::string::npos,
              "the report says the timeline was measured, and names the "
              "faint carton: " +
                  json);

        content.legibility = {legible};
        const TimelineCheckReport legibleOnly =
            RunWith(document, TimelinePolicy{}, &content);
        Check(StatusOf(legibleOnly, "caption_contrast") ==
                      TimelineCheckStatus::Passed &&
                  legibleOnly.Passed() && legibleOnly.Complete(),
              "legible cartons pass, and the verdict no longer waits for a "
              "file: " +
                  SerializeTimelineCheck(legibleOnly));

        // The file holds the encoding: given, it is what is judged.
        TimelineFileMeasures file;
        file.delivery.measured = true;
        file.final_frames_black.assign(25, false);
        file.legibility = {faint};
        TimelineCheckReport judged;
        std::string error;
        Check(CheckTimeline(document, TimelinePolicy{}, &file, judged, error,
                            &content) &&
                  StatusOf(judged, "caption_contrast") ==
                      TimelineCheckStatus::Failed &&
                  SerializeTimelineCheck(judged).find(
                      "\"measured_on\":\"file\"") != std::string::npos,
              "a delivered file is judged rather than the timeline: " + error);

        TimelineContentMeasures unmeasured;
        unmeasured.legibility_error = "no caption renderer";
        const TimelineCheckReport partial =
            RunWith(document, TimelinePolicy{}, &unmeasured);
        Check(StatusOf(partial, "caption_contrast") ==
                      TimelineCheckStatus::NotRun &&
                  Find(partial, "caption_contrast")->reason ==
                      "no caption renderer" &&
                  !partial.Complete(),
              "cartons the timeline could not measure are not run, with why");
        const TimelineCheckReport neither = Run(document);
        Check(StatusOf(neither, "caption_contrast") ==
                      TimelineCheckStatus::NotRun &&
                  Find(neither, "caption_contrast")
                          ->reason.find("neither on the timeline nor") !=
                      std::string::npos,
              "nothing measured: not run, and said");
    });

    Test("a grey frame is black as blackdetect sees it", [] {
        std::vector<uint8_t> frame(100, 0);
        frame[0] = 255;
        frame[1] = 255;
        Check(GreyFrameIsBlack(frame.data(), frame.size()),
              "98 dark pixels in 100 are a black frame");
        frame[2] = 26;
        Check(!GreyFrameIsBlack(frame.data(), frame.size()),
              "97 are not; 26 is over a tenth of full scale");
        frame[2] = 25;
        Check(GreyFrameIsBlack(frame.data(), frame.size()),
              "25 is still black");
    });

    // Out of lot -- the author, 31 October 2026: a cut inside one rush that the
    // film shows as it is.
    Test("a cut inside one rush, shown as it is, is a jump cut", [] {
        const Document document = Interview();
        TimelineCheckReport report = Run(document);
        Check(report.jump_cuts.size() == 1 &&
                  report.jump_cuts[0].frame == 100 &&
                  report.jump_cuts[0].timeline_in == RationalTime(100, 25) &&
                  report.jump_cuts[0].track_id == kPictureTrack &&
                  report.jump_cuts[0].outgoing_clip_id == kFirst &&
                  report.jump_cuts[0].incoming_clip_id == kSecond &&
                  report.jump_cuts[0].source_id == kSource,
              "the two shots of one rush on V1 make one jump, at frame 100");
        Check(StatusOf(report, "jump_cuts") == TimelineCheckStatus::NotRun &&
                  report.Passed(),
              "listed by default, judged by none");
        const std::string json = SerializeTimelineCheck(report);
        Check(json.find("\"jump_cuts\":[{\"frame\":100,\"timeline_in\":"
                        "{\"value\":100,\"rate\":25},\"track_id\":\"" +
                        kPictureTrack + "\",\"outgoing_clip_id\":\"" + kFirst +
                        "\",\"incoming_clip_id\":\"" + kSecond +
                        "\",\"source_id\":\"" + kSource + "\"}]") !=
                  std::string::npos,
              "the report lists it whatever the policy: " + json);

        report = Run(document, Parse("{\"jump_cuts\":\"forbidden\"}"));
        Check(StatusOf(report, "jump_cuts") == TimelineCheckStatus::Failed &&
                  !report.Passed() &&
                  Find(report, "jump_cuts")->reason ==
                      "1 cut(s) inside one rush show the same framing on "
                      "both sides, with nothing over them",
              "the interview's policy fails it");
    });

    Test("a cutaway, a reframe or a through edit breaks no rule", [] {
        const Ulid other = "01KA000000000000000000000H";
        const Ulid cutawayTrack = "01KA000000000000000000000J";
        const Ulid cutaway = "01KA000000000000000000000K";
        const TimelinePolicy forbidden = Parse("{\"jump_cuts\":\"forbidden\"}");
        // A shot of another rush on V2, from frame `from` to `until`.
        const auto Covered = [&](int64_t from, int64_t until) {
            Document document = Interview();
            DocumentSource source = document.sources[0];
            source.id = other;
            source.path = "broll.mov";
            document.sources.push_back(source);
            DocumentTrack track;
            track.id = cutawayTrack;
            track.kind = "video";
            track.index = 2;
            DocumentClip clip;
            clip.id = cutaway;
            clip.source_id = other;
            clip.source_in = RationalTime(0, 25);
            clip.timeline_in = RationalTime(from, 25);
            clip.duration = RationalTime(until - from, 25);
            track.clips = {clip};
            document.sequence.tracks.push_back(track);
            return document;
        };
        Check(Run(Covered(90, 110), forbidden).jump_cuts.empty(),
              "a cutaway over the cut hides it");
        Check(Run(Covered(80, 100), forbidden).jump_cuts.empty() &&
                  Run(Covered(100, 120), forbidden).jump_cuts.empty(),
              "so does one that ends or starts at it: one side is the "
              "cutaway");
        Check(Run(Covered(20, 60), forbidden).jump_cuts.size() == 1,
              "a cutaway elsewhere does not");

        Document reframed = Interview();
        reframed.sequence.tracks[0].clips[1].framing.scale = {4, 3};
        Check(Run(reframed, forbidden).jump_cuts.empty() &&
                  StatusOf(Run(reframed, forbidden), "jump_cuts") ==
                      TimelineCheckStatus::Passed,
              "a punch-in on the second shot breaks the jump");
        Document spelled = Interview();
        spelled.sequence.tracks[0].clips[1].framing.scale = {2, 2};
        Check(Run(spelled, forbidden).jump_cuts.size() == 1,
              "a framing spelled differently but equal is the same framing");

        Document through = Interview();
        through.sequence.tracks[0].clips[1].source_in = RationalTime(200, 25);
        through.sequence.tracks[1].clips[1].source_in = RationalTime(200, 25);
        Check(Run(through, forbidden).jump_cuts.empty(),
              "a through edit shows nothing");

        Document hidden = Interview();
        hidden.sequence.tracks[0].visible = false;
        Check(Run(hidden, forbidden).jump_cuts.empty(),
              "a hidden track shows no jump");
    });

    Test("a title over the cut does not hide the jump", [] {
        Document document = Branded();
        for (DocumentTrack& track : document.sequence.tracks) {
            if (track.id == kTitleTrack) {
                track.clips[0].duration = RationalTime(200, 25);
            }
        }
        Check(Run(document).jump_cuts.size() == 1,
              "a motion clip is drawn over the cut, not instead of it");
    });

    Test("the jump-cut rule reads as written", [] {
        const TimelinePolicy forbidden = Parse("{\"jump_cuts\":\"forbidden\"}");
        Check(forbidden.jump_cuts == JumpCutRule::Forbidden &&
                  forbidden.name == "custom",
              "forbidding them changes the default");
        Check(Parse("{\"jump_cuts\":\"allowed\"}").name == "default",
              "allowing them is the default");
        Check(Refusal("{\"jump_cuts\":\"some\"}") ==
                  "'policy.jump_cuts' must be \"forbidden\" or \"allowed\"",
              "an unknown rule is refused");
    });

    Test("an empty timeline has no end to judge", [] {
        Document document = Interview();
        document.sequence.tracks[0].clips.clear();
        document.sequence.tracks[1].clips.clear();
        const TimelineCheckReport report = Run(document);
        Check(
            StatusOf(report, "final_black") == TimelineCheckStatus::NotRun &&
                Find(report, "final_black")->reason == "the timeline is empty",
            "not run, and why");
    });

    // PA2, PA11 -- docs/roadmap/PARITE-2026-11.md.
    Test("PA2: the loudness and the shape are judged only when asked", [] {
        const TimelineCheckReport plain = Run(Interview());
        Check(Find(plain, "loudness") == nullptr &&
                  Find(plain, "format") == nullptr && plain.checks.size() == 7,
              "a policy that names neither keeps its seven checks");
        const std::string json = SerializeTimelineCheck(plain);
        Check(json.find("loudness") == std::string::npos &&
                  json.find("aspect_ratio") == std::string::npos,
              "and its report says nothing of them");
    });

    Test("PA2: the delivered loudness against its target", [] {
        const TimelinePolicy policy = Parse(R"({"loudness_target":-14})");
        Check(policy.loudness_target_lufs &&
                  *policy.loudness_target_lufs == -14 &&
                  policy.true_peak_max_dbtp == -1 && policy.name == "custom",
              "a target reads as whole LUFS, its ceiling -1 dBTP");
        const TimelineCheckReport unmeasured = Run(Interview(), policy);
        Check(StatusOf(unmeasured, "loudness") == TimelineCheckStatus::NotRun &&
                  Find(unmeasured, "loudness")->reason ==
                      "no delivered file was measured",
              "without a file the loudness is not run, never passed");

        TimelineFileMeasures file;
        file.delivery.measured = true;
        file.final_frames_black = {false};
        file.loudness_measured = true;
        file.integrated_lufs = -14.6;
        file.true_peak_dbfs = -3.4;
        Check(StatusOf(Run(Interview(), policy, &file), "loudness") ==
                  TimelineCheckStatus::Passed,
              "within one loudness unit and under the ceiling passes");
        const std::string json =
            SerializeTimelineCheck(Run(Interview(), policy, &file));
        Check(json.find(R"("integrated_lufs":-14.6)") != std::string::npos &&
                  json.find(R"("true_peak_dbtp":-3.4)") != std::string::npos &&
                  json.find(R"("loudness_target":-14,"true_peak_max":-1)") !=
                      std::string::npos,
              "the report carries the measure and the policy: " + json);

        file.integrated_lufs = -15.3;
        const TimelineCheckReport quiet = Run(Interview(), policy, &file);
        Check(StatusOf(quiet, "loudness") == TimelineCheckStatus::Failed &&
                  Find(quiet, "loudness")->reason ==
                      "the delivered file is quieter than loudness_target",
              "more than one unit under fails, and says which way");
        file.integrated_lufs = -12.5;
        Check(Find(Run(Interview(), policy, &file), "loudness")->reason ==
                  "the delivered file is louder than loudness_target",
              "more than one unit over fails too");
        file.integrated_lufs = -14.0;
        file.true_peak_dbfs = -0.2;
        Check(Find(Run(Interview(), policy, &file), "loudness")->reason ==
                  "the delivered file peaks above true_peak_max",
              "a peak over the ceiling fails a file at the right loudness");
        file.true_peak_dbfs = -0.2;
        Check(StatusOf(Run(Interview(),
                           Parse(R"({"loudness_target":-14,)"
                                 R"("true_peak_max":0})"),
                           &file),
                       "loudness") == TimelineCheckStatus::Passed,
              "unless the policy lets it peak there");
        file.integrated_lufs.reset();
        Check(Find(Run(Interview(), policy, &file), "loudness")->reason ==
                  "the delivered file is silent",
              "a silent file fails a loudness target");
        file.loudness_measured = false;
        file.loudness_error = "no audio stream";
        const TimelineCheckReport unread = Run(Interview(), policy, &file);
        Check(StatusOf(unread, "loudness") == TimelineCheckStatus::NotRun &&
                  Find(unread, "loudness")->reason == "no audio stream",
              "a file whose sound could not be read is not run, with why");

        Check(Refusal(R"({"loudness_target":-4})") ==
                      "'policy.loudness_target' must be a whole number of "
                      "LUFS from -40 to -5" &&
                  Refusal(R"({"loudness_target":"-14"})") ==
                      "'policy.loudness_target' must be a whole number of "
                      "LUFS from -40 to -5",
              "a target out of range or not a number is refused");
        Check(Refusal(R"({"true_peak_max":-1})") ==
                  "'policy.true_peak_max' is judged with the loudness: set "
                  "'policy.loudness_target' too",
              "a ceiling alone is refused: nothing would judge it");
    });

    Test("PA11: the sequence's shape against the policy's", [] {
        // The interview fixture is 1920 by 1080.
        Document document = Interview();
        document.sequence.width = 1920;
        document.sequence.height = 1080;
        Check(StatusOf(Run(document, Parse(R"({"aspect_ratio":"16:9"})")),
                       "format") == TimelineCheckStatus::Passed,
              "a 1920 by 1080 sequence is 16:9");
        const TimelineCheckReport vertical =
            Run(document, Parse(R"({"aspect_ratio":"9:16"})"));
        Check(
            StatusOf(vertical, "format") == TimelineCheckStatus::Failed &&
                Find(vertical, "format")->reason == "the sequence is not 9:16",
            "and is refused as 9:16, by name");
        document.sequence.width = 1080;
        document.sequence.height = 1350;
        Check(StatusOf(Run(document, Parse(R"({"aspect_ratio":"4:5"})")),
                       "format") == TimelineCheckStatus::Passed,
              "1080 by 1350 is 4:5");
        Check(Refusal(R"({"aspect_ratio":"vertical"})") ==
                  "'policy.aspect_ratio' must be two whole numbers, as "
                  "\"9:16\"",
              "a shape that is not a ratio is refused");
    });

    // GF1 to GF5 -- docs/roadmap/GARDE-FOUS-2026-11.md.
    Test("GF: the five checks are listed only when the policy names them", [] {
        const TimelineCheckReport plain = Run(Interview());
        for (const char* name : {"cuts_in_words", "ending_air", "final_speech",
                                 "short_shots", "repeated_shots"}) {
            Check(Find(plain, name) == nullptr,
                  std::string(name) + " is not listed unasked");
        }
        const TimelinePolicy policy =
            Parse(R"({"cuts_in_words":"forbidden","repeated_shots":"allowed",)"
                  R"("ending_air_min":{"value":12,"rate":25},)"
                  R"("final_speech_min":{"value":1,"rate":1},)"
                  R"("shot_min":{"value":1,"rate":3}})");
        Check(policy.cuts_in_words == FindingRule::Forbidden &&
                  policy.repeated_shots == FindingRule::Allowed &&
                  policy.ending_air_min == RationalTime(12, 25) &&
                  policy.final_speech_min == RationalTime(1, 1) &&
                  policy.shot_min == RationalTime(1, 3) &&
                  policy.name == "custom",
              "the five keys are read, and the policy is custom");
        Check(PolicyReadsWords(policy) && PolicyReadsShots(policy) &&
                  !PolicyReadsWords(TimelinePolicy{}) &&
                  !PolicyReadsShots(TimelinePolicy{}),
              "what the caller measures follows the policy");
        const std::string json =
            SerializeTimelineCheck(RunWith(Interview(), policy, nullptr));
        Check(json.find(R"("cuts_in_words":"forbidden",)"
                        R"("ending_air_min":{"value":12,"rate":25},)"
                        R"("final_speech_min":{"value":1,"rate":1},)"
                        R"("shot_min":{"value":1,"rate":3},)"
                        R"("repeated_shots":"allowed"})") != std::string::npos,
              "the report says what it judged against: " + json);
        Check(Refusal(R"({"cuts_in_words":"some"})") ==
                  "'policy.cuts_in_words' must be \"forbidden\" or "
                  "\"allowed\"",
              "a rule that is neither is refused by name");
        Check(Refusal(R"({"shot_min":{"value":0,"rate":25}})") ==
                  "'policy.shot_min' must be longer than zero",
              "a minimum of nothing is refused");
    });

    Test("GF1: a clip edge inside a word is a cut into it", [] {
        const TimelinePolicy forbidden =
            Parse(R"({"cuts_in_words":"forbidden"})");
        Check(
            StatusOf(RunWith(Interview(), forbidden, nullptr),
                     "cuts_in_words") == TimelineCheckStatus::NotRun &&
                Find(RunWith(Interview(), forbidden, nullptr), "cuts_in_words")
                        ->reason.find("were not read") != std::string::npos,
            "without the words, the check says so");
        TimelineContentMeasures content = InterviewWords();
        Check(StatusOf(RunWith(Interview(), forbidden, &content),
                       "cuts_in_words") == TimelineCheckStatus::Passed,
              "whole words at every edge pass");
        content.words[0].tail_cut = true;
        content.words[0].words.back().whole = false;
        const TimelineCheckReport report =
            RunWith(Interview(), forbidden, &content);
        const std::string json = SerializeTimelineCheck(report);
        Check(
            StatusOf(report, "cuts_in_words") == TimelineCheckStatus::Failed &&
                json.find(R"("edge":"tail","frame":100,"word":"bonjour")") !=
                    std::string::npos,
            "the cut is named with its clip, edge, frame and word: " + json);
        Check(
            StatusOf(RunWith(Interview(),
                             Parse(R"({"cuts_in_words":"allowed"})"), &content),
                     "cuts_in_words") == TimelineCheckStatus::NotRun,
            "allowed lists the cut and judges none");
        TimelineContentMeasures unread;
        unread.words_measured = true;
        unread.words = InterviewWords().words;
        for (TimelineClipWords& clip : unread.words) clip.checked = false;
        Check(Find(RunWith(Interview(), forbidden, &unread), "cuts_in_words")
                      ->reason.find("no audio clip") != std::string::npos,
              "no transcribed clip is no verdict");
    });

    Test("GF2: the film leaves air after its last word", [] {
        const TimelinePolicy policy =
            Parse(R"({"ending_air_min":{"value":12,"rate":25}})");
        // "merci" ends at source frame 495, five frames before the end.
        TimelineContentMeasures tight = InterviewWords(450, 495);
        const TimelineCheckReport report = RunWith(Interview(), policy, &tight);
        const std::string json = SerializeTimelineCheck(report);
        Check(StatusOf(report, "ending_air") == TimelineCheckStatus::Failed &&
                  json.find(R"("minimum_frames":12)") != std::string::npos &&
                  json.find(R"("air_frames":5)") != std::string::npos &&
                  json.find(R"("text":"merci")") != std::string::npos,
              "five frames of air are under twelve, and named: " + json);
        TimelineContentMeasures loose = InterviewWords(450, 480);
        Check(StatusOf(RunWith(Interview(), policy, &loose), "ending_air") ==
                  TimelineCheckStatus::Passed,
              "twenty frames of air pass");
        TimelineContentMeasures silent = InterviewWords();
        for (TimelineClipWords& clip : silent.words)
            for (TimelineWord& word : clip.words) word.voiced = false;
        Check(StatusOf(RunWith(Interview(), policy, &silent), "ending_air") ==
                  TimelineCheckStatus::NotRun,
              "a film whose words are all unheard has no last word");
    });

    Test("GF1 to GF3: partial words cannot certify the montage", [] {
        Document document = Interview();
        DocumentSource other = document.sources[0];
        other.id = kCutawaySource;
        document.sources.push_back(other);
        document.sequence.tracks[0].clips[1].source_id = other.id;
        document.sequence.tracks[1].clips[1].source_id = other.id;
        TimelineContentMeasures content = InterviewWords();
        content.words[1].source_id = other.id;
        content.words[1].checked = false;
        content.words[1].words.clear();
        content.unreadable_word_sources = {{other.id, "no transcript"}};
        const TimelinePolicy policy =
            Parse(R"({"cuts_in_words":"forbidden",)"
                  R"("ending_air_min":{"value":12,"rate":25},)"
                  R"("final_speech_min":{"value":1,"rate":1}})");
        const auto report = RunWith(document, policy, &content);
        for (const char* name :
             {"cuts_in_words", "ending_air", "final_speech"}) {
            const auto* check = Find(report, name);
            Check(check != nullptr &&
                      check->status == TimelineCheckStatus::NotRun &&
                      check->evidence.Find("unchecked_sources") != nullptr,
                  std::string(name) + " names the missing words, never passes");
        }
        content.words[0].head_cut = true;
        Check(StatusOf(RunWith(document, policy, &content), "cuts_in_words") ==
                  TimelineCheckStatus::Failed,
              "missing words do not hide a cut already proved elsewhere");
    });

    Test("GF2: the last word follows audible clips and their speed", [] {
        Document document = Interview();
        TimelineWordSource source;
        source.transcript.source_rate = {25, 1};
        WordBoundary first;
        first.text = "bonjour";
        first.start_frame = 120;
        first.end_frame = 140;
        WordBoundary last = first;
        last.text = "merci";
        last.start_frame = 450;
        last.end_frame = 480;
        source.boundaries = {first, last};
        const auto measure = [&] {
            TimelineContentMeasures content;
            content.words_measured = true;
            std::string error;
            Check(ResolveTimelineWords(document, {{kSource, source}},
                                       content.words, error),
                  "the audible words resolve: " + error);
            return content;
        };
        const TimelinePolicy policy =
            Parse(R"({"ending_air_min":{"value":50,"rate":25}})");
        document.sequence.tracks[1].clips[1].speed = {2, 1};
        auto content = measure();
        auto report = RunWith(document, policy, &content);
        int64_t air = -1;
        Check(StatusOf(report, "ending_air") == TimelineCheckStatus::Passed &&
                  Find(report, "ending_air")
                      ->evidence.Find("air_frames")
                      ->AsInt64(air) &&
                  air == 60,
              "the accelerated last word leaves sixty sequence frames");
        source.boundaries[1].end_frame = 481;
        content = measure();
        report = RunWith(document, policy, &content);
        Check(Find(report, "ending_air")
                      ->evidence.Find("air_frames")
                      ->AsInt64(air) &&
                  air == 59,
              "a last word ending between sequence frames rounds outward");
        document.sequence.tracks[1].clips[1].enabled = false;
        content = measure();
        report = RunWith(document, policy, &content);
        Check(StatusOf(report, "ending_air") == TimelineCheckStatus::Passed &&
                  Find(report, "ending_air")
                      ->evidence.Find("air_frames")
                      ->AsInt64(air) &&
                  air == 160,
              "disabling the last audio clip leaves the earlier word last");
        document.sequence.tracks[1].muted = true;
        content = measure();
        Check(StatusOf(RunWith(document, policy, &content), "ending_air") ==
                  TimelineCheckStatus::NotRun,
              "a muted speech track supplies no last word to judge");
    });

    Test("GF3: the last speech is not a fragment", [] {
        const TimelinePolicy policy =
            Parse(R"({"final_speech_min":{"value":1,"rate":1}})");
        TimelineContentMeasures content = InterviewWords();
        Check(StatusOf(RunWith(Interview(), policy, &content),
                       "final_speech") == TimelineCheckStatus::Passed,
              "four seconds of speech at the end pass");
        content.words[1].timeline_in_frame = 187;
        const TimelineCheckReport report =
            RunWith(Interview(), policy, &content);
        const std::string json = SerializeTimelineCheck(report);
        Check(StatusOf(report, "final_speech") == TimelineCheckStatus::Failed &&
                  json.find(R"("frames":13,"text":"merci")") !=
                      std::string::npos &&
                  json.find(R"("minimum_frames":25)") != std::string::npos,
              "thirteen frames of speech at the end are a fragment: " + json);
    });

    // RT5 -- docs/roadmap/RETOURS-2026-12.md.
    Test("RT5: the film's last sentence, by the measures", [] {
        Check(Find(RunWith(Interview(),
                           Parse(R"({"ending_air_min":{"value":1,"rate":25}})"),
                           nullptr),
                   "suspended_ending") == nullptr,
              "suspended_ending is listed only when the policy names it");
        const TimelinePolicy policy =
            Parse(R"({"suspended_ending":"forbidden"})");
        Check(policy.suspended_ending == FindingRule::Forbidden &&
                  policy.name == "custom" && PolicyReadsWords(policy) &&
                  PolicyReadsSentenceEnd(policy) && !PolicyReadsShots(policy) &&
                  !PolicyReadsSentenceEnd(TimelinePolicy{}) &&
                  !PolicyReadsSentenceEnd(
                      Parse(R"({"cuts_in_words":"forbidden"})")),
              "the key is read; only it renders the last word's window");
        Check(Refusal(R"({"suspended_ending":"never"})") ==
                  "'policy.suspended_ending' must be \"forbidden\" or "
                  "\"allowed\"",
              "a rule that is neither is refused by name");
        TimelineCheckReport report = RunWith(Interview(), policy, nullptr);
        Check(StatusOf(report, "suspended_ending") ==
                      TimelineCheckStatus::NotRun &&
                  !report.Complete(),
              "without the words, not run, and the check is incomplete");
        TimelineContentMeasures content = InterviewWords();
        content.sentence_end_error = "the window did not render";
        report = RunWith(Interview(), policy, &content);
        Check(StatusOf(report, "suspended_ending") ==
                      TimelineCheckStatus::NotRun &&
                  Find(report, "suspended_ending")
                          ->reason.find("the window did not render") !=
                      std::string::npos,
              "the words without the measure: not run, and why");
        content.sentence_end_measured = true;
        content.sentence_end.word.text = "merci";
        content.sentence_end.contour = PitchContour::Flat;
        content.sentence_end.follow = SentenceFollow::Chained;
        content.sentence_end.verdict = SentenceEndVerdict::Suspended;
        content.sentence_end.finding = "the rush chains the next word on";
        report = RunWith(Interview(), policy, &content);
        std::string json = SerializeTimelineCheck(report);
        Check(StatusOf(report, "suspended_ending") ==
                      TimelineCheckStatus::Failed &&
                  Find(report, "suspended_ending")->reason.find("\"merci\"") !=
                      std::string::npos &&
                  json.find(R"("verdict":"suspended")") != std::string::npos &&
                  json.find(R"("falling_cents":-200)") != std::string::npos &&
                  json.find(R"("suspended_ending":"forbidden")") !=
                      std::string::npos,
              "a suspended ending fails, with its measures and thresholds: " +
                  json);
        Check(StatusOf(
                  RunWith(Interview(),
                          Parse(R"({"suspended_ending":"allowed"})"), &content),
                  "suspended_ending") == TimelineCheckStatus::NotRun,
              "allowed lists the measure and judges none");
        content.sentence_end.verdict = SentenceEndVerdict::Unknown;
        report = RunWith(Interview(), policy, &content);
        Check(
            StatusOf(report, "suspended_ending") ==
                    TimelineCheckStatus::NotRun &&
                Find(report, "suspended_ending")->reason.find("listen to it") !=
                    std::string::npos &&
                !report.Complete(),
            "an ending the measures do not settle is left to an ear");
        content.sentence_end.contour = PitchContour::Falling;
        content.sentence_end.follow = SentenceFollow::Pause;
        content.sentence_end.verdict = SentenceEndVerdict::Closed;
        Check(StatusOf(RunWith(Interview(), policy, &content),
                       "suspended_ending") == TimelineCheckStatus::Passed,
              "a fall before a pause passes");
    });

    Test("GF4: a picture flashed between two cutaways", [] {
        std::vector<TimelineVisibleShot> shots;
        std::string error;
        Check(ListVisibleShots(WithCutaways(20, 60, 64, 100), shots, error) &&
                  shots.size() == 5,
              "interview, cutaway, interview, cutaway, interview: " + error);
        Check(shots[2].clip_id == kFirst && shots[2].first_frame == 60 &&
                  shots[2].end_frame == 64 && shots[2].linked &&
                  !shots[1].linked && shots[1].source_id == kCutawaySource,
              "the interview's return lasts four frames, and is linked");
        Check(shots[4].middle_source_time.to_frames(25, 1) == 450,
              "the last shot is printed from its middle: source frame 450");
        const TimelinePolicy policy =
            Parse(R"({"shot_min":{"value":1,"rate":3}})");
        const TimelineCheckReport report =
            Run(WithCutaways(20, 60, 64, 100), policy);
        const std::string json = SerializeTimelineCheck(report);
        Check(StatusOf(report, "short_shots") == TimelineCheckStatus::Failed &&
                  json.find(R"("minimum_frames":9)") != std::string::npos &&
                  json.find(R"("first_frame":60,"frames":4,"cutaway":false)") !=
                      std::string::npos,
              "four frames are under a third of a second: " + json);
        Check(StatusOf(Run(WithCutaways(20, 60, 60, 100), policy),
                       "short_shots") == TimelineCheckStatus::Passed,
              "two cutaways back to back leave no flash");
    });

    Test("GF5: a cutaway that repeats another shot", [] {
        const TimelinePolicy forbidden =
            Parse(R"({"repeated_shots":"forbidden"})");
        Check(StatusOf(Run(WithCutaways(20, 60, 120, 160, kCutawaySource),
                           forbidden),
                       "repeated_shots") == TimelineCheckStatus::Failed,
              "two cutaways from one rush repeat, prints or not");
        const TimelineCheckReport unprinted =
            Run(WithCutaways(20, 60, 120, 160), forbidden);
        Check(StatusOf(unprinted, "repeated_shots") ==
                      TimelineCheckStatus::NotRun &&
                  Find(unprinted, "repeated_shots")
                          ->reason.find("not compared") != std::string::npos,
              "without prints, two rushes are not judged alike or apart");
        TimelineContentMeasures none;
        const ShotFrameRenderer render =
            [](const TimelineVisibleShot&, std::string& encoded, std::string&) {
                encoded = "x";
                return true;
            };
        std::string error;
        Check(MeasureTimelineShots(WithCutaways(20, 60, 120, 160), render, none,
                                   error) &&
                  !none.shots_measured &&
                  none.shots_error.find("no shot printer") != std::string::npos,
              "a process without a printer says so: " + none.shots_error);

        // The interview's own takes look alike, which is no repetition;
        // the two cutaways look alike too, which is one.
        FakePrints()[kSource] = {1.0f, 0.0f, 0.0f};
        FakePrints()[kCutawaySource] = {0.0f, 1.0f, 0.0f};
        FakePrints()[kOtherCutawaySource] = {0.0f, 0.95f, 0.312f};
        const Document alike = WithCutaways(20, 60, 120, 160);
        TimelineContentMeasures printed = PrintedShots(alike);
        Check(printed.shots_measured && printed.printer == "fake-print" &&
                  printed.prints.size() == printed.shots.size(),
              "every shot is printed: " + printed.shots_error);
        const TimelineCheckReport report = RunWith(alike, forbidden, &printed);
        const std::string json = SerializeTimelineCheck(report);
        Check(
            StatusOf(report, "repeated_shots") == TimelineCheckStatus::Failed &&
                json.find(R"("count":1,)") != std::string::npos &&
                json.find(R"("reason":"look_alike","distance":0.316)") !=
                    std::string::npos,
            "the two close cutaways are one pair, with its distance: " + json);
        FakePrints()[kOtherCutawaySource] = {0.0f, 0.0f, 1.0f};
        TimelineContentMeasures apart = PrintedShots(alike);
        Check(StatusOf(RunWith(alike, forbidden, &apart), "repeated_shots") ==
                  TimelineCheckStatus::Passed,
              "cutaways that look apart pass");
        Check(StatusOf(RunWith(alike, Parse(R"({"repeated_shots":"allowed"})"),
                               &printed),
                       "repeated_shots") == TimelineCheckStatus::NotRun,
              "allowed lists the pairs and judges none");
        FakePrints().clear();
    });

    // GF8 -- docs/roadmap/GARDE-FOUS-2026-11.md. A delivery of 2 December
    // 2026: 39/100 on a filled 1:1 left one column of black.
    Test("GF8: a framing past the picture's reach leaves an edge bare", [] {
        Check(Find(Run(Declined({39, 100})), "uncovered_edges") == nullptr,
              "uncovered_edges is not listed unasked");
        const TimelinePolicy forbidden =
            Parse(R"({"uncovered_edges":"forbidden"})");
        Check(forbidden.uncovered_edges == FindingRule::Forbidden &&
                  forbidden.name == "custom",
              "the key is read, and makes the policy custom");
        const TimelineCheckReport past = Run(Declined({39, 100}), forbidden);
        const std::string json = SerializeTimelineCheck(past);
        Check(
            StatusOf(past, "uncovered_edges") == TimelineCheckStatus::Failed &&
                json.find(R"("first_frame":0,"frames":50,)"
                          R"("uncovered":{"left":1,"top":0,"right":0,)"
                          R"("bottom":0})") != std::string::npos &&
                json.find(R"("uncovered_edges":"forbidden")") !=
                    std::string::npos,
            "39/100 pushes the picture right and leaves the left column "
            "bare for the whole clip: " +
                json);
        Check(StatusOf(Run(Declined({7, 18}), forbidden), "uncovered_edges") ==
                  TimelineCheckStatus::Passed,
              "7/18, the reach of a 16:9 filled into a square, covers it");
        Check(StatusOf(Run(Declined({0, 1}, FramingMode::Fit), forbidden),
                       "uncovered_edges") == TimelineCheckStatus::Failed,
              "a 16:9 left in fit in a square shows its bands");
        Check(StatusOf(Run(Declined({39, 100}),
                           Parse(R"({"uncovered_edges":"allowed"})")),
                       "uncovered_edges") == TimelineCheckStatus::Passed,
              "allowed lists the stretches and judges none");
        Check(Refusal(R"({"uncovered_edges":"sometimes"})") ==
                  "'policy.uncovered_edges' must be \"forbidden\" or "
                  "\"allowed\"",
              "another word is refused");
    });

    Test("GF8: an animated reframe is bare only where it drifts past", [] {
        Document document = Declined({0, 1});
        DocumentClip& clip = document.sequence.tracks[0].clips[0];
        ClipParameterAnimation drift;
        drift.parameter = ClipAnimatedParameter::FramingPositionX;
        ClipKeyframe start;
        start.id = "01KA00000000000000000000K1";
        start.time = RationalTime(0, 25);
        start.value = {0, 1};
        ClipKeyframe end = start;
        end.id = "01KA00000000000000000000K2";
        end.time = RationalTime(49, 25);
        end.value = {49, 100};
        drift.keyframes = {start, end};
        clip.animation = {drift};
        const TimelineCheckReport report =
            Run(document, Parse(R"({"uncovered_edges":"forbidden"})"));
        const TimelineCheckResult* check = Find(report, "uncovered_edges");
        Check(check != nullptr && check->status == TimelineCheckStatus::Failed,
              "the drift past 7/18 fails");
        const Value* stretches =
            check != nullptr ? check->evidence.Find("stretches") : nullptr;
        bool tail = false;
        if (stretches != nullptr && stretches->AsArray().size() == 1) {
            const Value& stretch = stretches->AsArray()[0];
            int64_t first = -1;
            int64_t frames = -1;
            stretch.Find("first_frame")->AsInt64(first);
            stretch.Find("frames")->AsInt64(frames);
            // Linear from 0 to 49/100 over 49 frames: past 7/18 from frame
            // 39 (0.39), to the end.
            tail = first == 39 && first + frames == 50;
        }
        Check(tail, "only the frames past the reach are bare, to the end: " +
                        SerializeTimelineCheck(report));
    });

    Test("GF8: a picture inset over a filled one leaves nothing bare", [] {
        Document document = Declined({0, 1});
        DocumentClip inset = document.sequence.tracks[0].clips[0];
        inset.id = kInsetClip;
        inset.framing.scale = {1, 2};
        DocumentTrack top;
        top.id = kInsetTrack;
        top.kind = "video";
        top.index = 1;
        top.clips = {inset};
        document.sequence.tracks.push_back(top);
        const TimelinePolicy forbidden =
            Parse(R"({"uncovered_edges":"forbidden"})");
        Check(StatusOf(Run(document, forbidden), "uncovered_edges") ==
                  TimelineCheckStatus::Passed,
              "the filled clip under the inset covers its bands");
        document.sequence.tracks[0].clips.clear();
        const TimelineCheckReport alone = Run(document, forbidden);
        const std::string json = SerializeTimelineCheck(alone);
        Check(
            StatusOf(alone, "uncovered_edges") == TimelineCheckStatus::Failed &&
                json.find("\"clip_id\":\"" + kInsetClip + "\"") !=
                    std::string::npos,
            "the inset alone leaves its edges bare, named: " + json);
    });

    Test("GF8: a graphic with alpha over a fit shot hides none of its bands",
         [] {
             Document document = Declined({0, 1}, FramingMode::Fit);
             AddTopPicture(document, "01KA00000000000000000000P1",
                           "01KA00000000000000000000P2",
                           "01KA00000000000000000000P3", 1080, 1080, "rgba");
             const TimelineCheckReport report =
                 Run(document, Parse(R"({"uncovered_edges":"forbidden"})"));
             const std::string json = SerializeTimelineCheck(report);
             Check(StatusOf(report, "uncovered_edges") ==
                           TimelineCheckStatus::Failed &&
                       json.find("\"clip_id\":\"" + kWideClip + "\"") !=
                           std::string::npos,
                   "the full-frame PNG lets the bands show, named under the "
                   "fit shot below it: " +
                       json);
             document.library.back().pixel_format = "yuv420p";
             Check(StatusOf(Run(document,
                                Parse(R"({"uncovered_edges":"forbidden"})")),
                            "uncovered_edges") == TimelineCheckStatus::Passed,
                   "the same picture without alpha covers the frame");
         });

    Test("GF8: an inset over a fit shot names the fit shot, not the inset", [] {
        Document document = Declined({0, 1}, FramingMode::Fit);
        DocumentClip inset = document.sequence.tracks[0].clips[0];
        inset.id = kInsetClip;
        inset.framing.mode = FramingMode::Fill;
        inset.framing.scale = {1, 2};
        DocumentTrack top;
        top.id = kInsetTrack;
        top.kind = "video";
        top.index = 1;
        top.clips = {inset};
        document.sequence.tracks.push_back(top);
        const TimelineCheckReport report =
            Run(document, Parse(R"({"uncovered_edges":"forbidden"})"));
        const std::string json = SerializeTimelineCheck(report);
        Check(StatusOf(report, "uncovered_edges") ==
                      TimelineCheckStatus::Failed &&
                  json.find("\"clip_id\":\"" + kWideClip + "\"") !=
                      std::string::npos &&
                  json.find("\"clip_id\":\"" + kInsetClip + "\"") ==
                      std::string::npos &&
                  json.find(R"("uncovered":{"left":0,"top":236,)") !=
                      std::string::npos,
              "the bands are the fit shot's, and it is the one named: " + json);
    });

    Test("GF8: a frame a clip cannot be measured on is not judged", [] {
        Document document = Declined({0, 1}, FramingMode::Fit);
        AddTopPicture(document, "01KA00000000000000000000U1",
                      "01KA00000000000000000000U2",
                      "01KA00000000000000000000U3", 1080, 1080, "yuv420p",
                      false);
        const TimelineCheckReport report =
            Run(document, Parse(R"({"uncovered_edges":"forbidden"})"));
        const std::string json = SerializeTimelineCheck(report);
        Check(
            StatusOf(report, "uncovered_edges") ==
                    TimelineCheckStatus::NotRun &&
                json.find(R"("not_measured":["01KA00000000000000000000U2"])") !=
                    std::string::npos,
            "an unprobed clip on top is not taken away: the frames are "
            "not judged, never failed on the clip under it: " +
                json);
    });

    Test("GF8: a clip fading in over nothing is not a bare edge", [] {
        Document document = Declined({0, 1});
        document.sequence.tracks[0].clips[0].opacity = {1, 2};
        Check(
            StatusOf(Run(document, Parse(R"({"uncovered_edges":"forbidden"})")),
                     "uncovered_edges") == TimelineCheckStatus::Passed,
            "a filled clip at half opacity is a fade, not a band");
    });

    Test("RT2: the cutaway keys of a policy", [] {
        const TimelinePolicy policy = Parse(
            R"({"cutaway_min":{"value":3,"rate":1},)"
            R"("unsteady_cutaways":"forbidden","opening_cutaway":"allowed"})");
        Check(policy.name == "custom" &&
                  policy.cutaway_min == RationalTime(3, 1) &&
                  policy.unsteady_cutaways == FindingRule::Forbidden &&
                  policy.opening_cutaway == FindingRule::Allowed,
              "the three keys are read, and make the policy custom");
        Check(PolicyReadsShotQuality(policy) &&
                  !PolicyReadsShotQuality(
                      Parse(R"({"cutaway_min":{"value":3,"rate":1}})")),
              "only unsteady_cutaways reads the shot quality caches");
        Check(Refusal(R"({"cutaway_min":{"value":0,"rate":25}})") ==
                  "'policy.cutaway_min' must be longer than zero",
              "a minimum of nothing is refused");
        Check(Refusal(R"({"unsteady_cutaways":"never"})") ==
                  "'policy.unsteady_cutaways' must be \"forbidden\" or "
                  "\"allowed\"",
              "a rule is forbidden or allowed");
        const std::string json =
            SerializeTimelineCheck(Run(WithCutaways(20, 60, 100, 200), policy));
        Check(json.find(R"("cutaway_min":{"value":3,"rate":1})") !=
                      std::string::npos &&
                  json.find(R"("unsteady_cutaways":"forbidden")") !=
                      std::string::npos &&
                  json.find(R"("opening_cutaway":"allowed")") !=
                      std::string::npos,
              "the report says what it was judged against: " + json);
        Check(Find(Run(WithCutaways(20, 60, 100, 200)), "short_cutaways") ==
                      nullptr &&
                  Find(Run(WithCutaways(20, 60, 100, 200)),
                       "unsteady_cutaways") == nullptr,
              "a policy that names none lists none");
    });

    Test("RT2: a cutaway too short to be read", [] {
        const TimelinePolicy policy =
            Parse(R"({"cutaway_min":{"value":3,"rate":1}})");
        const TimelineCheckReport report =
            Run(WithCutaways(20, 60, 100, 200), policy);
        const std::string json = SerializeTimelineCheck(report);
        Check(
            StatusOf(report, "short_cutaways") == TimelineCheckStatus::Failed &&
                json.find(R"("minimum_frames":75)") != std::string::npos &&
                json.find(R"("cutaways":2,"count":1)") != std::string::npos &&
                json.find(R"("first_frame":20,"frames":40,"cutaway":true)") !=
                    std::string::npos,
            "1.6 s of cutaway is under 3 s, 4 s is not: " + json);
        Check(StatusOf(Run(WithCutaways(20, 60, 100, 200),
                           Parse(R"({"cutaway_min":{"value":8,"rate":5}})")),
                       "short_cutaways") == TimelineCheckStatus::Passed,
              "40 frames last 1.6 s exactly");
    });

    Test("RT2: a film that opens on a cutaway", [] {
        const TimelinePolicy forbidden =
            Parse(R"({"opening_cutaway":"forbidden"})");
        const TimelineCheckReport opens =
            Run(WithCutaways(0, 40, 100, 140), forbidden);
        Check(
            StatusOf(opens, "opening_cutaway") == TimelineCheckStatus::Failed &&
                Find(opens, "opening_cutaway")->reason.find(kCutaway) !=
                    std::string::npos,
            "the first frame is a cutaway's");
        Check(StatusOf(Run(WithCutaways(20, 60, 100, 140), forbidden),
                       "opening_cutaway") == TimelineCheckStatus::Passed,
              "the interview first, then the cutaway");
        const TimelineCheckReport allowed =
            Run(WithCutaways(0, 40, 100, 140),
                Parse(R"({"opening_cutaway":"allowed"})"));
        Check(
            StatusOf(allowed, "opening_cutaway") == TimelineCheckStatus::NotRun,
            "allowed, the opening is listed and judged by none");
        // Completeness on that check alone: an allowed rule never blocks it.
        TimelineCheckReport alone;
        alone.policy = Parse(R"({"opening_cutaway":"allowed"})");
        alone.checks = {*Find(allowed, "opening_cutaway")};
        Check(alone.Complete(),
              "an allowed opening leaves the report complete");
    });

    Test("RT2: a cutaway that comes in on a jolt", [] {
        const Document document = WithMeasurableCutaways(20, 60, 100, 200);
        const TimelinePolicy policy =
            Parse(R"({"unsteady_cutaways":"forbidden"})");
        // The second cutaway reads its rush from 8 s to 12 s. The camera
        // pans between the samples 30 and 33 (7.5 to 8.25 s), under the
        // cutaway's first half second; its last, 11.5 to 12 s, is still.
        const TimelineContentMeasures shaky =
            CutawayCaches({{kCutawaySource, CutawayReport(kCutawaySource)},
                           {kOtherCutawaySource,
                            CutawayReport(kOtherCutawaySource, 31, 34)}});
        const TimelineCheckReport report = RunWith(document, policy, &shaky);
        const std::string json = SerializeTimelineCheck(report);
        Check(
            StatusOf(report, "unsteady_cutaways") ==
                    TimelineCheckStatus::Failed &&
                json.find(R"("count":1,"unmeasured":0)") != std::string::npos &&
                json.find(R"("entry":"unsteady","exit":"steady")") !=
                    std::string::npos &&
                json.find(R"("entry":"steady","exit":"steady")") !=
                    std::string::npos &&
                json.find(R"("nearest_window")") != std::string::npos,
            "the entry is in the pan, the exit and the other cutaway "
            "still: " +
                json);
        const TimelineContentMeasures still =
            CutawayCaches({{kCutawaySource, CutawayReport(kCutawaySource)},
                           {kOtherCutawaySource,
                            CutawayReport(kOtherCutawaySource, 40, 44)}});
        Check(StatusOf(RunWith(document, policy, &still),
                       "unsteady_cutaways") == TimelineCheckStatus::Passed,
              "a pan in the middle of a cutaway is the author's: it passes");
        Check(StatusOf(
                  RunWith(document, Parse(R"({"unsteady_cutaways":"allowed"})"),
                          &shaky),
                  "unsteady_cutaways") == TimelineCheckStatus::NotRun,
              "allowed, the cutaways are listed and judged by none");
        Check(StatusOf(Run(document, policy), "unsteady_cutaways") ==
                  TimelineCheckStatus::NotRun,
              "without the caches the check does not run");
    });

    Test("RT2: a cutaway not measured is named, never failed", [] {
        const Document document = WithMeasurableCutaways(20, 60, 100, 200);
        const TimelinePolicy policy =
            Parse(R"({"unsteady_cutaways":"forbidden"})");
        TimelineContentMeasures missing =
            CutawayCaches({{kCutawaySource, CutawayReport(kCutawaySource)}});
        missing.shot_quality_missing[kOtherCutawaySource] =
            "no shot quality analysis";
        const TimelineCheckReport report = RunWith(document, policy, &missing);
        const std::string json = SerializeTimelineCheck(report);
        Check(
            StatusOf(report, "unsteady_cutaways") ==
                    TimelineCheckStatus::NotRun &&
                Find(report, "unsteady_cutaways")
                        ->reason.find("analyze_shot_quality") !=
                    std::string::npos &&
                json.find(R"("to_analyze":[{"media_id":")" +
                          kOtherCutawaySource +
                          R"(","source_in":{"value":200,"rate":25},)"
                          R"("duration":{"value":100,"rate":25}}])") !=
                    std::string::npos,
            "the cutaway without a cache is to analyse, by its range: " + json);
        TimelineCheckReport alone;
        alone.policy = policy;
        alone.checks = {*Find(report, "unsteady_cutaways")};
        Check(!alone.Complete(), "a forbidden check not run is incomplete");

        // An analysis of ranges that stops before the cutaway.
        ShotQualityReport partial = CutawayReport(kOtherCutawaySource);
        partial.samples.resize(20);
        partial.complete = false;
        partial.coverage = {{0, 20}};
        const TimelineContentMeasures ranged =
            CutawayCaches({{kCutawaySource, CutawayReport(kCutawaySource)},
                           {kOtherCutawaySource, partial}});
        const TimelineCheckReport outside = RunWith(document, policy, &ranged);
        Check(StatusOf(outside, "unsteady_cutaways") ==
                      TimelineCheckStatus::NotRun &&
                  SerializeTimelineCheck(outside).find(
                      "outside what the analysis of ranges measured") !=
                      std::string::npos,
              "a cutaway outside what was measured is unmeasured");
    });

    Test("RT2: a held frame is steady without a measure", [] {
        Document document = WithMeasurableCutaways(20, 60, 100, 200);
        for (DocumentTrack& track : document.sequence.tracks) {
            for (DocumentClip& clip : track.clips) {
                if (clip.id == kOtherCutaway) clip.speed = {0, 1};
            }
        }
        const TimelineContentMeasures caches =
            CutawayCaches({{kCutawaySource, CutawayReport(kCutawaySource)}});
        const TimelineCheckReport report = RunWith(
            document, Parse(R"({"unsteady_cutaways":"forbidden"})"), &caches);
        Check(StatusOf(report, "unsteady_cutaways") ==
                      TimelineCheckStatus::Passed &&
                  SerializeTimelineCheck(report).find(
                      R"("entry":"held","exit":"held")") != std::string::npos,
              "a freeze moves nothing: " + SerializeTimelineCheck(report));
    });

    if (failures != 0) {
        std::cerr << failures << " failure(s)\n";
        return 1;
    }
    return 0;
}
