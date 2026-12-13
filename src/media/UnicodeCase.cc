#include "UnicodeCase.h"

#include <hb.h>

#include <algorithm>

namespace {

using unicode_case_data::CaseRun;
using unicode_case_data::CaseSpecial;

// The run that maps `code`, null when none does: runs are sorted by their
// first code point and never interleave (the generator checks it).
const CaseRun* FindRun(const CaseRun* runs, size_t count, char32_t code) {
    const CaseRun* end = runs + count;
    const CaseRun* after = std::upper_bound(
        runs, end, code,
        [](char32_t value, const CaseRun& run) { return value < run.first; });
    if (after == runs) {
        return nullptr;
    }
    const CaseRun* run = after - 1;
    if (code > run->last ||
        (code - run->first) % static_cast<char32_t>(run->stride) != 0) {
        return nullptr;
    }
    return run;
}

const CaseSpecial* FindSpecial(const CaseSpecial* entries, size_t count,
                               char32_t code) {
    const CaseSpecial* end = entries + count;
    const CaseSpecial* found = std::lower_bound(
        entries, end, code, [](const CaseSpecial& entry, char32_t value) {
            return entry.code < value;
        });
    return found != end && found->code == code ? found : nullptr;
}

char32_t Simple(const CaseRun* runs, size_t count, char32_t code) {
    const CaseRun* run = FindRun(runs, count, code);
    return run != nullptr
               ? static_cast<char32_t>(static_cast<int64_t>(code) + run->delta)
               : code;
}

bool AppendSpecial(const CaseSpecial* entries, size_t count, char32_t code,
                   std::u32string& out) {
    const CaseSpecial* special = FindSpecial(entries, count, code);
    if (special == nullptr) {
        return false;
    }
    for (char32_t target : special->target) {
        if (target != 0) {
            out.push_back(target);
        }
    }
    return true;
}

void AppendUpper(char32_t code, std::u32string& out) {
    using namespace unicode_case_data;
    if (!AppendSpecial(kUpperFull, kUpperFullCount, code, out)) {
        out.push_back(Simple(kUpper, kUpperCount, code));
    }
}

void AppendTitle(char32_t code, std::u32string& out) {
    using namespace unicode_case_data;
    if (AppendSpecial(kTitleFull, kTitleFullCount, code, out)) {
        return;
    }
    if (FindRun(kTitleExceptions, kTitleExceptionsCount, code) != nullptr) {
        out.push_back(Simple(kTitleExceptions, kTitleExceptionsCount, code));
        return;
    }
    out.push_back(Simple(kUpper, kUpperCount, code));
}

hb_unicode_general_category_t Category(char32_t code) {
    return hb_unicode_general_category(hb_unicode_funcs_get_default(), code);
}

bool IsLetter(char32_t code) {
    switch (Category(code)) {
        case HB_UNICODE_GENERAL_CATEGORY_UPPERCASE_LETTER:
        case HB_UNICODE_GENERAL_CATEGORY_LOWERCASE_LETTER:
        case HB_UNICODE_GENERAL_CATEGORY_TITLECASE_LETTER:
        case HB_UNICODE_GENERAL_CATEGORY_MODIFIER_LETTER:
        case HB_UNICODE_GENERAL_CATEGORY_OTHER_LETTER:
            return true;
        default:
            return false;
    }
}

// Unicode's Cased, read from the categories and the mappings: a capital, a
// small or a title letter, or anything with another case (the circled
// letters, small capitals of other categories).
bool IsCased(char32_t code) {
    using namespace unicode_case_data;
    switch (Category(code)) {
        case HB_UNICODE_GENERAL_CATEGORY_UPPERCASE_LETTER:
        case HB_UNICODE_GENERAL_CATEGORY_LOWERCASE_LETTER:
        case HB_UNICODE_GENERAL_CATEGORY_TITLECASE_LETTER:
            return true;
        default:
            return Simple(kUpper, kUpperCount, code) != code ||
                   Simple(kLower, kLowerCount, code) != code;
    }
}

// What Core Foundation skips around a letter, measured on macOS 26: marks
// (not the spacing ones), format characters, modifier letters and symbols,
// and the two apostrophes ' and ’ -- less than Unicode's Case_Ignorable,
// which also lets through ".", ":" and the like.
bool IsCaseIgnorable(char32_t code) {
    switch (Category(code)) {
        case HB_UNICODE_GENERAL_CATEGORY_NON_SPACING_MARK:
        case HB_UNICODE_GENERAL_CATEGORY_ENCLOSING_MARK:
        case HB_UNICODE_GENERAL_CATEGORY_FORMAT:
        case HB_UNICODE_GENERAL_CATEGORY_MODIFIER_LETTER:
        case HB_UNICODE_GENERAL_CATEGORY_MODIFIER_SYMBOL:
            return true;
        default:
            return code == 0x0027 || code == 0x2019;
    }
}

// A capital sigma at `index` takes its final form after a cased letter
// when no cased letter follows, the characters above skipped both ways:
// "ΑΣ Β" and "ΑΣ.Β" end in ς, "ΑΣ'Β" keeps σ.
bool IsFinalSigma(const std::u32string& text, size_t index) {
    size_t before = index;
    while (before > 0 && IsCaseIgnorable(text[before - 1])) {
        --before;
    }
    if (before == 0 || !IsCased(text[before - 1])) {
        return false;
    }
    size_t after = index + 1;
    while (after < text.size() && IsCaseIgnorable(text[after])) {
        ++after;
    }
    return after == text.size() || !IsCased(text[after]);
}

void AppendLower(const std::u32string& text, size_t index,
                 std::u32string& out) {
    using namespace unicode_case_data;
    const char32_t code = text[index];
    if (code == 0x03A3 && IsFinalSigma(text, index)) {
        out.push_back(0x03C2);
        return;
    }
    if (!AppendSpecial(kLowerFull, kLowerFullCount, code, out)) {
        out.push_back(Simple(kLower, kLowerCount, code));
    }
}

// Whether `index` starts a word for capitalize: no letter before it, once
// the characters IsCaseIgnorable names are skipped ("a^b" gives "A^b",
// "a.b" "A.B").
bool StartsWord(const std::u32string& text, size_t index) {
    size_t before = index;
    while (before > 0 && IsCaseIgnorable(text[before - 1])) {
        --before;
    }
    return before == 0 || !IsLetter(text[before - 1]);
}

}  // namespace

bool DecodeUtf8(const std::string& text, std::u32string& out) {
    out.clear();
    out.reserve(text.size());
    size_t index = 0;
    while (index < text.size()) {
        const auto lead = static_cast<unsigned char>(text[index]);
        size_t length = 0;
        char32_t code = 0;
        char32_t minimum = 0;
        if (lead < 0x80) {
            out.push_back(lead);
            ++index;
            continue;
        }
        if ((lead & 0xE0) == 0xC0) {
            length = 2;
            code = lead & 0x1F;
            minimum = 0x80;
        } else if ((lead & 0xF0) == 0xE0) {
            length = 3;
            code = lead & 0x0F;
            minimum = 0x800;
        } else if ((lead & 0xF8) == 0xF0) {
            length = 4;
            code = lead & 0x07;
            minimum = 0x10000;
        } else {
            return false;
        }
        if (index + length > text.size()) {
            return false;
        }
        for (size_t at = 1; at < length; ++at) {
            const auto next = static_cast<unsigned char>(text[index + at]);
            if ((next & 0xC0) != 0x80) {
                return false;
            }
            code = (code << 6) | (next & 0x3F);
        }
        if (code < minimum || code > 0x10FFFF ||
            (code >= 0xD800 && code <= 0xDFFF)) {
            return false;
        }
        out.push_back(code);
        index += length;
    }
    return true;
}

std::string EncodeUtf8(const std::u32string& text) {
    std::string out;
    out.reserve(text.size());
    for (char32_t code : text) {
        if (code < 0x80) {
            out.push_back(static_cast<char>(code));
        } else if (code < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (code >> 6)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else if (code < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (code >> 12)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (code >> 18)));
            out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
    }
    return out;
}

std::u32string UnicodeUppercase(const std::u32string& text) {
    std::u32string out;
    out.reserve(text.size());
    for (char32_t code : text) {
        AppendUpper(code, out);
    }
    return out;
}

std::u32string UnicodeLowercase(const std::u32string& text) {
    std::u32string out;
    out.reserve(text.size());
    for (size_t index = 0; index < text.size(); ++index) {
        AppendLower(text, index, out);
    }
    return out;
}

std::u32string UnicodeCapitalize(const std::u32string& text) {
    std::u32string out;
    out.reserve(text.size());
    for (size_t index = 0; index < text.size(); ++index) {
        if (StartsWord(text, index)) {
            AppendTitle(text[index], out);
        } else {
            AppendLower(text, index, out);
        }
    }
    return out;
}

const char* UnicodeCaseVersion() { return unicode_case_data::kVersion; }
