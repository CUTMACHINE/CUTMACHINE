// GF5 -- docs/roadmap/GARDE-FOUS-2026-11.md. Vision's image feature print
// as the engine's shot printer (ShotPrint.h). Runs on the Mac, without any
// remote service, on the JPEG the engine renders of a shot.
//
// The revision is named rather than left to the system's default: a print
// of another revision does not compare, and the threshold the repeated-shot
// check uses was measured on revision 2.

#include "ShotPrint.h"

#import <Foundation/Foundation.h>
#import <Vision/Vision.h>

namespace {

bool VisionPrintShot(const std::string& encodedImage, std::vector<float>& print,
                     std::string& name, std::string& error) {
    print.clear();
    error.clear();
    name = "vision-feature-print-2";
    if (encodedImage.empty()) {
        error = "the shot printer was handed an empty picture";
        return false;
    }
    @autoreleasepool {
        NSData* data = [NSData dataWithBytes:encodedImage.data()
                                      length:encodedImage.size()];
        VNGenerateImageFeaturePrintRequest* request =
            [[VNGenerateImageFeaturePrintRequest alloc] init];
        request.revision = VNGenerateImageFeaturePrintRequestRevision2;
        VNImageRequestHandler* handler =
            [[VNImageRequestHandler alloc] initWithData:data options:@{}];
        NSError* failure = nil;
        if (![handler performRequests:@[ request ] error:&failure]) {
            error = std::string("Vision could not print the shot: ") +
                    (failure != nil ? failure.localizedDescription.UTF8String
                                    : "no reason given");
            return false;
        }
        VNFeaturePrintObservation* observation =
            (VNFeaturePrintObservation*)request.results.firstObject;
        if (observation == nil ||
            observation.elementType != VNElementTypeFloat ||
            observation.data.length !=
                observation.elementCount * sizeof(float)) {
            error = "Vision returned no feature print of floats for the shot";
            return false;
        }
        const float* values = static_cast<const float*>(observation.data.bytes);
        print.assign(values, values + observation.elementCount);
    }
    return true;
}

}  // namespace

void InstallShotPrinter() { SetShotPrinter(&VisionPrintShot); }
