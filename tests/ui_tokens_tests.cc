// JT2 -- docs/roadmap/JETONS-2026-11.md. The generated UiTokens.h against
// the file it comes from: this test reads design/tokens.json itself, with
// the engine's JSON reader and its own reading of a colour, and holds every
// token of the header to it -- each colour in each theme, each alias as the
// very constant it names, each palette, each dimension. The generator
// (cmake/UiTokens.cmake) and this reading are two codes for one rule; that
// rule is UiTheme.h's, which the first test pins on constants written before
// the design system existed.

#include "UiTokens.h"

#include "Json.h"
#include "UiTheme.h"

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "TestSupport.h"

namespace {

using ui::theme::Color;
using ui::tokens::kColorTokens;
using ui::tokens::kDimensionTokens;
using ui::tokens::kThemeCount;
using ui::tokens::kThemeNames;

// A colour as the file writes it, read the way UiTheme.h has always written
// one: each byte over 255, to three decimals.
bool ReadHex(const std::string& hex, Color& color) {
    if (hex.size() != 7 && hex.size() != 9) return false;
    if (hex[0] != '#') return false;
    std::vector<float> channels;
    for (size_t index = 1; index < hex.size(); index += 2) {
        const std::string pair = hex.substr(index, 2);
        char* end = nullptr;
        const long byte = std::strtol(pair.c_str(), &end, 16);
        if (end != pair.c_str() + 2) return false;
        channels.push_back(
            static_cast<float>(std::round(byte * 1000.0 / 255.0) / 1000.0));
    }
    color = {channels[0], channels[1], channels[2],
             channels.size() == 4 ? channels[3] : 1.0f};
    return true;
}

bool Same(const Color& left, const Color& right) {
    const auto near = [](float a, float b) { return std::abs(a - b) < 1e-6f; };
    return near(left.r, right.r) && near(left.g, right.g) &&
           near(left.b, right.b) && near(left.a, right.a);
}

std::string Shown(const Color& color) {
    std::ostringstream text;
    text << "{" << color.r << ", " << color.g << ", " << color.b << ", "
         << color.a << "}";
    return text.str();
}

struct FileColor {
    std::string name;
    std::vector<std::string> by_theme;  // "#RRGGBB" or "{name}"
};

struct TokensFile {
    std::vector<std::string> themes;
    std::vector<FileColor> colors;
    std::map<std::string, double> dimensions;
};

bool ReadTokensFile(TokensFile& file, std::string& error) {
    std::ifstream stream(CUTMACHINE_DESIGN_TOKENS, std::ios::binary);
    if (!stream) {
        error = std::string("cannot open ") + CUTMACHINE_DESIGN_TOKENS;
        return false;
    }
    std::ostringstream bytes;
    bytes << stream.rdbuf();
    mcp_json::Value root;
    if (!mcp_json::Value::Parse(bytes.str(), root, error)) return false;
    const mcp_json::Value* color = root.Find("color");
    if (color == nullptr || color->Find("themes") == nullptr ||
        color->Find("tokens") == nullptr) {
        error = "no color.themes or color.tokens";
        return false;
    }
    for (const mcp_json::Value& theme : color->Find("themes")->AsArray())
        file.themes.push_back(theme.Find("id")->AsString());
    for (const mcp_json::Value& token : color->Find("tokens")->AsArray()) {
        FileColor entry;
        entry.name = token.Find("name")->AsString();
        for (const std::string& theme : file.themes)
            entry.by_theme.push_back(
                token.Find("value")->Find(theme)->AsString());
        file.colors.push_back(entry);
    }
    for (const auto& [group, value] : root.AsObject()) {
        if (group == "name" || group == "version" || group == "color" ||
            group == "type")
            continue;
        for (const mcp_json::Value& token : value.Find("tokens")->AsArray()) {
            std::string text = token.Find("value")->AsString();
            if (text.size() < 3 || text.substr(text.size() - 2) != "px") {
                error = "dimension " + token.Find("name")->AsString() +
                        " is not in px";
                return false;
            }
            text.resize(text.size() - 2);
            file.dimensions[token.Find("name")->AsString()] = std::stod(text);
        }
    }
    return true;
}

bool IsAlias(const std::string& value) {
    return value.size() > 2 && value.front() == '{' && value.back() == '}';
}

const ui::tokens::ColorToken* Find(const std::string& name) {
    for (const ui::tokens::ColorToken& token : kColorTokens)
        if (name == token.name) return &token;
    return nullptr;
}

}  // namespace

int main() {
    Test("the test reads a colour as UiTheme.h has always written one", [] {
        // Three constants of UiTheme.h born of a hex code, before the design
        // system: #FF5A1F, #F5C542 (D2's marker default) and #0C0D0E.
        Color read;
        Check(ReadHex("#FF5A1F", read) && Same(read, ui::theme::kAccent),
              "#FF5A1F reads as kAccent, " + Shown(read));
        Check(ReadHex("#F5C542", read) && Same(read, ui::theme::kMarker),
              "#F5C542 reads as kMarker, " + Shown(read));
        Check(ReadHex("#0C0D0E", read) && Same(read, ui::theme::kSurfaceBase),
              "#0C0D0E reads as kSurfaceBase, " + Shown(read));
        Check(ReadHex("#FF5A1F80", read) && std::abs(read.a - 0.502f) < 1e-6f,
              "an alpha byte reads the same way");
        Check(!ReadHex("#FF5A1", read) && !ReadHex("FF5A1F", read),
              "a code that is not #RRGGBB(AA) is refused");
    });

    TokensFile file;
    std::string error;
    const bool read = ReadTokensFile(file, error);
    Check(read, "design/tokens.json reads: " + error);
    if (!read) return 1;

    Test("the header has the file's themes, in its order", [&] {
        Check(file.themes.size() == static_cast<size_t>(kThemeCount),
              std::to_string(file.themes.size()) + " themes in the file, " +
                  std::to_string(kThemeCount) + " in the header");
        for (size_t index = 0;
             index < file.themes.size() && index < size_t(kThemeCount); ++index)
            Check(file.themes[index] == kThemeNames[index],
                  "theme " + std::to_string(index) + " is " +
                      file.themes[index] + " in the file");
    });

    Test("every colour token of the file is its constant, in each theme", [&] {
        const size_t count = sizeof(kColorTokens) / sizeof(kColorTokens[0]);
        Check(count == file.colors.size(),
              std::to_string(file.colors.size()) + " colours in the file, " +
                  std::to_string(count) + " in the header");
        std::map<std::string, const FileColor*> byName;
        for (const FileColor& color : file.colors) byName[color.name] = &color;
        for (size_t index = 0; index < file.colors.size() && index < count;
             ++index) {
            const FileColor& expected = file.colors[index];
            const ui::tokens::ColorToken& token = kColorTokens[index];
            Check(expected.name == token.name,
                  "colour " + std::to_string(index) + " is " + expected.name +
                      " in the file, " + token.name + " in the header");
            for (int theme = 0; theme < kThemeCount; ++theme) {
                // An alias, followed through the file to its colour.
                std::string value = expected.by_theme[theme];
                for (int hops = 0; IsAlias(value) && hops < 16; ++hops) {
                    const auto target =
                        byName.find(value.substr(1, value.size() - 2));
                    if (target == byName.end()) break;
                    value = target->second->by_theme[theme];
                }
                Color wanted;
                Check(ReadHex(value, wanted), expected.name +
                                                  " resolves to a colour in " +
                                                  kThemeNames[theme]);
                Check(Same(*token.by_theme[theme], wanted),
                      expected.name + " in " + kThemeNames[theme] + " is " +
                          Shown(*token.by_theme[theme]) + ", the file says " +
                          value);
                // Three decimals give the byte back.
                const Color& constant = *token.by_theme[theme];
                for (const float channel : {constant.r, constant.g, constant.b})
                    Check(std::abs(channel * 255.0f -
                                   std::round(channel * 255.0f)) < 0.2f,
                          expected.name + " gives its bytes back");
            }
        }
    });

    Test("an alias is the constant it names, not a copy of it", [&] {
        int aliases = 0;
        for (const FileColor& color : file.colors) {
            const ui::tokens::ColorToken* token = Find(color.name);
            if (token == nullptr) continue;
            for (int theme = 0; theme < kThemeCount; ++theme) {
                const std::string& value = color.by_theme[theme];
                if (!IsAlias(value)) continue;
                ++aliases;
                const std::string target = value.substr(1, value.size() - 2);
                const ui::tokens::ColorToken* named = Find(target);
                Check(named != nullptr && named != token &&
                          token->by_theme[theme] == named->by_theme[theme],
                      color.name + " in " + kThemeNames[theme] +
                          " is the very constant of " + target);
            }
        }
        Check(aliases > 0, "the file has aliases to check (" +
                               std::to_string(aliases) + ")");
        // And the reverse: two tokens share a constant only through an
        // alias. clip-audio was a copy of clip-video before 29 November; a
        // copy is two constants, as the file then said.
        for (const ui::tokens::ColorToken& left : kColorTokens)
            for (const ui::tokens::ColorToken& right : kColorTokens) {
                if (&left == &right) continue;
                for (int theme = 0; theme < kThemeCount; ++theme) {
                    if (left.by_theme[theme] != right.by_theme[theme]) continue;
                    bool linked = false;
                    for (const FileColor& color : file.colors)
                        if ((color.name == left.name ||
                             color.name == right.name) &&
                            IsAlias(color.by_theme[theme]))
                            linked = true;
                    Check(linked, std::string(left.name) + " and " +
                                      right.name + " share a constant in " +
                                      kThemeNames[theme] + " without an alias");
                }
            }
    });

    Test("each palette holds its theme's constants, member by member", [&] {
        const ui::tokens::Theme themes[] = {ui::tokens::Theme::kClair,
                                            ui::tokens::Theme::kSombre};
        Check(&ui::tokens::PaletteFor(themes[0]) == &ui::tokens::kClair &&
                  &ui::tokens::PaletteFor(themes[1]) == &ui::tokens::kSombre,
              "PaletteFor gives each theme its palette");
        for (const ui::tokens::ColorToken& token : kColorTokens)
            for (int theme = 0; theme < kThemeCount; ++theme)
                Check(Same(ui::tokens::PaletteFor(themes[theme]).*token.member,
                           *token.by_theme[theme]),
                      std::string(token.name) + " in the palette of " +
                          kThemeNames[theme]);
        Check(sizeof(ui::tokens::Palette) == file.colors.size() * sizeof(Color),
              "a palette is one colour per token, nothing more");
    });

    Test("every dimension of the file is its constant, in points", [&] {
        const size_t count =
            sizeof(kDimensionTokens) / sizeof(kDimensionTokens[0]);
        Check(count == file.dimensions.size(),
              std::to_string(file.dimensions.size()) +
                  " dimensions in the file, " + std::to_string(count) +
                  " in the header");
        for (const ui::tokens::DimensionToken& token : kDimensionTokens) {
            const auto expected = file.dimensions.find(token.name);
            Check(expected != file.dimensions.end() &&
                      expected->second == token.value,
                  std::string(token.name) + " is " +
                      std::to_string(token.value) + " in the header");
        }
    });

    return failures == 0 ? 0 : 1;
}
