#include "FontFaceIndex.h"

#include "FfmpegBinary.h"
#include "UnicodeCase.h"
#include "UserDirectories.h"

#include <hb-ot.h>
#include <hb.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <set>

#ifndef CUTMACHINE_BUNDLED_FONTS
#define CUTMACHINE_BUNDLED_FONTS "assets/fonts"
#endif

namespace {

// TX7 -- one font the binary carries: its path under assets/fonts and its
// bytes.
struct EmbeddedFontFile {
    const char* path;
    const unsigned char* begin;
    const unsigned char* end;
};

}  // namespace

// TX7 -- the slim engine's build writes this file (headless/CMakeLists.txt):
// the fonts under assets/fonts assembled into the binary, and their table,
// kEmbeddedFonts. Every other build carries its fonts beside the
// executable or in the application's resources.
#if defined(CUTMACHINE_EMBEDDED_FONTS)
#include CUTMACHINE_EMBEDDED_FONTS
namespace {
std::vector<EmbeddedFontFile> EmbeddedFonts() {
    return {std::begin(kEmbeddedFonts), std::end(kEmbeddedFonts)};
}
}  // namespace
#else
namespace {
std::vector<EmbeddedFontFile> EmbeddedFonts() { return {}; }
}  // namespace
#endif

namespace {

namespace fs = std::filesystem;

std::string TableBytes(hb_face_t* face, hb_tag_t tag) {
    hb_blob_t* blob = hb_face_reference_table(face, tag);
    unsigned length = 0;
    const char* data = hb_blob_get_data(blob, &length);
    std::string bytes = data != nullptr ? std::string(data, length) : "";
    hb_blob_destroy(blob);
    return bytes;
}

unsigned ReadU16(const std::string& table, size_t offset) {
    if (offset + 2 > table.size()) {
        return 0;
    }
    return (static_cast<unsigned char>(table[offset]) << 8) |
           static_cast<unsigned char>(table[offset + 1]);
}

std::string Name(hb_face_t* face, hb_ot_name_id_t id) {
    unsigned size = 0;
    const unsigned length =
        hb_ot_name_get_utf8(face, id, HB_LANGUAGE_INVALID, &size, nullptr);
    if (length == 0) {
        return {};
    }
    std::string text(length + 1, '\0');
    size = length + 1;
    hb_ot_name_get_utf8(face, id, HB_LANGUAGE_INVALID, &size, text.data());
    text.resize(size);
    return text;
}

std::string Fold(const std::string& text) {
    std::u32string decoded;
    return DecodeUtf8(text, decoded) ? EncodeUtf8(UnicodeLowercase(decoded))
                                     : text;
}

bool IsEmbedded(const std::string& path) {
    return path.rfind(kEmbeddedFontPrefix, 0) == 0;
}

std::string Canonical(const std::string& path) {
    if (IsEmbedded(path)) {
        return path;
    }
    std::error_code status;
    const fs::path canonical = fs::weakly_canonical(path, status);
    return status ? path : canonical.string();
}

bool IsFontFile(const fs::path& path) {
    std::string extension = path.extension().string();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return extension == ".ttf" || extension == ".otf" || extension == ".ttc";
}

// The font files of `directory`, sorted; its subfolders' too when
// `recursive`.
std::vector<std::string> FontFiles(const std::string& directory,
                                   bool recursive) {
    std::vector<std::string> files;
    std::error_code status;
    if (recursive) {
        fs::recursive_directory_iterator entry(
            directory, fs::directory_options::skip_permission_denied, status);
        for (; !status && entry != fs::recursive_directory_iterator();
             entry.increment(status)) {
            std::error_code kind;
            if (entry->is_regular_file(kind) && IsFontFile(entry->path())) {
                files.push_back(Canonical(entry->path().string()));
            }
        }
    } else {
        fs::directory_iterator entry(directory, status);
        for (; !status && entry != fs::directory_iterator();
             entry.increment(status)) {
            std::error_code kind;
            if (entry->is_regular_file(kind) && IsFontFile(entry->path())) {
                files.push_back(Canonical(entry->path().string()));
            }
        }
    }
    std::sort(files.begin(), files.end());
    return files;
}

// Where fonts are installed, as Core Text and fontconfig look for them.
std::vector<std::string> InstalledFontDirectories() {
    const std::string home = user_directories::Home();
#if defined(__APPLE__)
    std::vector<std::string> directories = {"/System/Library/Fonts",
                                            "/Library/Fonts"};
    if (!home.empty()) {
        directories.push_back(home + "/Library/Fonts");
        // TX7 -- the faces Adobe Fonts syncs, which Creative Cloud activates
        // for Core Text from there: plain OpenType files under hidden names
        // (.w/.12345.otf). Core Text saw them; the films that name them
        // keep their font.
        directories.push_back(
            home +
            "/Library/Application Support/Adobe/CoreSync/plugins/"
            "livetype");
        // And the fonts a user sent to Creative Cloud, activated the same
        // way from a folder of their own.
        directories.push_back(home +
                              "/Library/Application Support/Adobe/"
                              ".User Owned Fonts");
    }
#else
    std::vector<std::string> directories = {"/usr/share/fonts",
                                            "/usr/local/share/fonts"};
    if (!home.empty()) {
        directories.push_back(home + "/.local/share/fonts");
        directories.push_back(home + "/.fonts");
    }
#endif
    return directories;
}

// The process's fonts, as Core Text keeps its registered ones: written when
// a directory is registered, possibly while frames are laid out on every
// core, so guarded.
struct Registry {
    std::mutex mutex;
    std::vector<FontFaceRecord> registered;
    std::set<std::string> directories;
    std::set<std::string> files;
    bool bundled = false;
    bool installed_read = false;
    std::vector<FontFaceRecord> installed;
    uint64_t generation = 0;
};

Registry& TheRegistry() {
    static Registry registry;
    return registry;
}

// Holding the registry's lock.
void RegisterDirectoryLocked(Registry& registry, const std::string& directory) {
    const std::string canonical = Canonical(directory);
    if (!registry.directories.insert(canonical).second) {
        return;
    }
    bool added = false;
    for (const std::string& file : FontFiles(canonical, false)) {
        if (!registry.files.insert(file).second) {
            continue;
        }
        for (FontFaceRecord& face : font_face_index::ReadFontFile(file, true)) {
            registry.registered.push_back(std::move(face));
            added = true;
        }
    }
    if (added) {
        ++registry.generation;
    }
}

// TX6 -- the engine's own fonts, one folder per family, registered before
// any family is looked up.
void EnsureBundledLocked(Registry& registry) {
    if (registry.bundled) {
        return;
    }
    registry.bundled = true;
    const std::string root = PortableBundledFontDirectory();
    if (root.empty()) {
        // TX7 -- no folder: the fonts the binary carries, if it does.
        bool added = false;
        for (const EmbeddedFontFile& font : EmbeddedFonts()) {
            const std::string file =
                std::string(kEmbeddedFontPrefix) + font.path;
            if (!registry.files.insert(file).second) {
                continue;
            }
            for (FontFaceRecord& face :
                 font_face_index::ReadFontFile(file, true)) {
                registry.registered.push_back(std::move(face));
                added = true;
            }
        }
        if (added) {
            ++registry.generation;
        }
        return;
    }
    std::vector<std::string> folders;
    std::error_code status;
    fs::directory_iterator entry(root, status);
    for (; !status && entry != fs::directory_iterator();
         entry.increment(status)) {
        std::error_code kind;
        if (entry->is_directory(kind)) {
            folders.push_back(entry->path().string());
        }
    }
    std::sort(folders.begin(), folders.end());
    for (const std::string& folder : folders) {
        RegisterDirectoryLocked(registry, folder);
    }
}

void EnsureInstalledLocked(Registry& registry) {
    if (registry.installed_read) {
        return;
    }
    registry.installed_read = true;
    for (const std::string& directory : InstalledFontDirectories()) {
        std::error_code status;
        if (!fs::is_directory(directory, status)) {
            continue;
        }
        for (const std::string& file : FontFiles(directory, true)) {
            for (FontFaceRecord& face :
                 font_face_index::ReadFontFile(file, false)) {
                registry.installed.push_back(std::move(face));
            }
        }
    }
}

}  // namespace

namespace font_face_index {

std::vector<FontFaceRecord> ReadFontFile(const std::string& path,
                                         bool registered) {
    std::vector<FontFaceRecord> faces;
    hb_blob_t* blob = OpenFontBlob(path);
    if (blob == nullptr) {
        return faces;
    }
    const std::string file = Canonical(path);
    const unsigned count = hb_face_count(blob);
    for (unsigned index = 0; index < count; ++index) {
        hb_face_t* face = hb_face_create(blob, index);
        if (hb_face_get_glyph_count(face) == 0) {
            hb_face_destroy(face);
            continue;
        }
        FontFaceRecord record;
        record.file = file;
        record.index = index;
        record.registered = registered;
        record.family = Name(face, HB_OT_NAME_ID_TYPOGRAPHIC_FAMILY);
        if (record.family.empty()) {
            record.family = Name(face, HB_OT_NAME_ID_FONT_FAMILY);
        }
        record.postscript = Name(face, HB_OT_NAME_ID_POSTSCRIPT_NAME);
        const std::string os2 = TableBytes(face, HB_TAG('O', 'S', '/', '2'));
        const std::string head = TableBytes(face, HB_TAG('h', 'e', 'a', 'd'));
        const unsigned weightClass = os2.size() >= 8 ? ReadU16(os2, 4) : 400;
        record.width_class =
            os2.size() >= 8 ? static_cast<int>(ReadU16(os2, 6)) : 5;
        record.italic = (os2.size() >= 64 && (ReadU16(os2, 62) & 1) != 0) ||
                        (head.size() >= 46 && (ReadU16(head, 44) & 2) != 0);
        record.weight_class = static_cast<int>(weightClass);
        record.weight_low = static_cast<int>(weightClass);
        record.weight_high = record.weight_low;
        record.instances = {static_cast<double>(weightClass)};
        record.instance_names = {record.postscript};
        unsigned axisCount = hb_ot_var_get_axis_count(face);
        std::vector<hb_ot_var_axis_info_t> axes(axisCount);
        hb_ot_var_get_axis_infos(face, 0, &axisCount, axes.data());
        for (unsigned axis = 0; axis < axisCount; ++axis) {
            char tag[5] = {};
            hb_tag_to_string(axes[axis].tag, tag);
            record.axis_tags.emplace_back(tag, 4);
            record.axis_defaults.push_back(axes[axis].default_value);
        }
        for (unsigned axis = 0; axis < axisCount; ++axis) {
            if (axes[axis].tag != HB_OT_TAG_VAR_AXIS_WEIGHT) {
                continue;
            }
            // MW7 -- CSS clamps the weight asked to the range a variable
            // face covers.
            record.variable = true;
            record.weight_low =
                static_cast<int>(std::ceil(axes[axis].min_value));
            record.weight_high =
                std::max(record.weight_low,
                         static_cast<int>(std::floor(axes[axis].max_value)));
            record.instances = {axes[axis].default_value};
            record.instance_names = {record.postscript};
            record.instance_subfamilies = {""};
            const unsigned named = hb_ot_var_get_named_instance_count(face);
            for (unsigned instance = 0; instance < named; ++instance) {
                unsigned coordinateCount = axisCount;
                std::vector<float> coordinates(axisCount);
                hb_ot_var_named_instance_get_design_coords(
                    face, instance, &coordinateCount, coordinates.data());
                if (axis >= coordinateCount) {
                    continue;
                }
                const hb_ot_name_id_t nameId =
                    hb_ot_var_named_instance_get_postscript_name_id(face,
                                                                    instance);
                record.instances.push_back(coordinates[axis]);
                record.instance_names.push_back(
                    nameId != HB_OT_NAME_ID_INVALID ? Name(face, nameId) : "");
                record.instance_subfamilies.push_back(
                    Name(face, hb_ot_var_named_instance_get_subfamily_name_id(
                                   face, instance)));
            }
            break;
        }
        hb_face_destroy(face);
        if (!record.family.empty()) {
            faces.push_back(std::move(record));
        }
    }
    hb_blob_destroy(blob);
    return faces;
}

int MatchWeight(const std::vector<int>& available, int desired) {
    std::vector<int> weights = available;
    std::sort(weights.begin(), weights.end());
    const auto closestAtOrAbove = [&](int from, int limit) -> int {
        for (int weight : weights) {
            if (weight >= from && weight <= limit) {
                return weight;
            }
        }
        return -1;
    };
    const auto closestBelow = [&](int from) -> int {
        for (auto it = weights.rbegin(); it != weights.rend(); ++it) {
            if (*it < from) {
                return *it;
            }
        }
        return -1;
    };
    if (std::find(weights.begin(), weights.end(), desired) != weights.end()) {
        return desired;
    }
    int match = -1;
    if (desired >= 400 && desired <= 500) {
        match = closestAtOrAbove(desired, 500);
        if (match < 0) {
            match = closestBelow(desired);
        }
        if (match < 0) {
            match = closestAtOrAbove(501, 1000);
        }
    } else if (desired < 400) {
        match = closestBelow(desired);
        if (match < 0) {
            match = closestAtOrAbove(desired, 1000);
        }
    } else {
        match = closestAtOrAbove(desired, 1000);
        if (match < 0) {
            match = closestBelow(desired);
        }
    }
    return match;
}

bool ChooseFace(const std::vector<FontFaceRecord>& faces,
                const std::string& family, int weight, bool italic,
                FontFaceChoice& choice) {
    const std::string wanted = Fold(family);
    std::vector<const FontFaceRecord*> candidates;
    std::vector<int> drawn;
    for (const FontFaceRecord& face : faces) {
        if (face.italic != italic || Fold(face.family) != wanted) {
            continue;
        }
        candidates.push_back(&face);
        drawn.push_back(std::clamp(weight, face.weight_low, face.weight_high));
    }
    const int chosen = MatchWeight(drawn, weight);
    if (chosen < 0) {
        return false;
    }
    // Several files can provide the same face: a registered one wins, then
    // the path order, then the instance nearest the weight drawn -- as
    // MotionRender.mm picked among Core Text's descriptors -- then the
    // normal width over a condensed face of the same family, then the
    // collection's order.
    const FontFaceRecord* best = nullptr;
    size_t bestInstance = 0;
    double bestDistance = 0.0;
    for (size_t index = 0; index < candidates.size(); ++index) {
        if (drawn[index] != chosen) {
            continue;
        }
        const FontFaceRecord& face = *candidates[index];
        size_t nearest = 0;
        for (size_t at = 1; at < face.instances.size(); ++at) {
            if (std::fabs(face.instances[at] - chosen) <
                std::fabs(face.instances[nearest] - chosen)) {
                nearest = at;
            }
        }
        const double distance =
            face.instances.empty()
                ? 0.0
                : std::fabs(face.instances[nearest] - chosen);
        bool better = best == nullptr;
        if (!better && face.registered != best->registered) {
            better = face.registered;
        } else if (!better && face.file != best->file) {
            better = face.file < best->file;
        } else if (!better && distance != bestDistance) {
            better = distance < bestDistance;
        } else if (!better && std::abs(face.width_class - 5) !=
                                  std::abs(best->width_class - 5)) {
            better = std::abs(face.width_class - 5) <
                     std::abs(best->width_class - 5);
        } else if (!better) {
            better = face.index < best->index;
        }
        if (better) {
            best = &face;
            bestInstance = nearest;
            bestDistance = distance;
        }
    }
    if (best == nullptr) {
        return false;
    }
    choice.face = *best;
    choice.weight = chosen;
    choice.named = best->variable && bestDistance == 0.0;
    choice.postscript = best->postscript;
    if (choice.named && bestInstance < best->instance_names.size()) {
        const std::string& own = best->instance_names[bestInstance];
        const std::string subfamily =
            bestInstance < best->instance_subfamilies.size()
                ? best->instance_subfamilies[bestInstance]
                : "";
        if (!own.empty()) {
            choice.postscript = own;
        } else if (!subfamily.empty()) {
            std::string compact;
            std::copy_if(subfamily.begin(), subfamily.end(),
                         std::back_inserter(compact),
                         [](char c) { return c != ' '; });
            choice.postscript += "_" + compact;
        }
    } else if (best->variable) {
        for (size_t axis = 0; axis < best->axis_tags.size(); ++axis) {
            const std::string& tag = best->axis_tags[axis];
            choice.postscript += "_" + tag;
            if (tag == "opsz") {
                continue;
            }
            const double value =
                tag == "wght" ? chosen : best->axis_defaults[axis];
            char hex[16];
            std::snprintf(hex, sizeof(hex), "%X",
                          static_cast<uint32_t>(static_cast<int32_t>(
                              std::lround(value * 65536.0))));
            choice.postscript += hex;
        }
    }
    return true;
}

}  // namespace font_face_index

bool RegisterPortableFontDirectory(const std::string& directory,
                                   std::string& error) {
    std::error_code status;
    if (!fs::is_directory(directory, status)) {
        error = "font directory does not exist: '" + directory + "'";
        return false;
    }
    Registry& registry = TheRegistry();
    const std::lock_guard<std::mutex> lock(registry.mutex);
    EnsureBundledLocked(registry);
    RegisterDirectoryLocked(registry, directory);
    return true;
}

bool PortableFontDirectoryRegistered(const std::string& directory) {
    Registry& registry = TheRegistry();
    const std::lock_guard<std::mutex> lock(registry.mutex);
    return registry.directories.count(directory) != 0;
}

std::string PortableBundledFontDirectory() {
    std::error_code status;
    if (const char* chosen = std::getenv("CUTMACHINE_FONTS");
        chosen != nullptr && *chosen != '\0') {
        return fs::is_directory(chosen, status) ? chosen : "";
    }
    // Beside a bare executable, where the build copies them; in an
    // application, its resources.
    const std::string executable = ffmpeg::ExecutableDirectory();
    if (!executable.empty()) {
        for (const fs::path& candidate :
             {fs::path(executable) / "fonts",
              fs::path(executable) / ".." / "Resources" / "fonts"}) {
            if (fs::is_directory(candidate, status)) {
                return candidate.lexically_normal().string();
            }
        }
    }
    return fs::is_directory(CUTMACHINE_BUNDLED_FONTS, status)
               ? CUTMACHINE_BUNDLED_FONTS
               : "";
}

bool ChoosePortableFontFace(const std::string& family, int weight, bool italic,
                            FontFaceChoice& choice) {
    Registry& registry = TheRegistry();
    const std::lock_guard<std::mutex> lock(registry.mutex);
    EnsureBundledLocked(registry);
    // A registered face at the very weight asked wins whatever is
    // installed: reading every installed font is spared.
    if (font_face_index::ChooseFace(registry.registered, family, weight, italic,
                                    choice) &&
        choice.weight == weight) {
        return true;
    }
    EnsureInstalledLocked(registry);
    std::vector<FontFaceRecord> all = registry.registered;
    for (const FontFaceRecord& face : registry.installed) {
        if (registry.files.count(face.file) == 0) {
            all.push_back(face);
        }
    }
    return font_face_index::ChooseFace(all, family, weight, italic, choice);
}

std::vector<std::string> PortableFontFamilies() {
    Registry& registry = TheRegistry();
    const std::lock_guard<std::mutex> lock(registry.mutex);
    EnsureBundledLocked(registry);
    EnsureInstalledLocked(registry);
    std::set<std::string> families;
    for (const auto* faces : {&registry.registered, &registry.installed}) {
        for (const FontFaceRecord& face : *faces) {
            families.insert(face.family);
        }
    }
    return {families.begin(), families.end()};
}

uint64_t PortableFontGeneration() {
    Registry& registry = TheRegistry();
    const std::lock_guard<std::mutex> lock(registry.mutex);
    return registry.generation;
}

hb_blob_t* OpenFontBlob(const std::string& file) {
    if (!IsEmbedded(file)) {
        return hb_blob_create_from_file_or_fail(file.c_str());
    }
    const std::string path =
        file.substr(std::char_traits<char>::length(kEmbeddedFontPrefix));
    for (const EmbeddedFontFile& font : EmbeddedFonts()) {
        if (path == font.path) {
            // Read in place: the bytes live as long as the program.
            return hb_blob_create_or_fail(
                reinterpret_cast<const char*>(font.begin),
                static_cast<unsigned>(font.end - font.begin),
                HB_MEMORY_MODE_READONLY, nullptr, nullptr);
        }
    }
    return nullptr;
}

bool FindPortableFontByPostScriptName(const std::string& name,
                                      FontFaceRecord& face) {
    if (name.empty()) {
        return false;
    }
    Registry& registry = TheRegistry();
    const std::lock_guard<std::mutex> lock(registry.mutex);
    EnsureBundledLocked(registry);
    const auto find = [&](const std::vector<FontFaceRecord>& faces) {
        for (const FontFaceRecord& candidate : faces) {
            if (candidate.postscript == name ||
                std::find(candidate.instance_names.begin(),
                          candidate.instance_names.end(),
                          name) != candidate.instance_names.end()) {
                face = candidate;
                return true;
            }
        }
        return false;
    };
    if (find(registry.registered)) {
        return true;
    }
    EnsureInstalledLocked(registry);
    return find(registry.installed);
}
