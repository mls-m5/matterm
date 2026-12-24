#include "glyphatlas.h"

#include <SDL_ttf.h>
#ifdef MATTERM_HAS_FONTCONFIG
#include <fontconfig/fontconfig.h>
#include <map>
#elif defined(__ANDROID__)
#include <dirent.h>
#include <string>
#include <vector>
#define MATTERM_HAS_SYSTEM_FALLBACK 1
#endif
#ifdef MATTERM_HAS_FONTCONFIG
#define MATTERM_HAS_SYSTEM_FALLBACK 1
#endif

#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace {
using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_FreeSurface)>;
using Font = std::unique_ptr<TTF_Font, decltype(&TTF_CloseFont)>;

#ifdef MATTERM_HAS_FONTCONFIG
class SystemFonts {
public:
    TTF_Font *match(char32_t codePoint, int pixelSize) {
        if (!FcInit()) {
            return nullptr;
        }
        const std::unique_ptr<FcPattern, decltype(&FcPatternDestroy)> pattern{
            FcPatternCreate(), FcPatternDestroy};
        const std::unique_ptr<FcCharSet, decltype(&FcCharSetDestroy)> charset{
            FcCharSetCreate(), FcCharSetDestroy};
        if (!pattern || !charset ||
            !FcCharSetAddChar(charset.get(), codePoint) ||
            !FcPatternAddCharSet(pattern.get(), FC_CHARSET, charset.get()) ||
            !FcPatternAddString(
                pattern.get(),
                FC_FAMILY,
                reinterpret_cast<const FcChar8 *>("monospace")) ||
            !FcConfigSubstitute(nullptr, pattern.get(), FcMatchPattern)) {
            return nullptr;
        }
        FcDefaultSubstitute(pattern.get());
        FcResult result;
        const std::unique_ptr<FcFontSet, decltype(&FcFontSetDestroy)> matches{
            FcFontSort(nullptr, pattern.get(), FcFalse, nullptr, &result),
            FcFontSetDestroy};
        for (int i = 0; matches && i < matches->nfont; ++i) {
            auto *candidate = matches->fonts[i];
            FcCharSet *coverage = nullptr;
            FcChar8 *file = nullptr;
            int index = 0;
            if (FcPatternGetCharSet(candidate, FC_CHARSET, 0, &coverage) !=
                    FcResultMatch ||
                !FcCharSetHasChar(coverage, codePoint) ||
                FcPatternGetString(candidate, FC_FILE, 0, &file) !=
                    FcResultMatch) {
                continue;
            }
            FcPatternGetInteger(candidate, FC_INDEX, 0, &index);
            const auto *path = reinterpret_cast<const char *>(file);
            auto [it, inserted] =
                faces.try_emplace({path, index}, nullptr, TTF_CloseFont);
            if (inserted) {
                it->second.reset(
                    TTF_OpenFontIndexDPI(path, pixelSize, index, 72, 72));
            }
            if (auto *font = it->second.get();
                font && TTF_GlyphIsProvided32(font, codePoint)) {
                return font;
            }
        }
        return nullptr;
    }

private:
    std::map<std::pair<std::string, int>, Font> faces;
};
#elif defined(__ANDROID__)
// Android has no Fontconfig: the phone's own fonts in /system/fonts, the likely ones for a
// terminal first (symbols, maths, emoji, monospace, then the scripts). Opened one by one as a
// character needs them, and kept.
class SystemFonts {
public:
    TTF_Font *match(char32_t codePoint, int pixelSize) {
        if (files_.empty()) {
            list();
        }
        for (auto &face : files_) {
            if (!face.tried) {
                face.tried = true;
                face.font.reset(TTF_OpenFontIndexDPI(face.path.c_str(), pixelSize, 0, 72, 72));
            }
            if (face.font && TTF_GlyphIsProvided32(face.font.get(), codePoint)) {
                return face.font.get();
            }
        }
        return nullptr;
    }

private:
    struct Face {
        std::string path;
        int rank = 9;
        bool tried = false;
        Font font{nullptr, TTF_CloseFont};
    };
    static int rank(const std::string &name) {
        static const char *const order[] = {"NotoSansSymbols", "NotoSansMath", "NotoColorEmoji", "DroidSansMono",
                                            "NotoSansMono",    "NotoSansCJK",  "DroidSansFallback", "NotoSans"};
        for (int i = 0; i < int(sizeof order / sizeof *order); ++i) {
            if (name.rfind(order[i], 0) == 0) {
                return i;
            }
        }
        return 9;
    }
    void list() {
        const std::string dir = "/system/fonts/";
        if (DIR *d = ::opendir(dir.c_str())) {
            while (const dirent *e = ::readdir(d)) {
                const std::string name = e->d_name;
                const auto dot = name.rfind('.');
                const std::string ext = dot == std::string::npos ? "" : name.substr(dot);
                if (ext == ".ttf" || ext == ".otf" || ext == ".ttc") {
                    Face face;
                    face.path = dir + name;
                    face.rank = rank(name);
                    files_.push_back(std::move(face));
                }
            }
            ::closedir(d);
        }
        std::stable_sort(files_.begin(), files_.end(), [](const Face &a, const Face &b) { return a.rank < b.rank; });
        if (files_.empty()) {
            files_.emplace_back(); // Nothing there: one empty entry, so the folder is read once.
            files_.back().tried = true;
        }
    }
    std::vector<Face> files_;
};
#endif

void check(int result) {
    if (result < 0) {
        throw std::runtime_error(SDL_GetError());
    }
}
} // namespace

struct GlyphAtlas::Impl {
    Font font{nullptr, TTF_CloseFont};
#ifdef MATTERM_HAS_SYSTEM_FALLBACK
    SystemFonts systemFonts;
#endif
    int pixelSize = 0;
    // Symbol fonts shipped beside the font (cmake/BundledFont.cmake), tried before the system's:
    // opened when the first missing character needs them.
    std::string fontFolder;
    std::vector<Font> bundled;
    bool bundledOpened = false;
    TTF_Font *bundledMatch(char32_t codePoint) {
        if (!bundledOpened) {
            bundledOpened = true;
            for (const char *name : {"NotoSansSymbols2-Regular.ttf", "NotoSansSymbols-Regular.ttf"}) {
                Font f(TTF_OpenFontDPI((fontFolder + name).c_str(), pixelSize, 72, 72), TTF_CloseFont);
                if (f) {
                    bundled.push_back(std::move(f));
                }
            }
        }
        for (auto &f : bundled) {
            if (TTF_GlyphIsProvided32(f.get(), codePoint)) {
                return f.get();
            }
        }
        return nullptr;
    }
    std::unique_ptr<SDL_Texture, decltype(&SDL_DestroyTexture)> texture{
        nullptr, SDL_DestroyTexture};
    std::unordered_map<std::uint64_t, Glyph> glyphs;
    int width = 0;
    int height = 0;
    int x = 1;
    int y = 1;
    int shelfHeight = 0;
    std::uint64_t generation = 0;
};

GlyphAtlas::GlyphAtlas(SDL_Renderer &renderer,
                       const std::string &fontPath,
                       int pixelSize,
                       int textureWidth,
                       int textureHeight)
    : impl_(std::make_unique<Impl>()) {
    if (pixelSize <= 0 || textureWidth <= 0 || textureHeight <= 0) {
        throw std::invalid_argument(
            "Atlas dimensions and font size must be positive");
    }
    // At 72 DPI, point size corresponds to pixel size.
    impl_->font.reset(TTF_OpenFontDPI(fontPath.c_str(), pixelSize, 72, 72));
    if (!impl_->font) {
        throw std::runtime_error(TTF_GetError());
    }
    impl_->pixelSize = pixelSize;
    const auto slash = fontPath.rfind('/');
    impl_->fontFolder = slash == std::string::npos ? std::string() : fontPath.substr(0, slash + 1);
    impl_->width = textureWidth;
    impl_->height = textureHeight;
    impl_->texture.reset(SDL_CreateTexture(&renderer,
                                           SDL_PIXELFORMAT_RGBA32,
                                           SDL_TEXTUREACCESS_STATIC,
                                           textureWidth,
                                           textureHeight));
    if (!impl_->texture) {
        throw std::runtime_error(SDL_GetError());
    }
    Surface blank(
        SDL_CreateRGBSurfaceWithFormat(
            0, textureWidth, textureHeight, 32, SDL_PIXELFORMAT_RGBA32),
        SDL_FreeSurface);
    if (!blank) {
        throw std::runtime_error(SDL_GetError());
    }
    check(SDL_FillRect(
        blank.get(), nullptr, SDL_MapRGBA(blank->format, 255, 255, 255, 0)));
    check(SDL_UpdateTexture(
        impl_->texture.get(), nullptr, blank->pixels, blank->pitch));
    check(SDL_SetTextureBlendMode(impl_->texture.get(), SDL_BLENDMODE_BLEND));
    check(SDL_SetTextureScaleMode(impl_->texture.get(), SDL_ScaleModeNearest));
}

GlyphAtlas::~GlyphAtlas() = default;

std::uint64_t GlyphAtlas::generation() const noexcept {
    return impl_->generation;
}
void GlyphAtlas::nextGeneration() noexcept {
    ++impl_->generation;
}

void GlyphAtlas::setGeneration(std::uint64_t generation) noexcept {
    impl_->generation = generation;
}

Glyph GlyphAtlas::getOrInsert(char32_t codePoint, CellAttribute attributes) {
    if (codePoint > 0x10ffff || (codePoint >= 0xd800 && codePoint <= 0xdfff)) {
        throw std::invalid_argument("Invalid Unicode scalar value");
    }
    auto &state = *impl_;
    const auto style =
        attributes & (CellAttribute::Bold | CellAttribute::Italic);
    const auto key = std::uint64_t(codePoint) | (std::uint64_t(style) << 32);
    if (const auto it = state.glyphs.find(key); it != state.glyphs.end()) {
        return it->second;
    }
    auto *font = state.font.get();
    TTF_Font *fallback = nullptr;
    const bool provided = TTF_GlyphIsProvided32(font, codePoint);
    if (!provided) {
        fallback = state.bundledMatch(codePoint);
    }
#ifdef MATTERM_HAS_SYSTEM_FALLBACK
    if (!provided && !fallback) {
        fallback = state.systemFonts.match(codePoint, state.pixelSize);
    }
#endif
    if (fallback) {
        font = fallback;
    }
    else if (!provided) {
        for (const char32_t replacement : {U'\ufffd', U'?'}) {
            if (TTF_GlyphIsProvided32(state.font.get(), replacement)) {
                const auto glyph = getOrInsert(replacement, attributes);
                state.glyphs.emplace(key, glyph);
                return glyph;
            }
        }
        throw std::runtime_error("Font has no replacement glyph");
    }
    const int cellAdvance =
        fallback && codePoint != U'M' ? getOrInsert(U'M').advanceX : 0;
    TTF_SetFontStyle(
        font,
        (hasAttribute(style, CellAttribute::Bold) ? TTF_STYLE_BOLD : 0) |
            (hasAttribute(style, CellAttribute::Italic) ? TTF_STYLE_ITALIC
                                                        : 0));
    int minX, maxX, minY, maxY, advance;
    check(TTF_GlyphMetrics32(
        font, codePoint, &minX, &maxX, &minY, &maxY, &advance));
    Glyph glyph;
    glyph.advanceX = cellAdvance > 0 ? cellAdvance : advance;
    if (maxX <= minX || maxY <= minY) {
        state.glyphs.emplace(key, glyph);
        return glyph;
    }
    // Glyph metrics can describe ink even when SDL_ttf's text renderer
    // suppresses the character (for example U+00AD soft hyphen). Rendering
    // such text fails with "Text has zero width" rather than returning an
    // empty surface. Measure with the same selected font/style first; retain
    // the advance and cache an empty glyph, just as for a space. Measurement
    // and all other rendering/atlas errors still propagate normally.
    char text[5]{};
    if (codePoint <= 0x7f) {
        text[0] = char(codePoint);
    }
    else if (codePoint <= 0x7ff) {
        text[0] = char(0xc0 | (codePoint >> 6));
        text[1] = char(0x80 | (codePoint & 0x3f));
    }
    else if (codePoint <= 0xffff) {
        text[0] = char(0xe0 | (codePoint >> 12));
        text[1] = char(0x80 | ((codePoint >> 6) & 0x3f));
        text[2] = char(0x80 | (codePoint & 0x3f));
    }
    else {
        text[0] = char(0xf0 | (codePoint >> 18));
        text[1] = char(0x80 | ((codePoint >> 12) & 0x3f));
        text[2] = char(0x80 | ((codePoint >> 6) & 0x3f));
        text[3] = char(0x80 | (codePoint & 0x3f));
    }
    int textWidth = 0;
    check(TTF_SizeUTF8(font, text, &textWidth, nullptr));
    if (textWidth == 0) {
        state.glyphs.emplace(key, glyph);
        return glyph;
    }
    Surface rendered(TTF_RenderGlyph32_Blended(
                         font, codePoint, SDL_Color{255, 255, 255, 255}),
                     SDL_FreeSurface);
    if (!rendered && fallback) {
        // A system font that says it has the glyph and cannot draw it (a colour emoji font
        // without PNG support): the replacement glyph instead of failing the frame.
        for (const char32_t replacement : {U'\ufffd', U'?'}) {
            if (TTF_GlyphIsProvided32(state.font.get(), replacement)) {
                const auto instead = getOrInsert(replacement, attributes);
                state.glyphs.emplace(key, instead);
                return instead;
            }
        }
    }
    if (!rendered) {
        throw std::runtime_error(TTF_GetError());
    }
    Surface pixels(
        SDL_ConvertSurfaceFormat(rendered.get(), SDL_PIXELFORMAT_RGBA32, 0),
        SDL_FreeSurface);
    if (!pixels) {
        throw std::runtime_error(SDL_GetError());
    }
    // A colour glyph (an emoji from a colour font) keeps its colours: drawn without the cell's
    // ink. Grey pixels only (any font's ordinary glyphs) take the ink as usual.
    if (fallback) {
        const auto *p = static_cast<const std::uint8_t *>(pixels->pixels);
        for (int row = 0; row < pixels->h && !glyph.color; ++row) {
            for (int column = 0; column < pixels->w; ++column) {
                const auto *px = p + row * pixels->pitch + column * 4;
                if (px[3] > 16 && (px[0] != px[1] || px[1] != px[2])) {
                    glyph.color = true;
                    break;
                }
            }
        }
    }
    // SDL_ttf renders a baseline-aligned surface, including its top/left
    // padding.
    glyph.bearingX = std::min(0, minX);
    glyph.bearingY = std::max(TTF_FontAscent(font), maxY);
    if (fallback) {
        // Keep the primary font's grid. Shrink and center wider fallback
        // bitmaps rather than letting them overlap neighboring cells.
        const int cellWidth = std::max(1, glyph.advanceX);
        const int cellHeight = std::max(1, lineHeight());
        if (pixels->w > cellWidth || pixels->h > cellHeight) {
            const double scale = std::min(double(cellWidth) / pixels->w,
                                          double(cellHeight) / pixels->h);
            const int w = std::max(1, int(pixels->w * scale));
            const int h = std::max(1, int(pixels->h * scale));
            Surface fitted(SDL_CreateRGBSurfaceWithFormat(
                               0, w, h, 32, SDL_PIXELFORMAT_RGBA32),
                           SDL_FreeSurface);
            if (!fitted) {
                throw std::runtime_error(SDL_GetError());
            }
            check(SDL_SetSurfaceBlendMode(pixels.get(), SDL_BLENDMODE_NONE));
            check(SDL_BlitScaled(pixels.get(), nullptr, fitted.get(), nullptr));
            glyph.bearingY = int(glyph.bearingY * scale);
            pixels = std::move(fitted);
        }
        glyph.bearingX = (cellWidth - pixels->w) / 2;
        glyph.bearingY = std::clamp(
            glyph.bearingY, ascent() - (cellHeight - pixels->h), ascent());
    }
    int x = state.x;
    int y = state.y;
    int shelfHeight = state.shelfHeight;
    if (pixels->w > state.width - 2 || pixels->h > state.height - 2) {
        throw std::runtime_error("Glyph is larger than the atlas");
    }
    if (x + pixels->w + 1 > state.width) {
        x = 1;
        y += shelfHeight + 1;
        shelfHeight = 0;
    }
    if (y + pixels->h + 1 > state.height) {
        throw std::runtime_error("Glyph atlas is full");
    }
    glyph.source = {x, y, pixels->w, pixels->h};
    check(SDL_UpdateTexture(
        state.texture.get(), &glyph.source, pixels->pixels, pixels->pitch));
    state.glyphs.emplace(key, glyph);
    state.x = x + pixels->w + 1;
    state.y = y;
    state.shelfHeight = std::max(shelfHeight, pixels->h);
    return glyph;
}

SDL_Texture *GlyphAtlas::texture() const noexcept {
    return impl_->texture.get();
}
int GlyphAtlas::ascent() const noexcept {
    return TTF_FontAscent(impl_->font.get());
}
int GlyphAtlas::lineHeight() const noexcept {
    return TTF_FontLineSkip(impl_->font.get());
}
