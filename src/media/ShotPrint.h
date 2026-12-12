#pragma once

// GF5 -- docs/roadmap/GARDE-FOUS-2026-11.md. What a shot looks like, as a
// vector two shots can be compared by.
//
// The author, 27 November 2026, on the bench's films monté en un coup: "il faut
// pas qu'il y ait des plans qui se répètent". No film showed the same range
// of a rush twice; three different rushes showed the same close-up of the
// person filmed, and the model that chose them had read three descriptions,
// not three pictures. The interview procedure already said it ("deux rushes de
// la même scène au même cadre se voient comme le même plan"), and nothing
// could measure it: a pixel comparison (SSIM) ranked the pair nowhere,
// since a hand-held close-up never lands on the same pixels twice.
//
// An image feature print can: on the bench, the three close-ups were the
// closest pairs of their film. On macOS the printer is Vision's
// (ShotPrintVision.mm), installed at startup like the face finder
// (FaceFinder.h). The model only knows the slot: a test installs a printer
// of its own, and a process without one (the build without a window, under
// Linux) says the check could not run instead of guessing.
//
// The printer reads the encoded picture the engine already renders for a
// model (CaptureSourceFrame: a JPEG of the shot as the sequence frames it)
// and returns a unit vector. Its name goes into the report, since two
// printers' distances do not compare. Nothing here is an operation, and a
// print is never stored in the document.

#include <atomic>
#include <cmath>
#include <cstddef>
#include <string>
#include <vector>

// `name` says which printer and which revision made the print.
using ShotPrinter = bool (*)(const std::string& encodedImage,
                             std::vector<float>& print, std::string& name,
                             std::string& error);

namespace shot_print {
inline std::atomic<ShotPrinter>& Slot() {
    static std::atomic<ShotPrinter> printer{nullptr};
    return printer;
}
}  // namespace shot_print

inline void SetShotPrinter(ShotPrinter printer) {
    shot_print::Slot().store(printer);
}

// Null when this process has no printer (a test that links the model
// alone, the build without a window).
inline ShotPrinter CurrentShotPrinter() { return shot_print::Slot().load(); }

// The Euclidean distance between two prints of one printer, the distance
// Vision's own computeDistance returns for its feature prints (checked on
// the bench's frames: equal to the seventh decimal). A negative value for
// prints of different lengths, which no two prints of one printer are.
inline double ShotPrintDistance(const std::vector<float>& left,
                                const std::vector<float>& right) {
    if (left.size() != right.size() || left.empty()) return -1.0;
    double sum = 0.0;
    for (size_t index = 0; index < left.size(); ++index) {
        const double delta = static_cast<double>(left[index]) - right[index];
        sum += delta * delta;
    }
    return std::sqrt(sum);
}

// Installs Vision's feature print as the printer (ShotPrintVision.mm).
void InstallShotPrinter();
