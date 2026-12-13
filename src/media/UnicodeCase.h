#pragma once

// TX4 -- text-transform for the portable text measurer: Unicode's full case
// mappings without a locale, as Core Foundation applies them on the Mac
// (CFStringUppercase, CFStringLowercase and CFStringCapitalize with no
// locale), so that a text in capitals breaks where the Mac breaks it. The
// tables are generated from the Unicode Character Database
// (tools/unicode-case/generate.py, UnicodeCaseData.cc).

#include <cstddef>
#include <cstdint>
#include <string>

// UTF-8 to code points; false on a malformed sequence, an overlong form or a
// surrogate.
bool DecodeUtf8(const std::string& text, std::u32string& out);
std::string EncodeUtf8(const std::u32string& text);

// Each character's full uppercase mapping: "straße" is "STRASSE".
std::u32string UnicodeUppercase(const std::u32string& text);

// Each character's full lowercase mapping. A capital sigma becomes the final
// form when it follows a cased letter and no cased letter follows it, marks,
// modifiers and apostrophes skipped but not spaces, as Core Foundation
// decides it: "ΟΔΟΣ ΣΑΣ" is "οδος σας".
std::u32string UnicodeLowercase(const std::u32string& text);

// Core Foundation's capitalize: a character takes its titlecase when no
// letter stands before it -- apostrophes, marks, format characters and
// modifiers skipped, so "c'est" is one word while "18h30" becomes "18H30"
// -- and every other character its lowercase.
std::u32string UnicodeCapitalize(const std::u32string& text);

// The Unicode version of the tables.
const char* UnicodeCaseVersion();

namespace unicode_case_data {

// Code points first, first + stride, ... last map to themselves plus delta.
struct CaseRun {
    char32_t first;
    char32_t last;
    int32_t delta;
    int32_t stride;
};

// A full mapping to up to three code points, zero-padded.
struct CaseSpecial {
    char32_t code;
    char32_t target[3];
};

extern const char kVersion[];
extern const CaseRun kUpper[];
extern const size_t kUpperCount;
extern const CaseRun kLower[];
extern const size_t kLowerCount;
// The titlecase mappings that differ from the uppercase ones.
extern const CaseRun kTitleExceptions[];
extern const size_t kTitleExceptionsCount;
extern const CaseSpecial kUpperFull[];
extern const size_t kUpperFullCount;
extern const CaseSpecial kLowerFull[];
extern const size_t kLowerFullCount;
extern const CaseSpecial kTitleFull[];
extern const size_t kTitleFullCount;

}  // namespace unicode_case_data
