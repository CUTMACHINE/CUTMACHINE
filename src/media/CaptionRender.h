#pragma once

// LG1 -- the drawing of a carton: its lines
// measured and its glyphs traced where CaptionLayout.h puts them, with the
// fonts motion resolves. Installed for every surface of the model by the
// executable, next to the motion renderer (InstallMotionFrameRenderer,
// MotionCli.h).
//
// TEXTE-2026-12 TX7 -- by the engine's own measurer and canvas
// (PortableTextMeasurer, VectorCanvas), on the Mac as under Linux, where
// Core Text and Core Graphics drew it until then.

// Makes CurrentCaptionRenderer() (CaptionRenderer.h) answer.
void InstallCaptionRenderer();
