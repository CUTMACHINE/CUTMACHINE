#pragma once

// JT2 -- docs/roadmap/JETONS-2026-11.md. The colour every token of the
// interface is written in, on its own so that the hand-written UiTheme.h and
// the generated UiTokens.h can both name it: UiTheme.h includes UiTokens.h
// (JT3), which therefore cannot include UiTheme.h back. Channels in [0, 1],
// as UiTheme.h has always written them; the display list and AppKit take
// them through UiThemeAppKit.h and the renderer.

namespace ui::theme {

struct Color {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

}  // namespace ui::theme
