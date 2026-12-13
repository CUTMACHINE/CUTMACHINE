#include "MetalUiAtlas.h"

#include "UiGlyphAtlas.h"

#import <AppKit/AppKit.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <map>
#include <vector>

namespace {

constexpr size_t kAtlasWidth = 2048;
constexpr size_t kAtlasHeight = 2048;
constexpr double kAtlasScale = ui::glyph_atlas::kScale;

struct AtlasEntry {
    size_t x = 0;
    size_t y = 0;
    size_t width = 0;
    size_t height = 0;
    double advance = 0.0;
};

struct AtlasPacker {
    size_t x = 1;
    size_t y = 1;
    size_t row_height = 0;

    bool Allocate(size_t width, size_t height, AtlasEntry& entry) {
        if (x + width + 1 > kAtlasWidth) {
            x = 1;
            y += row_height + 1;
            row_height = 0;
        }
        if (y + height + 1 > kAtlasHeight) return false;
        entry.x = x;
        entry.y = y;
        entry.width = width;
        entry.height = height;
        x += width + 1;
        row_height = std::max(row_height, height);
        return true;
    }
};

NSString* IconDirectory() {
    NSString* bundled = [NSBundle.mainBundle resourcePath];
    if (bundled.length > 0) {
        NSString* candidate = [bundled stringByAppendingPathComponent:@"icons"];
        if ([NSFileManager.defaultManager fileExistsAtPath:candidate])
            return candidate;
    }
    return [NSString stringWithUTF8String:CUTMACHINE_ICON_DIR];
}

bool LoadIconAlpha(NSString* path, std::vector<uint8_t>& alpha, size_t& width,
                   size_t& height) {
    NSImage* image = [[NSImage alloc] initWithContentsOfFile:path];
    if (!image) return false;
    NSRect proposed = NSMakeRect(0.0, 0.0, image.size.width, image.size.height);
    CGImageRef cgImage = [image CGImageForProposedRect:&proposed
                                               context:nil
                                                 hints:nil];
    if (!cgImage) return false;
    width = CGImageGetWidth(cgImage);
    height = CGImageGetHeight(cgImage);
    if (width == 0 || height == 0) return false;

    std::vector<uint8_t> rgba(width * height * 4, 0);
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    CGContextRef context = CGBitmapContextCreate(
        rgba.data(), width, height, 8, width * 4, space,
        kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(space);
    if (!context) return false;
    CGContextDrawImage(context, CGRectMake(0, 0, width, height), cgImage);
    CGContextRelease(context);

    alpha.resize(width * height);
    // CGBitmapContext's storage order already matches Metal's normalized
    // texture coordinates. Reversing these rows turns every icon upside down.
    for (size_t index = 0; index < width * height; ++index)
        alpha[index] = rgba[index * 4 + 3];
    return true;
}

}  // namespace

struct MetalUiAtlas::Impl {
    id<MTLTexture> texture = nil;
    const ui::glyph_atlas::GlyphSet* glyphSet = nullptr;
    // Where each cell of the set lies in the texture, face by face, in the
    // set's order.
    std::vector<std::vector<AtlasEntry>> glyphs;
    std::map<std::string, AtlasEntry> icons;
};

MetalUiAtlas::MetalUiAtlas() : impl_(new Impl()) {}
MetalUiAtlas::~MetalUiAtlas() { delete impl_; }

bool MetalUiAtlas::Initialize(id<MTLDevice> device) {
    if (!device) return false;
    // TEXTE-UI-2026-12 TU2 -- the glyphs come drawn, once a process for
    // every surface, by the portable engine (UiGlyphAtlas.h): only their
    // place in this texture is found here.
    impl_->glyphSet = ui::glyph_atlas::SharedGlyphSet();
    if (!impl_->glyphSet) return false;
    std::vector<uint8_t> atlas(kAtlasWidth * kAtlasHeight, 0);
    AtlasPacker packer;

    const std::vector<ui::glyph_atlas::FaceSpec>& faces =
        impl_->glyphSet->Faces();
    impl_->glyphs.assign(faces.size(), {});
    for (size_t face = 0; face < faces.size(); ++face) {
        for (const ui::glyph_atlas::Cell& cell : impl_->glyphSet->Cells(face)) {
            AtlasEntry entry;
            if (!packer.Allocate(cell.width, cell.height, entry)) {
                std::fprintf(stderr, "Metal UI atlas exhausted by glyphs\n");
                return false;
            }
            entry.advance = cell.advance / kAtlasScale;
            impl_->glyphs[face].push_back(entry);
            // Rows from the top, as the shader maps v0 to the quad's top
            // edge.
            for (size_t row = 0; row < cell.height; ++row)
                std::copy_n(
                    cell.coverage.data() + row * cell.width, cell.width,
                    atlas.data() + (entry.y + row) * kAtlasWidth + entry.x);
        }
    }

    NSString* iconDirectory = IconDirectory();
    const std::array<const char*, 12> iconNames{{
        "chevrons-right-left",
        "eye",
        "hand",
        "headphones",
        "link",
        "lock",
        "magnet",
        "mouse-pointer-2",
        "scissors",
        "search",
        "unfold-horizontal",
        "volume-x",
    }};
    for (const char* name : iconNames) {
        NSString* filename = [[NSString stringWithUTF8String:name]
            stringByAppendingString:@".png"];
        NSString* path =
            [iconDirectory stringByAppendingPathComponent:filename];
        std::vector<uint8_t> alpha;
        size_t width = 0;
        size_t height = 0;
        if (!LoadIconAlpha(path, alpha, width, height)) {
            std::fprintf(stderr, "Unable to load rasterized UI icon: %s\n",
                         path.UTF8String);
            return false;
        }
        AtlasEntry entry;
        if (!packer.Allocate(width, height, entry)) {
            std::fprintf(stderr, "Metal UI atlas exhausted by icons\n");
            return false;
        }
        for (size_t row = 0; row < height; ++row)
            std::copy_n(alpha.data() + row * width, width,
                        atlas.data() + (entry.y + row) * kAtlasWidth + entry.x);
        entry.advance = static_cast<double>(width) / kAtlasScale;
        impl_->icons[name] = entry;
    }

    MTLTextureDescriptor* descriptor = [MTLTextureDescriptor
        texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Unorm
                                     width:kAtlasWidth
                                    height:kAtlasHeight
                                 mipmapped:NO];
    descriptor.storageMode = MTLStorageModeShared;
    descriptor.usage = MTLTextureUsageShaderRead;
    impl_->texture = [device newTextureWithDescriptor:descriptor];
    if (!impl_->texture) return false;
    [impl_->texture
        replaceRegion:MTLRegionMake2D(0, 0, kAtlasWidth, kAtlasHeight)
          mipmapLevel:0
            withBytes:atlas.data()
          bytesPerRow:kAtlasWidth];
    return true;
}

id<MTLTexture> MetalUiAtlas::texture() const { return impl_->texture; }

void MetalUiAtlas::AppendTextQuads(const MetalText& text,
                                   std::vector<MetalAtlasQuad>& quads) const {
    if (!impl_->glyphSet) return;
    for (const ui::glyph_atlas::PlacedGlyph& placed :
         impl_->glyphSet->Layout(text.text, text.face, text.bold,
                                 text.point_size, text.max_width)) {
        const AtlasEntry& entry = impl_->glyphs[placed.face][placed.cell];
        quads.push_back({
            text.x + placed.x,
            text.y,
            static_cast<double>(entry.width) / kAtlasScale,
            static_cast<double>(entry.height) / kAtlasScale,
            static_cast<float>(entry.x) / kAtlasWidth,
            static_cast<float>(entry.y) / kAtlasHeight,
            static_cast<float>(entry.x + entry.width) / kAtlasWidth,
            static_cast<float>(entry.y + entry.height) / kAtlasHeight,
            text.color,
        });
    }
}

bool MetalUiAtlas::IconQuad(const MetalIcon& icon, MetalAtlasQuad& quad) const {
    const auto found = impl_->icons.find(icon.name);
    if (found == impl_->icons.end() || icon.width <= 0.0 || icon.height <= 0.0)
        return false;
    const AtlasEntry& entry = found->second;
    quad = {
        icon.x,
        icon.y,
        icon.width,
        icon.height,
        static_cast<float>(entry.x) / kAtlasWidth,
        static_cast<float>(entry.y) / kAtlasHeight,
        static_cast<float>(entry.x + entry.width) / kAtlasWidth,
        static_cast<float>(entry.y + entry.height) / kAtlasHeight,
        icon.color,
    };
    return true;
}
