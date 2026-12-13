// The timeline's display list against the geometry a press finds.
//
// -timelineRenderData drew the clips in main.mm while TimelineView.cc decided
// where a click lands: two codes for one rectangle, and a divergence that
// showed at the mouse and failed no test (AGENTS.md, "Interface"). The list
// is built in portable C++ now (TimelineDrawing.h), so the two are compared
// here, under Linux, without a window: every clip a press can find is drawn
// across exactly the width that finds it, and nothing is drawn past the
// drawable. Vertically the two disagree by one point, measured and pinned
// below until the interface decides which one moves.

#include "TimelineDrawing.h"

#include "EditLog.h"
#include "TimelineView.h"
#include "UiGlyphAtlas.h"
#include "UiTheme.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <string>
#include <variant>
#include <vector>

#include "TestSupport.h"

namespace {

const Ulid kSource = "01KTD000000000000000000001";
const Ulid kVideoTrack = "01KTD000000000000000000002";
const Ulid kAudioTrack = "01KTD000000000000000000003";

Document Fixture() {
    Document document;
    document.sources = {{kSource, "source.mov", {25, 1}, {2500, 25}}};
    document.sequence.tracks = {
        {kVideoTrack,
         "video",
         0,
         {{"01KTD000000000000000000011", kSource, {0, 25}, {50, 25}, {0, 25}},
          {"01KTD000000000000000000012",
           kSource,
           {75, 25},
           {25, 25},
           {100, 25}},
          // Far right: past the drawable, so neither drawn nor found.
          {"01KTD000000000000000000013",
           kSource,
           {0, 25},
           {25, 25},
           {5000, 25}}}},
        {kAudioTrack,
         "audio",
         0,
         {{"01KTD000000000000000000021", kSource, {0, 25}, {50, 25}, {0, 25}}}},
    };
    return document;
}

struct Drawn {
    Document document = Fixture();
    EditLog log;
    TimelineViewport viewport;
    std::vector<ResolvedSlot> requested;
    std::set<Ulid> offline;
    std::map<Ulid, AudioWaveform> waveforms;
    trim::TrimSession trim;
    AgentJournal journal;
    std::vector<Ulid> retime;
    TimelineDrawingInput input;

    Drawn() {
        viewport.view_start = {0, 25};
        viewport.pixels_per_second = 100.0;
        viewport.track_height = 44.0;
        viewport.header_width = 96.0;
        input.document = &document;
        input.shown_document = &document;
        input.viewport = &viewport;
        input.requested = &requested;
        input.offline_source_ids = &offline;
        input.waveforms = &waveforms;
        input.trim_session = &trim;
        input.agent_journal = &journal;
        input.retime_clip_ids = &retime;
        input.width = 900.0;
        input.timeline_height = 300.0;
        input.video_height = 200.0;
        input.duration = {125, 25};
    }
};

bool Near(double left, double right) { return std::abs(left - right) < 1e-9; }

}  // namespace

int main() {
    Test("every clip a press finds is drawn over the rectangle that finds it",
         [] {
             Drawn drawn;
             Project project;
             TimelineInteraction interaction(drawn.document, drawn.log,
                                             drawn.viewport);
             drawn.input.project = &project;
             drawn.input.interaction = &interaction;
             const TimelineRenderData data =
                 BuildTimelineRenderData(drawn.input);
             const std::vector<TimelineClipRect> found = VisibleTimelineClips(
                 drawn.document, drawn.viewport, drawn.input.width,
                 interaction.SelectedClipIds(), std::nullopt);
             Check(!found.empty(), "the fixture has clips in view");
             const double top = drawn.input.video_height;
             for (const TimelineClipRect& clip : found) {
                 const double left =
                     std::max(std::min(clip.x, clip.x + clip.width),
                              drawn.viewport.header_width);
                 const double right = std::min(
                     std::max(clip.x, clip.x + clip.width), drawn.input.width);
                 if (right <= left) continue;
                 // The clip's body: the tallest rectangle drawn across its
                 // whole visible width, starting inside its lane.
                 const MetalRect* body = nullptr;
                 for (const MetalDrawCommand& command : data.overlays) {
                     const auto* rect = std::get_if<MetalRect>(&command);
                     if (rect == nullptr || !Near(rect->x, left) ||
                         !Near(rect->width, right - left) ||
                         rect->height < 10.0)
                         continue;
                     if (rect->y >= top + clip.y &&
                         rect->y < top + clip.y + clip.height &&
                         (body == nullptr || rect->height > body->height))
                         body = rect;
                 }
                 Check(body != nullptr,
                       "clip " + clip.clip_id + " is drawn where it is found");
                 if (body == nullptr) continue;
                 // Measured when the list left main.mm: the body is drawn
                 // from 2 points below the rectangle's top, which already
                 // carries kTimelineClipRowInset, over kTimelineClipBodyHeight
                 // -- so its last point is drawn below what a press finds.
                 // Pinned, not endorsed: closing it moves either pixels (the
                 // window test's capture) or the hit zone, a decision for
                 // the interface. Change kDrawnBelowFound with that fix.
                 constexpr double kDrawnBelowFound = 1.0;
                 const double drawnBottom = body->y + body->height;
                 const double foundBottom = top + clip.y + clip.height;
                 Check(body->y >= top + clip.y &&
                           Near(drawnBottom - foundBottom, kDrawnBelowFound),
                       "clip " + clip.clip_id +
                           "'s body overhangs what a press finds by the "
                           "measured point, no more, no less (drawn " +
                           std::to_string(body->y - top) + "+" +
                           std::to_string(body->height) + ", found " +
                           std::to_string(clip.y) + "+" +
                           std::to_string(clip.height) + ")");
             }
         });

    Test("a clip outside the drawable is neither drawn nor found", [] {
        Drawn drawn;
        Project project;
        TimelineInteraction interaction(drawn.document, drawn.log,
                                        drawn.viewport);
        drawn.input.project = &project;
        drawn.input.interaction = &interaction;
        const TimelineRenderData data = BuildTimelineRenderData(drawn.input);
        const double farX = drawn.viewport.TimeToX({5000, 25});
        Check(farX > drawn.input.width, "the far clip starts past the edge");
        for (const MetalDrawCommand& command : data.overlays) {
            const auto* rect = std::get_if<MetalRect>(&command);
            Check(rect == nullptr || rect->x < drawn.input.width,
                  "nothing is drawn past the drawable's width");
        }
    });

    Test("the timeline is drawn below the monitor, over its whole width", [] {
        Drawn drawn;
        Project project;
        TimelineInteraction interaction(drawn.document, drawn.log,
                                        drawn.viewport);
        drawn.input.project = &project;
        drawn.input.interaction = &interaction;
        const TimelineRenderData data = BuildTimelineRenderData(drawn.input);
        Check(data.video_height == drawn.input.video_height,
              "the monitor keeps the height it was given");
        bool background = false;
        for (const MetalDrawCommand& command : data.overlays) {
            const auto* rect = std::get_if<MetalRect>(&command);
            if (rect != nullptr && Near(rect->x, 0.0) &&
                Near(rect->y, drawn.input.video_height) &&
                Near(rect->width, drawn.input.width) &&
                Near(rect->height, drawn.input.timeline_height))
                background = true;
        }
        Check(background, "the timeline's background spans the drawable");
    });

    // FO1, FO2 -- the rounded rectangle, the
    // clip and the border arrive neutral: a rectangle built either way names
    // none of them, and nothing the timeline draws uses them yet, so the
    // renderer takes its old path for every one of its rectangles and the
    // window test's capture of the timeline stays the same.
    Test("a rectangle names no radius, clip or border unless it is given one",
         [] {
             const MetalRect plain;
             const MetalRect flat{1.0, 2.0, 3.0, 4.0, 0.1f, 0.2f, 0.3f};
             const MetalRect graded{1.0,
                                    2.0,
                                    3.0,
                                    4.0,
                                    ui::theme::kSurfaceControl,
                                    ui::theme::kSurfaceRaised};
             for (const MetalRect* rect : {&plain, &flat, &graded}) {
                 Check(rect->corner_radius == 0.0, "no radius by default");
                 Check(!rect->clip.active(), "no clip by default");
                 Check(rect->border_width == 0.0, "no border by default");
             }
             Check(!MetalClip{}.active(), "an empty clip cuts nothing");
             Check(!MetalClip{4.0, 4.0, 0.0, 10.0, 2.0}.active() &&
                       !MetalClip{4.0, 4.0, 10.0, 0.0, 2.0}.active(),
                   "a clip without area cuts nothing");
             Check(MetalClip{4.0, 4.0, -10.0, 10.0, 0.0}.active(),
                   "a clip given right to left still cuts");
         });

    Test("nothing the timeline draws is rounded, clipped or bordered yet", [] {
        Drawn drawn;
        Project project;
        TimelineInteraction interaction(drawn.document, drawn.log,
                                        drawn.viewport);
        drawn.input.project = &project;
        drawn.input.interaction = &interaction;
        // As much of the clip's stack as the fixture can show: a selected
        // clip on a focused timeline, and an audio clip with its waveform.
        interaction.SelectClip("01KTD000000000000000000011");
        drawn.input.timeline_has_focus = true;
        drawn.waveforms[kSource] =
            AudioWaveform{100, std::vector<float>(10000, 0.5f)};
        const TimelineRenderData data = BuildTimelineRenderData(drawn.input);
        size_t rects = 0;
        size_t shaped = 0;
        for (const MetalDrawCommand& command : data.overlays) {
            const auto* rect = std::get_if<MetalRect>(&command);
            if (rect == nullptr) continue;
            ++rects;
            if (rect->corner_radius != 0.0 || rect->clip.active() ||
                rect->border_width != 0.0)
                ++shaped;
        }
        Check(rects > 50, "the list draws the clips' stacks (" +
                              std::to_string(rects) + " rectangles)");
        Check(shaped == 0, std::to_string(shaped) +
                               " rectangles use a radius, a clip or a border");
    });

    // Out of lot -- the author, 4 December 2026: "une ligne pour le gain sur
    // les clips audio comme dans Resolve et la représentation de la waveform
    // qui grossit comme dans Resolve". A1's clip, its waveform a steady quarter
    // of full scale, drawn at three gains.
    Test("an audio clip's waveform grows with its gain, under its line", [] {
        const Ulid audioClip = "01KTD000000000000000000021";
        struct Seen {
            double tallest_bar = 0.0;
            bool line = false;
            bool accent_line = false;
        };
        const auto render = [&](EffectParamValue gain, bool dragged) {
            Drawn drawn;
            drawn.document.sequence.tracks[1].clips[0].audio_gain_db = gain;
            Project project;
            TimelineInteraction interaction(drawn.document, drawn.log,
                                            drawn.viewport);
            drawn.input.project = &project;
            drawn.input.interaction = &interaction;
            drawn.waveforms[kSource] =
                AudioWaveform{100, std::vector<float>(10000, 0.25f)};
            if (dragged) {
                TimelineGainDragState state;
                state.press.clip_id = audioClip;
                drawn.input.gain_drag = state;
            }
            const TimelineRenderData data =
                BuildTimelineRenderData(drawn.input);
            // Where the press finds the line (TimelineView.h).
            TimelineAudioFadeRect fade;
            for (const TimelineAudioFadeRect& candidate :
                 VisibleTimelineAudioFades(
                     drawn.document, drawn.viewport, drawn.input.width,
                     VisibleTimelineClips(drawn.document, drawn.viewport,
                                          drawn.input.width, {}, std::nullopt)))
                if (candidate.clip_id == audioClip) fade = candidate;
            const auto is = [](const MetalRect& rect,
                               const ui::theme::Color& color) {
                return std::abs(rect.red - color.r) < 1e-6 &&
                       std::abs(rect.green - color.g) < 1e-6 &&
                       std::abs(rect.blue - color.b) < 1e-6;
            };
            Seen seen;
            for (const MetalDrawCommand& command : data.overlays) {
                const auto* rect = std::get_if<MetalRect>(&command);
                if (rect == nullptr) continue;
                if (is(*rect, ui::theme::kClipWaveform))
                    seen.tallest_bar = std::max(seen.tallest_bar, rect->height);
                const bool atLine =
                    fade.gain_width > 0.0 && Near(rect->x, fade.gain_x) &&
                    Near(rect->width, fade.gain_width) &&
                    Near(rect->y, drawn.input.video_height + fade.gain_y) &&
                    Near(rect->height, ui::theme::kTimelineFadeLineHeight);
                if (atLine && is(*rect, ui::theme::kTimelineGainLine))
                    seen.line = true;
                if (atLine && is(*rect, ui::theme::kTimelineGainLineDragged))
                    seen.accent_line = true;
            }
            return seen;
        };
        const Seen unity = render({0, 1}, false);
        const Seen quieter = render({-6, 1}, false);
        const Seen boosted = render({18, 1}, false);
        const Seen held = render({-6, 1}, true);
        // The clip's rectangle is 41 points, its waveform 32 at full scale.
        Check(Near(unity.tallest_bar, 8.0),
              "0 dB: the waveform as recorded (" +
                  std::to_string(unity.tallest_bar) + ")");
        Check(std::abs(quieter.tallest_bar -
                       (8.0 * std::pow(10.0, -6.0 / 20.0))) < 1e-9,
              "-6 dB: half as tall, the level the clip plays at (" +
                  std::to_string(quieter.tallest_bar) + ")");
        Check(Near(boosted.tallest_bar, 32.0),
              "+18 dB: as tall as the body holds (" +
                  std::to_string(boosted.tallest_bar) + ")");
        Check(unity.line && quieter.line && !quieter.accent_line,
              "the gain line is drawn where the press finds it");
        Check(held.accent_line && !held.line,
              "dragged, the line takes the interaction accent");
    });

    // TEXTE-UI-2026-12 TU3 -- the ruler's graduations and a marker's note are
    // measured by the atlas that draws them (UiGlyphAtlas.h), here as on the
    // Mac; under Linux in Inter, whose figures are proportional.
    Test("every ruler timecode fits the width its graduation gives it", [] {
        using ui::glyph_atlas::LabelWidth;
        Drawn drawn;
        // Ends on 00:00:31:16, whose ones are Inter's narrowest figures:
        // there the graduations in view, from 00:00:00:00, are wider than
        // the end (64 points against 59 in Inter Bold 10).
        drawn.input.duration = {791, 25};
        Project project;
        TimelineInteraction interaction(drawn.document, drawn.log,
                                        drawn.viewport);
        drawn.input.project = &project;
        drawn.input.interaction = &interaction;
        Check(LabelWidth("00:00:00:00", MetalFontFace::Mono, true,
                         ui::theme::kFontSizeCaption) > 0.0,
              "the atlas measures the ruler's face");
        const TimelineRenderData data = BuildTimelineRenderData(drawn.input);
        int graduations = 0;
        for (const MetalDrawCommand& command : data.overlays) {
            const auto* text = std::get_if<MetalText>(&command);
            if (text == nullptr || text->text.size() != 11 ||
                text->text[2] != ':' ||
                text->point_size != ui::theme::kFontSizeCaption)
                continue;
            ++graduations;
            const double needed = LabelWidth(text->text, MetalFontFace::Mono,
                                             true, ui::theme::kFontSizeCaption);
            Check(text->face == MetalFontFace::Mono && text->bold &&
                      text->max_width >= needed,
                  text->text + " needs " + std::to_string(needed) +
                      " points and is given " +
                      std::to_string(text->max_width));
        }
        Check(graduations >= 2, "the ruler shows graduations (" +
                                    std::to_string(graduations) + ")");
    });

    Test("a marker's note sits on a box as wide as the note it shows", [] {
        using ui::glyph_atlas::LabelWidth;
        Drawn drawn;
        DocumentMarker marker;
        marker.name = "Plan de coupe";
        marker.time = {50, 25};
        drawn.document.sequence.markers.push_back(marker);
        drawn.input.hovered_marker_id = marker.id;
        Project project;
        TimelineInteraction interaction(drawn.document, drawn.log,
                                        drawn.viewport);
        drawn.input.project = &project;
        drawn.input.interaction = &interaction;
        const TimelineRenderData data = BuildTimelineRenderData(drawn.input);
        const double measured = LabelWidth(marker.name, MetalFontFace::Sans,
                                           false, ui::theme::kFontSizeSmall);
        Check(measured > 0.0, "the atlas measures the note's face");
        const MetalText* note = nullptr;
        for (const MetalDrawCommand& command : data.overlays) {
            const auto* text = std::get_if<MetalText>(&command);
            if (text != nullptr && text->text == marker.name) note = text;
        }
        Check(note != nullptr, "the hovered marker shows its note");
        if (note == nullptr) return;
        Check(note->face == MetalFontFace::Sans && !note->bold &&
                  note->point_size == ui::theme::kFontSizeSmall &&
                  note->max_width >= measured,
              "the note is drawn whole in the face it is measured in");
        // The box: the control surface the note's text starts in, its
        // padding kSpaceS on either side of the measured note.
        const double expected = std::ceil(measured) + 2.0 * ui::theme::kSpaceS;
        bool box = false;
        for (const MetalDrawCommand& command : data.overlays) {
            const auto* rect = std::get_if<MetalRect>(&command);
            if (rect != nullptr &&
                Near(rect->x + ui::theme::kSpaceS, note->x) &&
                std::abs(rect->red - ui::theme::kSurfaceControlHi.r) < 1e-6 &&
                Near(rect->width, expected))
                box = true;
        }
        Check(box, "the note's box is " + std::to_string(expected) +
                       " points wide, the note measured and its padding");
    });

    return failures == 0 ? 0 : 1;
}
