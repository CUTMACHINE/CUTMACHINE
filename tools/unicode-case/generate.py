#!/usr/bin/env python3
"""TX4 -- writes src/media/UnicodeCaseData.cc from the Unicode Character
Database: the case mappings the portable text measurer applies for
text-transform, without a locale, as Core Foundation does on the Mac.

    python3 -I tools/unicode-case/generate.py UnicodeData.txt \
        SpecialCasing.txt > src/media/UnicodeCaseData.cc

Both files come from https://www.unicode.org/Public/<version>/ucd/; the
version is read from SpecialCasing.txt's first line and written into the
output. Only the unconditional special casings are kept: the final sigma is
decided in UnicodeCase.cc, and locale-dependent rules never apply.
"""

import re
import sys


def read_simple(path):
    """Simple upper, lower and title mappings, by code point."""
    upper, lower, title = {}, {}, {}
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            fields = line.rstrip("\n").split(";")
            if len(fields) < 15:
                continue
            code = int(fields[0], 16)
            if fields[12]:
                upper[code] = int(fields[12], 16)
            if fields[13]:
                lower[code] = int(fields[13], 16)
            # An empty titlecase field means the uppercase mapping.
            if fields[14]:
                title[code] = int(fields[14], 16)
            elif fields[12]:
                title[code] = int(fields[12], 16)
    return upper, lower, title


def read_special(path):
    """Unconditional full mappings: code point -> (lower, title, upper)."""
    special = {}
    version = None
    with open(path, encoding="utf-8") as handle:
        for line in handle:
            if version is None:
                found = re.search(r"SpecialCasing-([\d.]+)\.txt", line)
                if found:
                    version = found.group(1)
            data = line.split("#", 1)[0].strip()
            if not data:
                continue
            fields = [f.strip() for f in data.split(";")]
            # code; lower; title; upper; [condition;]
            if len(fields) > 5 and fields[4]:
                continue
            code = int(fields[0], 16)
            special[code] = tuple(
                [int(c, 16) for c in fields[i].split()] for i in (1, 2, 3))
    return special, version


def runs(mapping, keep_identity=False):
    """Mappings as (first, last, delta, stride) runs: a stride of 2 covers
    the alternating capital and small letters of the Latin and Cyrillic
    extensions."""
    codes = sorted(c for c, t in mapping.items() if keep_identity or t != c)
    out = []
    index = 0
    while index < len(codes):
        first = codes[index]
        delta = mapping[first] - first
        stride = 1
        last = first
        if index + 1 < len(codes):
            gap = codes[index + 1] - first
            if gap in (1, 2) and mapping[codes[index + 1]] - codes[index + 1] == delta:
                stride = gap
        index += 1
        while (index < len(codes) and codes[index] == last + stride
               and mapping[codes[index]] - codes[index] == delta):
            last = codes[index]
            index += 1
        out.append((first, last, delta, stride))
    # The lookup finds a code point's run by binary search on `first`: runs
    # must not interleave.
    for before, after in zip(out, out[1:]):
        if after[0] <= before[1]:
            sys.exit("runs U+%04X and U+%04X interleave" % (before[0], after[0]))
    return out


def emit_runs(name, mapping, keep_identity=False):
    rows = runs(mapping, keep_identity)
    print("const CaseRun %s[] = {" % name)
    for first, last, delta, stride in rows:
        print("    {0x%04X, 0x%04X, %d, %d}," % (first, last, delta, stride))
    print("};")
    print("const size_t %sCount = sizeof(%s) / sizeof(%s[0]);" % (
        name, name, name))
    print()


def emit_special(name, entries):
    print("const CaseSpecial %s[] = {" % name)
    for code, target in sorted(entries.items()):
        padded = target + [0] * (3 - len(target))
        print("    {0x%04X, {%s}}," % (
            code, ", ".join("0x%04X" % c for c in padded)))
    print("};")
    print("const size_t %sCount = sizeof(%s) / sizeof(%s[0]);" % (
        name, name, name))
    print()


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    upper, lower, title = read_simple(sys.argv[1])
    special, version = read_special(sys.argv[2])
    # A full mapping only where it is not the simple one.
    full = {"lower": {}, "title": {}, "upper": {}}
    simple = {"lower": lower, "title": title, "upper": upper}
    for code, targets in special.items():
        for kind, target in zip(("lower", "title", "upper"), targets):
            if target != [simple[kind].get(code, code)]:
                if len(target) > 3:
                    sys.exit("a full mapping longer than three: U+%04X" % code)
                full[kind][code] = target
    # Only the title mappings that are not the uppercase one, a letter that
    # is its own titlecase (U+01C5) included.
    title_only = {c: t for c, t in title.items() if upper.get(c, c) != t}

    print("// Generated by tools/unicode-case/generate.py from the Unicode "
          "Character")
    print("// Database %s (UnicodeData.txt, SpecialCasing.txt). Do not edit."
          % version)
    print()
    print('#include "UnicodeCase.h"')
    print()
    print("namespace unicode_case_data {")
    print()
    print('const char kVersion[] = "%s";' % version)
    print()
    # One entry a line, as written: the lint reformats every changed file.
    print("// clang-format off")
    emit_runs("kUpper", upper)
    emit_runs("kLower", lower)
    emit_runs("kTitleExceptions", title_only, keep_identity=True)
    emit_special("kUpperFull", full["upper"])
    emit_special("kLowerFull", full["lower"])
    emit_special("kTitleFull", full["title"])
    print("// clang-format on")
    print()
    print("}  // namespace unicode_case_data")


if __name__ == "__main__":
    main()
