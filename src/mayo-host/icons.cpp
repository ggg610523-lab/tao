// SPDX-License-Identifier: GPL-3.0-only
// Theme icons and symbol images for the native Mayonnaise host.
//
// This is the same image contract as src/appkit-host/images.cpp: icons are
// looked up in the theme and decoded to premultiplied ARGB32. SF-style chrome
// glyphs (sidebar, circular arrows, ellipsis, checks, chevrons) use the native
// mayo::Icon vector set; detailed content symbols use the real SVG files
// shipped beside the host, cropped to their ink bounds and rasterised with the
// same Skia-backed pipeline as the original host.

#include "app.hpp"
#include "interface.h"
#include "mayo_glyphs.hpp"

#include "ui/bitmap.h"
#include "ui/icon.h"

#include <dlfcn.h>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <unistd.h>
#include <utility>
#include <vector>

namespace cutefish::reef {
namespace {

// What a program gets of a bitmap: premultiplied ARGB32, tightly packed.
void* pixelsOf(const ui::Bitmap& bitmap, int* width, int* height)
{
    if (bitmap.isNull())
        return nullptr;
    const ui::Bitmap argb = bitmap.format() == ui::Bitmap::Format::Argb32Premultiplied
        ? bitmap
        : bitmap.converted(ui::Bitmap::Format::Argb32Premultiplied);
    const size_t rowBytes = size_t(argb.width()) * 4;
    uint8_t* pixels = static_cast<uint8_t*>(malloc(rowBytes * argb.height()));
    if (!pixels)
        return nullptr;
    for (int y = 0; y < argb.height(); y++)
        memcpy(pixels + y * rowBytes, argb.constScanLine(y), rowBytes);
    *width = argb.width();
    *height = argb.height();
    return pixels;
}

// A drawing of lines, as the text of its file.
struct Symbol
{
    std::string svg;
    double strokeWidth = 2;
    // Of the lines without their width.
    double bounds[4] = {0, 0, 24, 24};
};

static const std::string& symbolsDirectory()
{
    static const std::string directory = []() -> std::string {
        Dl_info info = {};
        if (!dladdr(reinterpret_cast<void*>(symbolsDirectory), &info) || !info.dli_fname)
            return {};
        const std::string path = info.dli_fname;
        return path.substr(0, path.rfind('/') + 1) + "symbols/";
    }();
    return directory;
}

// CotEditor asks for SF Symbol names while the shipped symbol set mixes SF
// dots with kebab-case file names. Resolve both spellings to the real SVG, so
// every symbol image comes from the same Skia-backed SVG pipeline as Reef.
struct SymbolAlias
{
    const char* name;
    const char* file;
};

constexpr SymbolAlias kSymbolAliases[] = {
    {"applescript.fill", "apple.terminal.fill"},
    {"applescript-fill", "apple.terminal.fill"},
    {"apple-terminal-fill", "apple.terminal.fill"},
    {"exclamationmark.triangle", "alert-triangle"},
    {"exclamationmark-triangle", "alert-triangle"},
    {"dog.fill", "dog"},
    {"dog-fill", "dog"},
    {"arrow.forward.circle", "arrow-right-circle"},
    {"arrow.forward.circle.fill", "arrow-right-circle"},
    {"arrow.backward.to.line", "arrow-left-to-line"},
    {"arrow.forward.to.line", "arrow-right-to-line"},
    {"arrow.left.to.line", "arrow-left-to-line"},
    {"arrow.right.to.line", "arrow-right-to-line"},
    {"ellipsis.circle", "circle-ellipsis"},
    {"ellipsis-circle", "circle-ellipsis"},
    {"gearshape", "cog"},
    {"gearshape-fill", "cog"},
    {"xmark", "x"},
    {"document", "file"},
};

static std::string normalizedSymbolName(const char* name)
{
    std::string result;
    if (!name)
        return result;
    for (const unsigned char c : std::string(name)) {
        const char lower = static_cast<char>(std::tolower(c));
        if (lower == '.' || lower == '_' || lower == ':' || lower == ' ')
            result += '-';
        else
            result += lower;
    }
    return result;
}

// CotEditor asks for AppKit/SF Symbol names. Mayonnaise deliberately ships its
// own vector icon set instead of SF Symbols, so the UI glyphs CotEditor uses
// for chrome (sidebar, circular arrows, ellipsis, checks, chevrons) come from
// that set. Detailed content symbols still come from the shipped SVG/Skia
// pipeline, which is why this is a preference list and not a blanket alias.
static bool mayoPreferredGlyph(const char* name)
{
    const std::string key = normalizedSymbolName(name);
    if (key.empty())
        return false;
    constexpr char kFamilies[][32] = {
        "sidebar",
        "ellipsis",
        "circle-ellipsis",
        "arrow-backward-circle",
        "arrow-left-circle",
        "arrow-right-circle",
        "arrow-forward-circle",
        "arrow-up-circle",
        "arrow-down-circle",
        "checkmark",
        "check",
        "xmark",
        "close",
        "plus",
        "add",
        "minus",
        "remove",
        "chevron-left",
        "chevron-right",
        "chevron-up",
        "chevron-down",
        "chevron-up-down",
        "gear",
        "gearshape",
        "cog",
        "info",
        "magnifier",
        "search",
    };
    for (const char* family : kFamilies) {
        const std::string base = family;
        if (key == base || key.rfind(base + "-", 0) == 0)
            return mayo_host::mayoGlyphExists(name);
    }
    return false;
}

static bool symbolFileExists(const std::string& name)
{
    return !name.empty() && !symbolsDirectory().empty() && access((symbolsDirectory() + name + ".svg").c_str(), R_OK) == 0;
}

static std::string resolvedSymbolName(const char* name)
{
    if (!name || !*name || strchr(name, '/') || symbolsDirectory().empty())
        return {};
    const std::string original(name);
    if (symbolFileExists(original))
        return original;
    const std::string key = normalizedSymbolName(name);
    if (symbolFileExists(key))
        return key;
    for (const SymbolAlias& alias : kSymbolAliases) {
        if (key == normalizedSymbolName(alias.name))
            return alias.file;
    }
    // A filled SF symbol may only be shipped as its unfilled drawing.
    constexpr char suffix[] = "-fill";
    if (key.size() > sizeof suffix - 1 && key.compare(key.size() - sizeof suffix + 1, sizeof suffix - 1, suffix) == 0) {
        const std::string base = key.substr(0, key.size() - sizeof suffix + 1);
        if (symbolFileExists(base))
            return base;
    }
    return original;
}

// Empty for a name that is none.
static std::string symbolPath(const char* name)
{
    const std::string resolved = resolvedSymbolName(name);
    return resolved.empty() ? std::string{} : symbolsDirectory() + resolved + ".svg";
}

// Attributes of the root element.
static std::string attribute(const std::string& svg, const char* name)
{
    const size_t begin = svg.find("<svg");
    const size_t end = begin == std::string::npos ? std::string::npos : svg.find('>', begin);
    const std::string key = std::string(" ") + name + "=\"";
    const size_t at = begin == std::string::npos ? std::string::npos : svg.find(key, begin);
    if (at == std::string::npos || at > end)
        return {};
    const size_t value = at + key.size();
    const size_t quote = svg.find('"', value);
    if (quote == std::string::npos)
        return {};
    return svg.substr(value, quote - value);
}

static void setAttribute(std::string& svg, const char* name, const std::string& value)
{
    const size_t begin = svg.find("<svg");
    if (begin == std::string::npos)
        return;
    const size_t end = svg.find('>', begin);
    const std::string key = std::string(" ") + name + "=\"";
    const size_t at = svg.find(key, begin);
    if (at != std::string::npos && at < end) {
        const size_t old = at + key.size();
        const size_t quote = svg.find('"', old);
        if (quote != std::string::npos)
            svg.replace(old, quote - old, value);
        return;
    }
    svg.insert(begin + 4, key + value + "\"");
}

// Lucide symbols paint with `currentColor`. The SVG decoder resolves that to
// black, but CotEditor uses these as template images tinted by its own palette.
// Bake in the text colour we last saw the program draw, so symbols stay visible
// whether its theme is dark or light.
static std::string withSymbolColor(std::string svg)
{
    const uint32_t tint = mayo_host::symbolTint();
    char color[8];
    snprintf(color, sizeof color, "#%06x", tint & 0xffffffu);
    static constexpr char current[] = "currentColor";
    for (size_t at = svg.find(current); at != std::string::npos; at = svg.find(current, at)) {
        svg.replace(at, sizeof current - 1, color);
        at += strlen(color);
    }
    return svg;
}

// The part of the file in the box, drawn in another size; all lines are
// `weight` times as wide.
static std::string symbolPart(std::string svg, const double* box, int width, int height, double weight, bool filled)
{
    svg = withSymbolColor(std::move(svg));
    char text[128];
    snprintf(text, sizeof text, "%.5f %.5f %.5f %.5f", box[0], box[1], box[2], box[3]);
    setAttribute(svg, "viewBox", text);
    setAttribute(svg, "width", std::to_string(width));
    setAttribute(svg, "height", std::to_string(height));
    static const std::string key = "stroke-width=\"";
    for (size_t at = svg.find(key); at != std::string::npos; at = svg.find(key, at)) {
        at += key.size();
        const size_t quote = svg.find('"', at);
        if (quote == std::string::npos)
            break;
        double strokeWidth = 0;
        std::from_chars(svg.data() + at, svg.data() + quote, strokeWidth);
        const std::to_chars_result result = std::to_chars(text, text + sizeof text, weight * strokeWidth);
        svg.replace(at, quote - at, text, result.ptr - text);
    }
    if (filled && attribute(svg, "fill") == "none")
        setAttribute(svg, "fill", "currentColor");
    return svg;
}

static const Symbol* symbolAt(const std::string& path)
{
    static std::mutex mutex;
    static std::map<std::string, std::unique_ptr<Symbol>> symbols;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = symbols.find(path);
        if (found != symbols.end())
            return found->second.get();
    }
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return nullptr;
    auto symbol = std::make_unique<Symbol>();
    symbol->svg.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
    const std::string strokeWidth = attribute(symbol->svg, "stroke-width");
    if (!strokeWidth.empty())
        std::from_chars(strokeWidth.data(), strokeWidth.data() + strokeWidth.size(), symbol->strokeWidth);
    if (symbol->strokeWidth <= 0)
        symbol->strokeWidth = 2;
    // Drawn large in thin lines to see where they are.
    constexpr int units = 24;
    constexpr int scale = 20;
    const double box[4] = {0, 0, units, units};
    const ui::Bitmap bitmap = ui::Bitmap::decode(
        symbolPart(symbol->svg, box, units * scale, units * scale, 0.03 / symbol->strokeWidth, false),
        {units * scale, units * scale});
    int left = bitmap.width(), top = bitmap.height(), right = -1, bottom = -1;
    for (int y = 0; y < bitmap.height(); y++) {
        for (int x = 0; x < bitmap.width(); x++) {
            if (bitmap.alpha(x, y) <= 8)
                continue;
            left = std::min(left, x);
            right = std::max(right, x);
            top = std::min(top, y);
            bottom = std::max(bottom, y);
        }
    }
    if (right >= 0) {
        symbol->bounds[0] = double(left) / scale;
        symbol->bounds[1] = double(top) / scale;
        symbol->bounds[2] = double(right + 1 - left) / scale;
        symbol->bounds[3] = double(bottom + 1 - top) / scale;
    }
    std::lock_guard<std::mutex> lock(mutex);
    std::unique_ptr<Symbol>& kept = symbols[path];
    if (!kept)
        kept = std::move(symbol);
    return kept.get();
}

// How many pixels a unit of the file gets: lines of the weight reach the sides of the rectangle.
static double symbolScale(const double* bounds, const double* rect, double weight)
{
    const double drawnWidth = std::max(rect[2] - weight, 0.1);
    const double drawnHeight = std::max(rect[3] - weight, 0.1);
    double scale = 0;
    if (bounds[2] >= 1)
        scale = drawnWidth / bounds[2];
    if (bounds[3] >= 1) {
        const double vertical = drawnHeight / bounds[3];
        scale = scale > 0 ? std::min(scale, vertical) : vertical;
    }
    if (scale <= 0)
        scale = drawnWidth / std::max(bounds[2], 1.0);
    return scale;
}

static ui::Bitmap drawSymbol(const Symbol& symbol, int width, int height, const double* rect, double weight, bool filled,
                             int margin)
{
    const double* bounds = symbol.bounds;
    const double scale = symbolScale(bounds, rect, weight);
    const int fullWidth = width + 2 * margin;
    const int fullHeight = height + 2 * margin;
    const double box[4] = {bounds[0] + bounds[2] / 2 - (rect[0] + rect[2] / 2 + margin) / scale,
                           bounds[1] + bounds[3] / 2 - (rect[1] + rect[3] / 2 + margin) / scale, fullWidth / scale,
                           fullHeight / scale};
    const double strokes = weight / scale / symbol.strokeWidth;
    return ui::Bitmap::decode(symbolPart(symbol.svg, box, fullWidth, fullHeight, strokes, filled), {fullWidth, fullHeight});
}

}  // namespace

// 82
void* iconPixels(const char* name, int size, int* width, int* height)
{
    if (!name || !*name || size <= 0)
        return nullptr;
    const std::string path = ui::themeIconPath(name, size, 1);
    if (mayo_host::debugEnabled())
        std::fprintf(stderr, "mayo-host: icon name=%s size=%d path=%s\n", name, size, path.c_str());
    if (!path.empty()) {
        const ui::Bitmap bitmap = ui::Bitmap::decodeFile(path, {size, size});
        if (!bitmap.isNull())
            return pixelsOf(bitmap, width, height);
    }
    // Missing theme icons use a Mayo vector glyph when this is one of the
    // app chrome symbols; everything else falls back to the shipped SVG set
    // through the same Skia-backed raster pipeline as the original host.
    if (mayoPreferredGlyph(name))
        return mayo_host::mayoGlyphImage(name, size, mayo_host::symbolTint(), width,
                                         height);
    const std::string symbol = symbolPath(name);
    const Symbol* drawn = symbolAt(symbol);
    if (!drawn)
        return nullptr;
    const double rect[4] = {0, 0, static_cast<double>(size), static_cast<double>(size)};
    const ui::Bitmap bitmap = drawSymbol(*drawn, size, size, rect, 1.7, false, 0);
    return pixelsOf(bitmap, width, height);
}

// 301
void* iconPixelsScaled(const char* name, int size, int pixelSize, int* width, int* height)
{
    if (!name || !*name || size <= 0 || pixelSize <= 0)
        return nullptr;
    const std::string path = ui::themeIconPath(name, size, 1);
    if (!path.empty()) {
        const ui::Bitmap bitmap = ui::Bitmap::decodeFile(path, {pixelSize, pixelSize});
        if (!bitmap.isNull())
            return pixelsOf(bitmap, width, height);
    }
    if (mayoPreferredGlyph(name))
        return mayo_host::mayoGlyphImage(name, pixelSize, mayo_host::symbolTint(), width,
                                         height);
    const std::string symbol = symbolPath(name);
    const Symbol* drawn = symbolAt(symbol);
    if (!drawn)
        return nullptr;
    const double rect[4] = {0, 0, static_cast<double>(pixelSize), static_cast<double>(pixelSize)};
    const ui::Bitmap bitmap = drawSymbol(*drawn, pixelSize, pixelSize, rect, 1.7, false, 0);
    return pixelsOf(bitmap, width, height);
}

// 211
int symbolExists(const char* name)
{
    const bool mayo = mayoPreferredGlyph(name);
    const std::string path = mayo ? std::string{} : symbolPath(name);
    const bool skia = !mayo && !path.empty() && access(path.c_str(), R_OK) == 0;
    const bool fallback = !mayo && !skia && mayo_host::mayoGlyphExists(name);
    const bool exists = mayo || skia || fallback;
    if (mayo_host::debugEnabled())
        std::fprintf(stderr, "mayo-host: symbol exists=%d source=%s name=%s path=%s\n", exists ? 1 : 0,
                     mayo ? "mayo" : fallback ? "mayo-fallback" : "skia", name ? name : "", path.c_str());
    return exists ? 1 : 0;
}

// 212
int symbolBounds(const char* name, double* bounds)
{
    if (!bounds)
        return 0;
    if (mayoPreferredGlyph(name)) {
        mayo_host::mayoGlyphBounds(name, bounds);
        return bounds[2] > 0 ? 1 : 0;
    }
    const std::string path = symbolPath(name);
    const Symbol* symbol = path.empty() ? nullptr : symbolAt(path);
    if (symbol) {
        std::copy(symbol->bounds, symbol->bounds + 4, bounds);
        return 1;
    }
    if (mayo_host::mayoGlyphExists(name)) {
        mayo_host::mayoGlyphBounds(name, bounds);
        return 1;
    }
    return 0;
}

// 210
void* symbolPixels(const char* name, int width, int height, const double* rect, double weight, int filled, int margin,
                   int* pixelWidth, int* pixelHeight)
{
    if (!name || width <= 0 || height <= 0 || !rect)
        return nullptr;
    const uint32_t tint = mayo_host::symbolTint();
    const bool mayo = mayoPreferredGlyph(name);
    const std::string path = mayo ? std::string{} : symbolPath(name);
    const Symbol* symbol = path.empty() ? nullptr : symbolAt(path);

    if (mayo || !symbol) {
        void* pixels = mayo_host::mayoGlyphPixels(name, width, height, rect, weight, tint, pixelWidth, pixelHeight);
        if (pixels && mayo_host::debugEnabled()) {
            int covered = 0;
            unsigned long long red = 0, green = 0, blue = 0;
            const auto* argb = static_cast<const uint32_t*>(pixels);
            for (int i = 0; i < *pixelWidth * *pixelHeight; ++i) {
                if ((argb[i] >> 24) <= 8)
                    continue;
                ++covered;
                red += (argb[i] >> 16) & 0xff;
                green += (argb[i] >> 8) & 0xff;
                blue += argb[i] & 0xff;
            }
            std::fprintf(stderr,
                         "mayo-host: symbol pixels=%s source=mayo %dx%d -> %dx%d covered=%d rgb=%llu,%llu,%llu\n",
                         name, width, height, *pixelWidth, *pixelHeight, covered,
                         covered ? red / static_cast<unsigned long long>(covered) : 0,
                         covered ? green / static_cast<unsigned long long>(covered) : 0,
                         covered ? blue / static_cast<unsigned long long>(covered) : 0);
        }
        if (pixels)
            return pixels;
        if (mayo)
            return nullptr;
    }
    if (!symbol)
        return nullptr;

    char key[384];
    snprintf(key, sizeof key, "%s %06x %d %d %.3f %.3f %.3f %.3f %.4f %d %d", path.c_str(), tint & 0xffffffu, width,
             height, rect[0], rect[1], rect[2], rect[3], weight, filled, margin);
    static std::mutex mutex;
    static std::map<std::string, ui::Bitmap> bitmaps;
    ui::Bitmap bitmap;
    {
        std::lock_guard<std::mutex> lock(mutex);
        const auto found = bitmaps.find(key);
        if (found != bitmaps.end())
            bitmap = found->second;
    }
    if (bitmap.isNull()) {
        bitmap = drawSymbol(*symbol, width, height, rect, weight, filled, margin);
        if (bitmap.isNull())
            return nullptr;
        std::lock_guard<std::mutex> lock(mutex);
        if (bitmaps.size() >= 512)
            bitmaps.clear();
        bitmaps.emplace(key, bitmap);
    }
    if (mayo_host::debugEnabled()) {
        int covered = 0;
        unsigned long long red = 0, green = 0, blue = 0;
        for (int y = 0; y < bitmap.height(); ++y) {
            for (int x = 0; x < bitmap.width(); ++x) {
                const uint32_t pixel = bitmap.pixel(x, y);
                if ((pixel >> 24) <= 8)
                    continue;
                ++covered;
                red += (pixel >> 16) & 0xff;
                green += (pixel >> 8) & 0xff;
                blue += pixel & 0xff;
            }
        }
        std::fprintf(stderr,
                     "mayo-host: symbol pixels=%s source=skia %dx%d -> %dx%d covered=%d rgb=%llu,%llu,%llu\n",
                     name, width, height, bitmap.width(), bitmap.height(), covered,
                     covered ? red / static_cast<unsigned long long>(covered) : 0,
                     covered ? green / static_cast<unsigned long long>(covered) : 0,
                     covered ? blue / static_cast<unsigned long long>(covered) : 0);
    }
    return pixelsOf(bitmap, pixelWidth, pixelHeight);
}

}  // namespace cutefish::reef
