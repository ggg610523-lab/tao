// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <mayonnaise/icon.hpp>

#include <cstdint>

namespace mayo_host {

struct MayoGlyph {
    mayo::Icon icon = mayo::Icon::None;
    bool filled = false;
    // Some SF-style names mean a Mayo shape with a small composition added:
    // `sidebar.right` is the mirrored Sidebar icon and `*.circle` adds a ring.
    bool mirrored = false;
    bool circled = false;
};

/// Reef names its images with AppKit/SF-symbol names. When the name maps to one
/// of Mayonnaise's own vector icons, rasterise that exact shape to the host's
/// premultiplied ARGB32 contract instead of borrowing an unrelated SVG.
bool mayoGlyphForName(const char* name, MayoGlyph* glyph);
bool mayoGlyphExists(const char* name);
void mayoGlyphBounds(const char* name, double* bounds);
void* mayoGlyphPixels(const char* name, int width, int height, const double* rect, double weight, uint32_t tint,
                      int* outWidth, int* outHeight);
void* mayoGlyphImage(const char* name, int size, uint32_t tint, int* outWidth, int* outHeight);

}  // namespace mayo_host
