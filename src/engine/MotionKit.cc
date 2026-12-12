#include "MotionKit.h"

#include "MotionComposition.h"

#include <algorithm>
#include <cmath>

namespace {
using mcp_json::Value;

void CollectCaptionColors(const Value& captions,
                          std::vector<std::string>& colors) {
    const auto collect = [&](const Value& settings) {
        for (const char* key :
             {"color", "outline_color", "shadow_color", "background_color"}) {
            const Value* value = settings.Find(key);
            if (value != nullptr && value->IsString() &&
                !value->AsString().empty()) {
                colors.push_back(
                    value->AsString().substr(0, value->AsString().find('@')));
            }
        }
    };
    if (!captions.IsObject()) {
        return;
    }
    collect(captions);
    if (const Value* formats = captions.Find("formats");
        formats != nullptr && formats->IsObject()) {
        for (const auto& entry : formats->AsObject()) {
            collect(entry.second);
        }
    }
}

void AddUnique(std::vector<std::string>& list, const std::string& item) {
    if (!item.empty() &&
        std::find(list.begin(), list.end(), item) == list.end()) {
        list.push_back(item);
    }
}
}  // namespace

const std::vector<MotionKitRole>& MotionKitRoles() {
    static const std::vector<MotionKitRole> kRoles = {
        {"accent", "color", "the color that signs the charter"},
        {"texte", "color", "the color of the text"},
        {"fond", "color", "the color of a full background or a card"},
        {"police", "text", "the font family of the text (fontFamily)"},
    };
    return kRoles;
}

std::string MotionColorKey(const std::string& text) {
    MotionColor color;
    if (!ParseMotionColor(text, color) || color.alpha <= 0.0) {
        return std::string();
    }
    const auto channel = [](double value) {
        const long scaled = std::lround(std::clamp(value, 0.0, 1.0) * 255.0);
        static const char kDigits[] = "0123456789abcdef";
        return std::string{kDigits[(scaled >> 4) & 15], kDigits[scaled & 15]};
    };
    return "#" + channel(color.red) + channel(color.green) +
           channel(color.blue);
}

std::vector<std::string> MotionKitColors(const MotionKitInfo& kit) {
    std::vector<std::string> colors;
    if (kit.props.IsObject()) {
        for (const MotionKitRole& role : MotionKitRoles()) {
            const Value* value = kit.props.Find(role.name);
            if (std::string(role.type) == "color" && value != nullptr &&
                value->IsString()) {
                AddUnique(colors, MotionColorKey(value->AsString()));
            }
        }
    }
    for (const std::string& color : kit.palette) {
        AddUnique(colors, MotionColorKey(color));
    }
    std::vector<std::string> captionColors;
    CollectCaptionColors(kit.captions, captionColors);
    for (const std::string& color : captionColors) {
        AddUnique(colors, MotionColorKey(color));
    }
    // M5b -- a piece's own value that reads as a colour is one the charter
    // allows: the piece's prop type is not known here, the file is.
    // DEC62/CH2 -- and a value for one format of the piece, read where the
    // file has its `formats`.
    const auto collectValues = [&colors](const Value& values) {
        for (const auto& entry : values.AsObject()) {
            if (entry.second.IsString()) {
                AddUnique(colors, MotionColorKey(entry.second.AsString()));
            }
        }
    };
    if (kit.pieces.IsObject()) {
        for (const auto& piece : kit.pieces.AsObject()) {
            if (!piece.second.IsObject()) {
                continue;
            }
            for (const auto& entry : piece.second.AsObject()) {
                if (entry.first == "formats" && entry.second.IsObject()) {
                    for (const auto& format : entry.second.AsObject()) {
                        if (format.second.IsObject()) {
                            collectValues(format.second);
                        }
                    }
                } else if (entry.second.IsString()) {
                    AddUnique(colors, MotionColorKey(entry.second.AsString()));
                }
            }
        }
    }
    return colors;
}

std::vector<std::string> MotionKitFonts(const MotionKitInfo& kit) {
    std::vector<std::string> fonts;
    if (kit.props.IsObject()) {
        if (const Value* police = kit.props.Find("police");
            police != nullptr && police->IsString()) {
            AddUnique(fonts, police->AsString());
        }
    }
    for (const std::string& font : kit.fonts) {
        AddUnique(fonts, font);
    }
    if (kit.captions.IsObject()) {
        const auto collect = [&](const Value& settings) {
            const Value* family = settings.Find("font_family");
            if (family != nullptr && family->IsString()) {
                AddUnique(fonts, family->AsString());
            }
        };
        collect(kit.captions);
        if (const Value* formats = kit.captions.Find("formats");
            formats != nullptr && formats->IsObject()) {
            for (const auto& entry : formats->AsObject()) {
                collect(entry.second);
            }
        }
    }
    // M5b -- the `police` a charter gives one piece; DEC62/CH2 -- and the
    // one it gives each format of it.
    const auto collectPolice = [&fonts](const Value& values) {
        const Value* police =
            values.IsObject() ? values.Find("police") : nullptr;
        if (police != nullptr && police->IsString()) {
            AddUnique(fonts, police->AsString());
        }
    };
    if (kit.pieces.IsObject()) {
        for (const auto& piece : kit.pieces.AsObject()) {
            if (!piece.second.IsObject()) {
                continue;
            }
            // In the file's order, as the colours are.
            for (const auto& entry : piece.second.AsObject()) {
                if (entry.first == "police" && entry.second.IsString()) {
                    AddUnique(fonts, entry.second.AsString());
                } else if (entry.first == "formats" &&
                           entry.second.IsObject()) {
                    for (const auto& format : entry.second.AsObject()) {
                        collectPolice(format.second);
                    }
                }
            }
        }
    }
    return fonts;
}

bool IsMotionPieceName(const std::string& name) {
    if (name.empty() || name.size() > 64) {
        return false;
    }
    const auto alnum = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
               (c >= '0' && c <= '9');
    };
    if (!alnum(name.front())) {
        return false;
    }
    return std::all_of(name.begin(), name.end(), [&](char c) {
        return alnum(c) || c == '-' || c == '_';
    });
}
