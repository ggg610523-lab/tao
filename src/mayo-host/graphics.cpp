// SPDX-License-Identifier: GPL-3.0-only
// Native Mayonnaise host: the drawing context, text/paragraph layout, fonts,
// images, clipboard and menus.

#include "graphics.hpp"

#include "app.hpp"
#include "native_menu.hpp"
#include "types.hpp"

#include <render/image_io.hpp>

#include <mayonnaise/font.hpp>
#include <mayonnaise/painter.hpp>
#include <mayonnaise/theme.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <unordered_map>

namespace mayo_host {

mayo::Color withAlpha(mayo::Color color, double alpha) {
    color.a = std::clamp(color.a * static_cast<float>(alpha), 0.0f, 1.0f);
    return color;
}

namespace {

std::unordered_map<std::string, mayo::FontFamily> g_families;

mayo::Color colorOf(double red, double green, double blue, double alpha) {
    auto q = [](double v) { return std::clamp(static_cast<float>(v), 0.0f, 1.0f); };
    return {q(red), q(green), q(blue), q(alpha)};
}

struct GradientStop {
    double offset = 0;
    mayo::Color color;
};

std::vector<GradientStop> gradientStops(const double* offsets, const double* colors, unsigned count) {
    std::vector<GradientStop> stops;
    if (!offsets || !colors)
        return stops;
    stops.reserve(count);
    for (unsigned i = 0; i < count; ++i)
        stops.push_back({offsets[i], colorOf(colors[i * 4], colors[i * 4 + 1], colors[i * 4 + 2], colors[i * 4 + 3])});
    std::stable_sort(stops.begin(), stops.end(), [](const auto& a, const auto& b) { return a.offset < b.offset; });
    return stops;
}

mayo::Color sampleGradient(const std::vector<GradientStop>& stops, double t) {
    if (stops.empty())
        return mayo::Color::transparent();
    if (t <= stops.front().offset)
        return stops.front().color;
    if (t >= stops.back().offset)
        return stops.back().color;
    for (size_t i = 1; i < stops.size(); ++i) {
        if (t > stops[i].offset)
            continue;
        const double span = stops[i].offset - stops[i - 1].offset;
        const double f = span > 0 ? (t - stops[i - 1].offset) / span : 0;
        const auto& a = stops[i - 1].color;
        const auto& b = stops[i].color;
        return {a.r + (b.r - a.r) * static_cast<float>(f), a.g + (b.g - a.g) * static_cast<float>(f),
                a.b + (b.b - a.b) * static_cast<float>(f), a.a + (b.a - a.a) * static_cast<float>(f)};
    }
    return stops.back().color;
}

// Mayonnaise has two-stop gradients. The ABI has arbitrary stops, so paint the
// clip in thin strips and interpolate the stops ourselves. This also preserves
// the toolkit behaviour of filling the whole clip, not just the axis rectangle.
void fillGradient(mayo::Painter& painter, const mayo::Rect& clip, const std::vector<GradientStop>& stops,
                  mayo::Point start, mayo::Point end, double alpha, bool padStart, bool padEnd) {
    if (stops.empty() || clip.width <= 0 || clip.height <= 0)
        return;
    const double dx = end.x - start.x;
    const double dy = end.y - start.y;
    const double lengthSq = dx * dx + dy * dy;
    if (lengthSq <= 0) {
        painter.fillRect(clip, withAlpha(stops.back().color, alpha));
        return;
    }
    const bool vertical = std::abs(dy) >= std::abs(dx);
    const double low = vertical ? clip.y : clip.x;
    const double high = vertical ? clip.bottom() : clip.right();
    const double point = vertical ? start.y : start.x;
    const double span = vertical ? dy : dx;
    const double step = 1.0 / std::max(1.0f, painter.scale());
    const double origin = vertical ? clip.x : clip.y;
    const double extent = vertical ? clip.width : clip.height;
    for (double p = low; p < high; p += step) {
        const double t = ((p + step * 0.5) - point) / span;
        if (!padStart && !padEnd && (t < 0 || t > 1))
            continue;
        if (!padStart && t < 0)
            continue;
        if (!padEnd && t > 1)
            continue;
        const mayo::Color color = withAlpha(sampleGradient(stops, t), alpha);
        if (vertical)
            painter.fillRect({clip.x, static_cast<float>(p), clip.width, static_cast<float>(step + 0.5)}, color);
        else
            painter.fillRect({static_cast<float>(p), clip.y, static_cast<float>(step + 0.5), clip.height}, color);
    }
    (void)origin;
    (void)extent;
}

std::vector<std::vector<mayo::Point>> pathContours(const reef_ui_path_element* elements, unsigned count,
                                                   const Matrix& transform) {
    std::vector<std::vector<mayo::Point>> contours;
    std::vector<mayo::Point> current;
    for (unsigned i = 0; i < count; ++i) {
        const reef_ui_path_element& e = elements[i];
        if (e.type == 0) {
            if (current.size() > 1)
                contours.push_back(std::move(current));
            current.clear();
            current.push_back(transform.apply(e.points[0], e.points[1]));
        } else if (e.type == 1) {
            if (!current.empty())
                current.push_back(transform.apply(e.points[0], e.points[1]));
        } else if (e.type == 3) {
            if (current.empty())
                continue;
            const mayo::Point p0 = current.back();
            const mayo::Point c1 = transform.apply(e.points[0], e.points[1]);
            const mayo::Point c2 = transform.apply(e.points[2], e.points[3]);
            const mayo::Point p3 = transform.apply(e.points[4], e.points[5]);
            constexpr int steps = 12;
            for (int s = 1; s <= steps; ++s) {
                const double t = static_cast<double>(s) / steps;
                const double u = 1 - t;
                current.push_back({static_cast<float>(u * u * u * p0.x + 3 * u * u * t * c1.x + 3 * u * t * t * c2.x + t * t * t * p3.x),
                                   static_cast<float>(u * u * u * p0.y + 3 * u * u * t * c1.y + 3 * u * t * t * c2.y + t * t * t * p3.y)});
            }
        }
    }
    if (current.size() > 1)
        contours.push_back(std::move(current));
    return contours;
}

void fillContours(mayo::Painter& painter, const std::vector<std::vector<mayo::Point>>& contours, const mayo::Color& color,
                  float scale) {
    float top = std::numeric_limits<float>::max();
    float bottom = std::numeric_limits<float>::lowest();
    for (const auto& contour : contours)
        for (const auto& p : contour) {
            top = std::min(top, p.y);
            bottom = std::max(bottom, p.y);
        }
    if (!std::isfinite(top) || bottom <= top)
        return;
    const float step = 1.0f / std::max(1.0f, scale);
    std::vector<float> intersections;
    for (float y = top; y < bottom; y += step) {
        intersections.clear();
        for (const auto& contour : contours) {
            const size_t n = contour.size();
            for (size_t i = 0; i < n; ++i) {
                const mayo::Point a = contour[i];
                const mayo::Point b = contour[(i + 1) % n];
                if ((a.y <= y && b.y > y) || (b.y <= y && a.y > y)) {
                    const float t = (y - a.y) / (b.y - a.y);
                    intersections.push_back(a.x + t * (b.x - a.x));
                }
            }
        }
        std::sort(intersections.begin(), intersections.end());
        for (size_t i = 1; i < intersections.size(); i += 2) {
            const float left = intersections[i - 1];
            const float right = intersections[i];
            if (right > left)
                painter.fillRect({left, y, right - left, step + 0.5f}, color);
        }
    }
}

void strokeContours(mayo::Painter& painter, const std::vector<std::vector<mayo::Point>>& contours, const mayo::Color& color,
                    float width, const std::vector<double>& dashes, double dashOffset) {
    for (const auto& contour : contours) {
        const size_t n = contour.size();
        for (size_t i = 0; i + 1 < n; ++i)
            painter.drawLine(contour[i], contour[i + 1], color, width);
        if (n > 2 && contour.front() != contour.back())
            painter.drawLine(contour.back(), contour.front(), color, width);
    }
    (void)dashes;
    (void)dashOffset;
}

void ensurePainter(reef_ui_gc* gc) {
    if (!gc || !gc->painter)
        return;
}

std::vector<uint8_t> argbToRgba(const void* pixels, int width, int height, size_t stride, bool straight) {
    std::vector<uint8_t> out;
    if (!pixels || width <= 0 || height <= 0)
        return out;
    out.resize(static_cast<size_t>(width) * height * 4);
    const auto* source = static_cast<const uint8_t*>(pixels);
    const size_t row = stride ? stride : static_cast<size_t>(width) * 4;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const uint32_t value = *reinterpret_cast<const uint32_t*>(source + y * row + x * 4);
            const uint8_t a = static_cast<uint8_t>(value >> 24);
            uint8_t r = static_cast<uint8_t>((value >> 16) & 0xff);
            uint8_t g = static_cast<uint8_t>((value >> 8) & 0xff);
            uint8_t b = static_cast<uint8_t>(value & 0xff);
            if (!straight && a != 255 && a != 0) {
                r = static_cast<uint8_t>(std::min(255, (r * 255) / a));
                g = static_cast<uint8_t>(std::min(255, (g * 255) / a));
                b = static_cast<uint8_t>(std::min(255, (b * 255) / a));
            }
            uint8_t* dst = out.data() + (static_cast<size_t>(y) * width + x) * 4;
            dst[0] = r;
            dst[1] = g;
            dst[2] = b;
            dst[3] = a;
        }
    }
    return out;
}

std::vector<uint8_t> rgbaToArgb(const std::vector<uint8_t>& rgba) {
    std::vector<uint8_t> out(rgba.size());
    for (size_t i = 0; i + 3 < rgba.size(); i += 4) {
        // The ABI's ARGB32 bitmap is stored as B, G, R, A on little endian.
        out[i] = rgba[i + 2];
        out[i + 1] = rgba[i + 1];
        out[i + 2] = rgba[i];
        out[i + 3] = rgba[i + 3];
    }
    return out;
}

std::vector<uint8_t> rgbaPremultipliedToRgba(const void* pixels, int width, int height, size_t stride) {
    std::vector<uint8_t> out;
    if (!pixels || width <= 0 || height <= 0)
        return out;
    out.resize(static_cast<size_t>(width) * height * 4);
    const auto* source = static_cast<const uint8_t*>(pixels);
    const size_t row = stride ? stride : static_cast<size_t>(width) * 4;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const uint8_t* src = source + y * row + x * 4;
            uint8_t* dst = out.data() + (static_cast<size_t>(y) * width + x) * 4;
            const uint8_t a = src[3];
            const auto unpremultiply = [a](uint8_t value) {
                return a == 0 ? uint8_t{0} : static_cast<uint8_t>(std::min(255, (value * 255) / a));
            };
            dst[0] = unpremultiply(src[0]);
            dst[1] = unpremultiply(src[1]);
            dst[2] = unpremultiply(src[2]);
            dst[3] = a;
        }
    }
    return out;
}

/// Trace the first app-created panel draw. Used to diagnose clipped labels in
/// File > Print without capturing private GUI state outside the project.
bool tracePanel(const reef_ui_gc* gc) {
    static int budget = 12000;
    if (budget <= 0 || !gc || !gc->window)
        return false;
    if (gc->window->size.width > 700 || gc->window->size.height < 300)
        return false;
    if (!std::getenv("MAYO_HOST_PANEL_TRACE"))
        return false;
    --budget;
    return true;
}

const reef_ui_text_run* runAt(const reef_ui_paragraph& paragraph, size_t byte) {
    for (const auto& run : paragraph.runs) {
        if (byte >= run.start && byte < run.start + run.length)
            return &run;
    }
    return nullptr;
}

double widthBetween(const reef_ui_paragraph& paragraph, size_t begin, size_t end) {
    double width = 0;
    size_t i = begin;
    while (i < end && i < paragraph.text.size()) {
        const reef_ui_text_run* run = runAt(paragraph, i);
        const mayo::Font font = fontFor(run ? run->family : nullptr, run ? run->size : 13, run && run->bold,
                                        run && run->italic);
        unsigned char lead = static_cast<unsigned char>(paragraph.text[i]);
        size_t length = 1;
        if ((lead & 0xe0) == 0xc0 && i + 1 < paragraph.text.size()) length = 2;
        else if ((lead & 0xf0) == 0xe0 && i + 2 < paragraph.text.size()) length = 3;
        else if ((lead & 0xf8) == 0xf0 && i + 3 < paragraph.text.size()) length = 4;
        length = std::min(length, end - i);
        char32_t cp = 0;
        for (size_t j = 0; j < length; ++j)
            cp = (cp << 6) | (static_cast<unsigned char>(paragraph.text[i + j]) & 0x3fu);
        if (length == 1) cp = lead;
        else if (length == 2) cp = lead & 0x1fu;
        else if (length == 3) cp = lead & 0x0fu;
        else cp = lead & 0x07u;
        width += glyphAdvance(cp, font);
        i += length;
    }
    return width;
}

}  // namespace

void prepareGc(reef_ui_gc& gc, reef_ui_window* window, mayo::Painter* painter) {
    gc = {};
    gc.painter = painter;
    gc.window = window;
    gc.origin = {1, 0, 0, 1, window ? window->originX : 0, window ? window->originY : 0};
    gc.bounds = {0, 0, window ? window->size.width : 0, window ? window->size.height : 0};
    // Never seed the app's canvas from Mayo's theme: the embedded app supplies
    // its own palette. Opaque black matches Canvas2D's neutral default.
    gc.state.fill = mayo::Color::black();
    gc.state.stroke = mayo::Color::black();
}

void cleanupGc(reef_ui_gc& gc) {
    if (!gc.painter)
        return;
    for (size_t i = gc.saved.size(); i > 0; --i) {
        for (int clip = 0; clip < gc.state.clips; ++clip)
            gc.painter->popClip();
    }
    for (int clip = 0; clip < gc.state.clips; ++clip)
        gc.painter->popClip();
    gc.state.clips = 0;
}

void drawShadow(reef_ui_gc* gc, const mayo::Rect& rect, float radius = 0) {
    if (!gc || !gc->painter || !gc->state.shadow)
        return;
    gc->painter->drawShadow(rect, radius, withAlpha(gc->state.shadowColor, gc->state.alpha), gc->state.shadowBlur,
                            gc->state.shadowOffset);
}

mayo::Font fontFor(const char* family, double size, bool bold, bool italic) {
    static const mayo::FontFamily systemFamily = [] {
        const auto families = mayo::systemFontFamilies(false);
        return families.empty() ? mayo::FontFamily{0} : static_cast<mayo::FontFamily>(mayo::systemFontFamily(families.front()).value_or(0));
    }();
    mayo::FontFamily resolved = systemFamily;
    if (family && *family) {
        const auto it = g_families.find(family);
        if (it != g_families.end()) {
            resolved = it->second;
        } else if (auto found = mayo::systemFontFamily(family)) {
            resolved = *found;
            g_families.emplace(family, resolved);
        } else {
            g_families.emplace(family, resolved);
        }
    }
    const float points = std::clamp(static_cast<float>(size), 1.0f, 512.0f);
    return {points, bold ? mayo::FontWeight::Bold : mayo::FontWeight::Regular, points * 1.25f, resolved, italic};
}

std::vector<char32_t> decodeUtf8(std::string_view text) {
    std::vector<char32_t> out;
    size_t i = 0;
    while (i < text.size()) {
        const unsigned char lead = static_cast<unsigned char>(text[i]);
        size_t length = 1;
        char32_t cp = lead;
        if ((lead & 0xe0) == 0xc0) { length = 2; cp = lead & 0x1fu; }
        else if ((lead & 0xf0) == 0xe0) { length = 3; cp = lead & 0x0fu; }
        else if ((lead & 0xf8) == 0xf0) { length = 4; cp = lead & 0x07u; }
        length = std::min(length, text.size() - i);
        for (size_t j = 1; j < length; ++j)
            cp = (cp << 6) | (static_cast<unsigned char>(text[i + j]) & 0x3fu);
        out.push_back(cp);
        i += length;
    }
    return out;
}

double textWidth(std::string_view text, const mayo::Font& font) {
    double width = 0;
    for (char32_t cp : decodeUtf8(text))
        width += glyphAdvance(cp, font);
    return width;
}

uint32_t argb(const mayo::Color& color) {
    const uint32_t rgba = color.toRGBA8();
    return ((rgba & 0xffu) << 24) | (rgba >> 8);
}

mayo::Rect mappedRect(const reef_ui_gc& gc, double x, double y, double width, double height) {
    const Matrix transform = gc.origin.concat(gc.state.transform);
    const mayo::Point a = transform.apply(x, y);
    const mayo::Point b = transform.apply(x + width, y + height);
    const float left = std::min(a.x, b.x);
    const float top = std::min(a.y, b.y);
    return {left, top, std::max(0.0f, std::abs(b.x - a.x)), std::max(0.0f, std::abs(b.y - a.y))};
}

mayo::Point mappedPoint(const reef_ui_gc& gc, double x, double y) {
    return gc.origin.concat(gc.state.transform).apply(x, y);
}

}  // namespace mayo_host

namespace cutefish::reef {

using namespace mayo_host;

// Graphics -------------------------------------------------------------------

void gcSave(reef_ui_gc* gc) {
    if (!gc)
        return;
    if (tracePanel(gc))
        std::fprintf(stderr, "mayo-host: panel save clips=%d\n", gc->state.clips);
    gc->saved.push_back(gc->state);
}

void gcRestore(reef_ui_gc* gc) {
    if (!gc || gc->saved.empty())
        return;
    const GcState previous = gc->saved.back();
    if (tracePanel(gc))
        std::fprintf(stderr, "mayo-host: panel restore clips=%d->%d\n", gc->state.clips, previous.clips);
    if (gc->painter) {
        for (int i = gc->state.clips; i > previous.clips; --i)
            gc->painter->popClip();
    }
    gc->state = previous;
    gc->saved.pop_back();
}

void gcConcat(reef_ui_gc* gc, const double* matrix) {
    if (!gc || !matrix)
        return;
    if (tracePanel(gc))
        std::fprintf(stderr, "mayo-host: panel concat %.3f,%.3f,%.3f,%.3f,%.3f,%.3f old=%g,%g,%g,%g,%g,%g\n",
                     matrix[0], matrix[1], matrix[2], matrix[3], matrix[4], matrix[5], gc->state.transform.a,
                     gc->state.transform.b, gc->state.transform.c, gc->state.transform.d, gc->state.transform.e,
                     gc->state.transform.f);
    gc->state.transform = gc->state.transform.concat(Matrix::from(matrix));
}

void gcSetTransform(reef_ui_gc* gc, const double* matrix) {
    if (!gc || !matrix)
        return;
    if (tracePanel(gc))
        std::fprintf(stderr, "mayo-host: panel set transform %.3f,%.3f,%.3f,%.3f,%.3f,%.3f\n", matrix[0], matrix[1],
                     matrix[2], matrix[3], matrix[4], matrix[5]);
    gc->state.transform = Matrix::from(matrix);
}

void gcTransform(reef_ui_gc* gc, double* matrix) {
    if (!gc || !matrix)
        return;
    gc->state.transform.store(matrix);
}

double gcDeviceScale(reef_ui_gc* gc) { return gc && gc->window ? gc->window->scale : 1; }

void gcClipToRect(reef_ui_gc* gc, double x, double y, double width, double height) {
    if (!gc || !gc->painter)
        return;
    const mayo::Rect rect = mappedRect(*gc, x, y, width, height);
    if (tracePanel(gc))
        std::fprintf(stderr,
                     "mayo-host: panel clip %.1f,%.1f %.1fx%.1f depth=%d local=%.1f,%.1f %.1fx%.1f tf=%g,%g,%g,%g,%g,%g\n",
                     rect.x, rect.y, rect.width, rect.height, gc->state.clips + 1, x, y, width, height,
                     gc->state.transform.a, gc->state.transform.b, gc->state.transform.c, gc->state.transform.d,
                     gc->state.transform.e, gc->state.transform.f);
    gc->painter->pushClip(rect);
    gc->state.clips++;
}

void gcClipToPath(reef_ui_gc* gc, const reef_ui_path_element* elements, unsigned count, int) {
    if (!gc || !gc->painter || !elements || !count)
        return;
    double left = elements[0].points[0], top = elements[0].points[1];
    double right = left, bottom = top;
    for (unsigned i = 0; i < count; ++i) {
        for (int p = 0; p < 3; ++p) {
            left = std::min(left, elements[i].points[p * 2]);
            top = std::min(top, elements[i].points[p * 2 + 1]);
            right = std::max(right, elements[i].points[p * 2]);
            bottom = std::max(bottom, elements[i].points[p * 2 + 1]);
        }
    }
    gcClipToRect(gc, left, top, right - left, bottom - top);
}

void gcResetClip(reef_ui_gc*) {}

void gcClipBounds(reef_ui_gc* gc, double* rect) {
    if (!gc || !rect)
        return;
    rect[0] = rect[1] = 0;
    rect[2] = gc->bounds.width;
    rect[3] = gc->bounds.height;
}

void gcSetAlpha(reef_ui_gc* gc, double alpha) {
    if (gc)
        gc->state.alpha = alpha;
}

void gcSetComposite(reef_ui_gc*, int) {}
void gcSetAntialias(reef_ui_gc*, int) {}
void gcSetSmoothing(reef_ui_gc*, int) {}

void gcSetFillColor(reef_ui_gc* gc, double red, double green, double blue, double alpha) {
    if (gc)
        gc->state.fill = colorOf(red, green, blue, alpha);
}

void gcSetStrokeColor(reef_ui_gc* gc, double red, double green, double blue, double alpha) {
    if (gc)
        gc->state.stroke = colorOf(red, green, blue, alpha);
}

void gcSetLineWidth(reef_ui_gc* gc, double width) {
    if (gc)
        gc->state.lineWidth = width;
}

void gcSetLineCap(reef_ui_gc* gc, int cap) {
    if (gc)
        gc->state.lineCap = cap;
}

void gcSetLineJoin(reef_ui_gc* gc, int join) {
    if (gc)
        gc->state.lineJoin = join;
}

void gcSetMiterLimit(reef_ui_gc* gc, double limit) {
    if (gc)
        gc->state.miterLimit = limit;
}

void gcSetLineDash(reef_ui_gc* gc, const double* lengths, unsigned count, double offset) {
    if (!gc)
        return;
    gc->state.dashes.clear();
    for (unsigned i = 0; i < count; ++i)
        gc->state.dashes.push_back(lengths[i]);
    gc->state.dashOffset = offset;
}

void gcSetShadow(reef_ui_gc* gc, double dx, double dy, double blur, double red, double green, double blue, double alpha) {
    if (!gc)
        return;
    gc->state.shadow = alpha > 0 && (dx != 0 || dy != 0 || blur > 0);
    gc->state.shadowOffset = {static_cast<float>(dx), static_cast<float>(dy)};
    gc->state.shadowBlur = static_cast<float>(blur);
    gc->state.shadowColor = colorOf(red, green, blue, alpha);
}

namespace {

mayo::Rect contourBounds(const std::vector<std::vector<mayo::Point>>& contours) {
    mayo::Rect bounds{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(), 0, 0};
    float right = std::numeric_limits<float>::lowest();
    float bottom = std::numeric_limits<float>::lowest();
    for (const auto& contour : contours)
        for (const auto& p : contour) {
            bounds.x = std::min(bounds.x, p.x);
            bounds.y = std::min(bounds.y, p.y);
            right = std::max(right, p.x);
            bottom = std::max(bottom, p.y);
        }
    bounds.width = std::max(0.0f, right - bounds.x);
    bounds.height = std::max(0.0f, bottom - bounds.y);
    return bounds;
}

void tracePath(reef_ui_gc* gc, const mayo::Rect& bounds, const mayo::Color& color, const char* kind) {
    if (!tracePanel(gc) || bounds.width <= 0 || bounds.height <= 0)
        return;
    std::fprintf(stderr, "mayo-host: panel %s %.1f,%.1f %.1fx%.1f color=%.2f,%.2f,%.2f,%.2f clips=%d\n", kind,
                 bounds.x, bounds.y, bounds.width, bounds.height, color.r, color.g, color.b, color.a, gc->state.clips);
}

bool near(float a, float b, float tolerance = 1.75f) { return std::abs(a - b) <= tolerance; }

bool sizeNear(const mayo::Rect& rect, float width, float height, float tolerance = 2.5f) {
    return near(rect.width, width, tolerance) && near(rect.height, height, tolerance);
}

bool inside(const mayo::Rect& inner, const mayo::Rect& outer, float tolerance = 2.0f) {
    return inner.x >= outer.x - tolerance && inner.y >= outer.y - tolerance &&
           inner.right() <= outer.right() + tolerance && inner.bottom() <= outer.bottom() + tolerance;
}

bool accentColor(const mayo::Color& color) {
    if (color.a < 0.35f)
        return false;
    const float greatest = std::max({color.r, color.g, color.b});
    const float least = std::min({color.r, color.g, color.b});
    return greatest - least > 0.12f;
}

void addUniqueControl(std::vector<NativeControlObservation>& controls, NativeControlObservation control) {
    for (const auto& existing : controls)
        if (existing.kind == control.kind && near(existing.rect.x, control.rect.x, 2.5f) &&
            near(existing.rect.y, control.rect.y, 2.5f))
            return;
    controls.push_back(control);
}

bool brightControlColor(const mayo::Color& color) {
    return color.a >= 0.45f && std::max({color.r, color.g, color.b}) >= 0.6f;
}

bool neutralTrackColor(const mayo::Color& color) {
    return color.a >= 0.04f && near(color.r, color.g, 0.12f) && near(color.g, color.b, 0.12f);
}

/// Recognise controls from the app's own Canvas2D geometry: 16x16 check boxes,
/// 36x16 switches with a 21x13 knob, and slim slider tracks with a knob. The
/// host then draws a real Mayo control at the same place and state.
std::vector<NativeControlObservation> recognizeNativeControls(const std::vector<PathObservation>& paths) {
    std::vector<NativeControlObservation> controls;
    std::vector<size_t> consumed(paths.size(), 0);

    for (size_t i = 0; i < paths.size(); ++i) {
        const PathObservation& track = paths[i];
        if (!track.fill || !sizeNear(track.rect, 36, 16))
            continue;
        for (size_t j = i + 1; j < paths.size(); ++j) {
            const PathObservation& knob = paths[j];
            if (!knob.fill || !sizeNear(knob.rect, 21, 13) || !inside(knob.rect, track.rect))
                continue;
            if (!brightControlColor(knob.color))
                continue;
            addUniqueControl(controls, {NativeControlKind::Toggle, track.rect, knob.rect.x > track.rect.x + 8.0f});
            consumed[i] = consumed[j] = 1;
            break;
        }
    }

    // A slider is a long, thin track plus a small bright knob. Some themes also
    // paint an accent-coloured filled section; if present it gives us the value
    // and is consumed together with the track.
    for (size_t i = 0; i < paths.size(); ++i) {
        if (consumed[i] || !paths[i].fill || paths[i].rect.width < 40 || paths[i].rect.height < 2 ||
            paths[i].rect.height > 10 || !neutralTrackColor(paths[i].color))
            continue;
        const mayo::Rect& track = paths[i].rect;
        const float middle = track.y + track.height * 0.5f;
        const float right = track.right();

        size_t knobIndex = paths.size();
        float knobCenter = 0;
        for (size_t j = 0; j < paths.size(); ++j) {
            if (consumed[j] || !paths[j].fill || !brightControlColor(paths[j].color))
                continue;
            const mayo::Rect& knob = paths[j].rect;
            if (knob.width < 8 || knob.width > 20 || knob.height < 8 || knob.height > 20)
                continue;
            const float x = knob.x + knob.width * 0.5f;
            const float y = knob.y + knob.height * 0.5f;
            if (std::abs(y - middle) > 5 || x < track.x - 5 || x > right + 5)
                continue;
            knobIndex = j;
            knobCenter = x;
            break;
        }
        if (knobIndex == paths.size())
            continue;

        size_t progressIndex = paths.size();
        for (size_t j = 0; j < paths.size(); ++j) {
            if (consumed[j] || j == knobIndex || !paths[j].fill || paths[j].rect.width < 1)
                continue;
            const mayo::Rect& progress = paths[j].rect;
            if (!near(progress.height, track.height, 3.0f) ||
                std::abs(progress.y + progress.height * 0.5f - middle) > 3 ||
                !near(progress.x, track.x, 4.0f) || progress.right() > right + 4)
                continue;
            if (!accentColor(paths[j].color) && !brightControlColor(paths[j].color))
                continue;
            if (progress.right() > knobCenter + 6)
                continue;
            progressIndex = j;
            break;
        }

        const float value = std::clamp((knobCenter - track.x) / std::max(1.0f, track.width), 0.0f, 1.0f);
        const float top = std::min(track.y, paths[knobIndex].rect.y);
        const float bottom = std::max(track.bottom(), paths[knobIndex].rect.bottom());
        const mayo::Rect interactive{track.x, top - 2, track.width, bottom - top + 4};
        addUniqueControl(controls, {NativeControlKind::Slider, interactive, false, value});
        consumed[i] = consumed[knobIndex] = 1;
        if (progressIndex != paths.size())
            consumed[progressIndex] = 1;
    }

    for (size_t i = 0; i < paths.size(); ++i) {
        if (consumed[i] || !paths[i].fill || !sizeNear(paths[i].rect, 16, 16, 1.0f))
            continue;
        const mayo::Color& color = paths[i].color;
        const bool accent = accentColor(color);
        const bool neutral = near(color.r, 1.0f, 0.12f) && near(color.g, 1.0f, 0.12f) &&
                             near(color.b, 1.0f, 0.12f) && color.a >= 0.06f && color.a <= 0.20f;
        if (!accent && !neutral)
            continue;
        addUniqueControl(controls, {NativeControlKind::Checkbox, paths[i].rect, accent});
    }
    return controls;
}

void recordPath(reef_ui_gc* gc, const mayo::Rect& rect, const mayo::Color& color, bool fill) {
    if (!gc || rect.width <= 0 || rect.height <= 0 || gc->paths.size() >= 1024)
        return;
    gc->paths.push_back({rect, color, fill});
}

bool pathSuppressed(const reef_ui_gc* gc, const mayo::Rect& rect) {
    if (!gc)
        return false;
    for (const auto& owned : gc->nativeRects)
        if (inside(rect, owned, 2.5f))
            return true;
    return false;
}

}  // namespace

void gcFillPath(reef_ui_gc* gc, const reef_ui_path_element* elements, unsigned count, int evenOdd) {
    if (!gc || !gc->painter || !elements || !count)
        return;
    const Matrix transform = gc->origin.concat(gc->state.transform);
    const auto contours = pathContours(elements, count, transform);
    const mayo::Color color = withAlpha(gc->state.fill, gc->state.alpha);
    const mayo::Rect bounds = contourBounds(contours);
    recordPath(gc, bounds, color, true);
    tracePath(gc, bounds, color, "path fill");
    if (pathSuppressed(gc, bounds))
        return;
    fillContours(*gc->painter, contours, color, gc->painter->scale());
    (void)evenOdd;
}

void gcStrokePath(reef_ui_gc* gc, const reef_ui_path_element* elements, unsigned count) {
    if (!gc || !gc->painter || !elements)
        return;
    const Matrix transform = gc->origin.concat(gc->state.transform);
    const auto contours = pathContours(elements, count, transform);
    const mayo::Color color = withAlpha(gc->state.stroke, gc->state.alpha);
    const mayo::Rect bounds = contourBounds(contours);
    recordPath(gc, bounds, color, false);
    tracePath(gc, bounds, color, "path stroke");
    if (pathSuppressed(gc, bounds))
        return;
    strokeContours(*gc->painter, contours, color, std::max(1.0f, static_cast<float>(gc->state.lineWidth)),
                   gc->state.dashes, gc->state.dashOffset);
}

void gcFillRect(reef_ui_gc* gc, double x, double y, double width, double height) {
    if (!gc || !gc->painter || width <= 0 || height <= 0)
        return;
    const mayo::Rect rect = mappedRect(*gc, x, y, width, height);
    const mayo::Color fill = withAlpha(gc->state.fill, gc->state.alpha);
    if (tracePanel(gc))
        std::fprintf(stderr, "mayo-host: panel fill %.1f,%.1f %.1fx%.1f color=%.2f,%.2f,%.2f,%.2f clips=%d\n",
                     rect.x, rect.y, rect.width, rect.height, fill.r, fill.g, fill.b, fill.a, gc->state.clips);
    recordPath(gc, rect, fill, true);
    if (pathSuppressed(gc, rect))
        return;
    drawShadow(gc, rect);
    gc->painter->fillRect(rect, fill);
}

void gcStrokeRect(reef_ui_gc* gc, double x, double y, double width, double height) {
    if (!gc || !gc->painter)
        return;
    const mayo::Rect r = mappedRect(*gc, x, y, width, height);
    const mayo::Color color = withAlpha(gc->state.stroke, gc->state.alpha);
    const float line = std::max(1.0f, static_cast<float>(gc->state.lineWidth));
    gc->painter->drawLine({r.x, r.y}, {r.right(), r.y}, color, line);
    gc->painter->drawLine({r.right(), r.y}, {r.right(), r.bottom()}, color, line);
    gc->painter->drawLine({r.right(), r.bottom()}, {r.x, r.bottom()}, color, line);
    gc->painter->drawLine({r.x, r.bottom()}, {r.x, r.y}, color, line);
}

void gcClearRect(reef_ui_gc* gc, double x, double y, double width, double height) {
    if (!gc || !gc->painter || width <= 0 || height <= 0)
        return;
    // Canvas2D's clearRect is destination-out: the application uses it every
    // frame to discard the previous picture. Leaving it as a no-op accumulated
    // translucent layers and lightened CotEditor's dark palette.
    gc->painter->clearRect(mappedRect(*gc, x, y, width, height));
}

void gcFillLinearGradient(reef_ui_gc* gc, const double* offsets, const double* colors, unsigned count, double x0,
                          double y0, double x1, double y1, int extend) {
    if (!gc || !gc->painter || !colors || !count)
        return;
    const Matrix transform = gc->origin.concat(gc->state.transform);
    const mayo::Point start = transform.apply(x0, y0);
    const mayo::Point end = transform.apply(x1, y1);
    fillGradient(*gc->painter, gc->painter->clipBounds(), gradientStops(offsets, colors, count), start, end,
                 gc->state.alpha, (extend & 1) != 0, (extend & 2) != 0);
}

void gcFillRadialGradient(reef_ui_gc* gc, const double* offsets, const double* colors, unsigned count, double x0,
                          double y0, double r0, double x1, double y1, double r1, int extend) {
    if (!gc || !gc->painter || !colors || !count)
        return;
    const auto stops = gradientStops(offsets, colors, count);
    const Matrix transform = gc->origin.concat(gc->state.transform);
    const mayo::Point start = transform.apply(x0, y0);
    const mayo::Point end = transform.apply(x1, y1);
    const double scale = std::sqrt(std::abs(transform.a * transform.d - transform.b * transform.c));
    const float sr = static_cast<float>(std::abs(r0) * scale);
    const float er = static_cast<float>(std::abs(r1) * scale);
    constexpr int rings = 48;
    for (int i = rings; i >= 0; --i) {
        const double t = static_cast<double>(i) / rings;
        const float radius = sr + (er - sr) * static_cast<float>(t);
        if (radius <= 0)
            continue;
        const mayo::Point center = {start.x + (end.x - start.x) * static_cast<float>(t),
                                    start.y + (end.y - start.y) * static_cast<float>(t)};
        gc->painter->fillCircle(center, radius, withAlpha(sampleGradient(stops, t), gc->state.alpha));
    }
    (void)extend;
}

void gcDrawPixels(reef_ui_gc* gc, const void* pixels, int width, int height, size_t stride, int format, double x, double y,
                  double drawnWidth, double drawnHeight, int) {
    if (!gc || !gc->painter)
        return;
    if (mayo_host::debugEnabled()) {
        std::fprintf(stderr,
                     "mayo-host: draw pixels %dx%d format=%d at %.1f,%.1f %.1fx%.1f alpha=%.2f fill=%.2f,%.2f,%.2f,%.2f\n",
                     width, height, format, x, y, drawnWidth, drawnHeight, gc->state.alpha, gc->state.fill.r,
                     gc->state.fill.g, gc->state.fill.b, gc->state.fill.a);
    }
    // Format 1 is premultiplied RGBA; every other format is premultiplied ARGB32
    // (B, G, R, A in memory on little endian). Mayonnaise wants straight RGBA.
    const std::vector<uint8_t> rgba = format == 1 ? rgbaPremultipliedToRgba(pixels, width, height, stride)
                                                  : argbToRgba(pixels, width, height, stride, false);
    auto data = mayo::ImageData::fromPixels(width, height, rgba);
    if (data)
        gc->painter->drawImage(mappedRect(*gc, x, y, drawnWidth, drawnHeight), *data, {}, gc->state.alpha);
}

reef_ui_image* imageCreate(const void* pixels, int width, int height, size_t stride) {
    if (mayo_host::debugEnabled())
        std::fprintf(stderr, "mayo-host: image create %dx%d stride=%zu\n", width, height, stride);
    auto* image = new reef_ui_image;
    image->data = mayo::ImageData::fromPixels(width, height, argbToRgba(pixels, width, height, stride, false));
    return image;
}

void imageDestroy(reef_ui_image* image) { delete image; }

int gcDrawImage(reef_ui_gc* gc, reef_ui_image* image, double x, double y, double width, double height, int) {
    if (!gc || !gc->painter || !image || !image->data)
        return 0;
    if (mayo_host::debugEnabled())
        std::fprintf(stderr,
                     "mayo-host: draw image %.1fx%.1f at %.1f,%.1f alpha=%.2f fill=%.2f,%.2f,%.2f,%.2f\n",
                     width, height, x, y, gc->state.alpha, gc->state.fill.r, gc->state.fill.g,
                     gc->state.fill.b, gc->state.fill.a);
    gc->painter->drawImage(mappedRect(*gc, x, y, width, height), *image->data, {}, gc->state.alpha);
    return 1;
}

void gcBeginGroup(reef_ui_gc*) {}

void gcEndGroup(reef_ui_gc*) {}

void gcDrawText(reef_ui_gc* gc, reef_ui_text* text, double x, double y) {
    if (!gc || !gc->painter || !text || text->text.empty())
        return;
    // Reef gives the text-layout origin, not the baseline. Canvas2D::drawText
    // maps that origin into device space and then adds the ascent there, so a
    // flipped transform keeps the text upright. Mirror that here; transforming
    // the ascent with the flipped matrix put print labels above their clips.
    const Matrix transform = gc->origin.concat(gc->state.transform);
    const mayo::Point origin = transform.apply(x, y);
    const mayo::Point baseline{origin.x, origin.y + static_cast<float>(text->ascent)};
    if (mayo_host::debugEnabled() && gc->window && gc->window->size.width <= 700 && gc->window->size.height >= 300) {
        const mayo::Color color = withAlpha(text->color, gc->state.alpha);
        std::fprintf(stderr,
                     "mayo-host: panel text '%s' at %.1f,%.1f ascent=%.1f mapped %.1f,%.1f size=%.1f "
                     "color=%.2f,%.2f,%.2f,%.2f\n",
                     text->text.c_str(), x, y, text->ascent, baseline.x, baseline.y, text->font.size, color.r, color.g,
                     color.b, color.a);
        std::fprintf(stderr, "mayo-host: panel text transform=%g,%g,%g,%g,%g,%g\n", gc->state.transform.a,
                     gc->state.transform.b, gc->state.transform.c, gc->state.transform.d, gc->state.transform.e,
                     gc->state.transform.f);
    }
    gc->painter->drawText(text->text, baseline, text->font, withAlpha(text->color, gc->state.alpha));
}

reef_ui_gc* gcCreateForPixels(void* pixels, int width, int height, size_t stride, int format) {
    if (mayo_host::debugEnabled())
        std::fprintf(stderr, "mayo-host: gc for pixels %dx%d stride=%zu format=%d\n", width, height, stride, format);
    auto* gc = new reef_ui_gc;
    gc->pixels = pixels;
    gc->width = width;
    gc->height = height;
    gc->stride = stride;
    gc->format = format;
    gc->bounds = {0, 0, static_cast<float>(width), static_cast<float>(height)};
    return gc;
}

void gcDestroy(reef_ui_gc* gc) { delete gc; }

// Text -----------------------------------------------------------------------

reef_ui_text* textCreate(const char* text, const char* family, double size, int bold, int italic, double, double red,
                         double green, double blue, double alpha, int) {
    auto* result = new reef_ui_text;
    result->text = text ? text : "";
    result->family = family ? family : "";
    result->size = size;
    result->bold = bold != 0;
    result->italic = italic != 0;
    result->font = fontFor(result->family.c_str(), size, result->bold, result->italic);
    result->color = colorOf(red, green, blue, alpha);
    const auto metrics = fontMetrics(result->font);
    result->ascent = metrics.ascender;
    result->descent = metrics.descender;
    result->width = textWidth(result->text, result->font);
    return result;
}

void textDestroy(reef_ui_text* text) { delete text; }

void textMetrics(reef_ui_text* text, double* width, double* ascent, double* descent) {
    if (!text)
        return;
    if (width) *width = text->width;
    if (ascent) *ascent = text->ascent;
    if (descent) *descent = text->descent;
}

double textOffsetToX(reef_ui_text* text, size_t offset) {
    if (!text)
        return 0;
    size_t i = 0;
    double x = 0;
    for (char32_t cp : decodeUtf8(text->text)) {
        if (i >= offset)
            break;
        x += glyphAdvance(cp, text->font);
        i += cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    }
    return x;
}

size_t textXToOffset(reef_ui_text* text, double x) {
    if (!text)
        return 0;
    size_t consumed = 0;
    double width = 0;
    for (char32_t cp : decodeUtf8(text->text)) {
        const double advance = glyphAdvance(cp, text->font);
        if (width + advance > x)
            break;
        width += advance;
        consumed += cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    }
    return consumed;
}

void textFontMetrics(const char* family, double size, int bold, int italic, double, double* ascent, double* descent,
                     double* leading) {
    const auto metrics = fontMetrics(fontFor(family, size, bold, italic));
    if (ascent) *ascent = metrics.ascender;
    if (descent) *descent = metrics.descender;
    if (leading) *leading = metrics.lineGap;
}

int textFontFamilies(char* buffer, int size) {
    std::string list;
    for (const auto& family : mayo::systemFontFamilies(false)) {
        if (!list.empty()) list += '\n';
        list += family;
    }
    if (!buffer || size <= 0)
        return static_cast<int>(list.size());
    const size_t copied = std::min(list.size(), static_cast<size_t>(size - 1));
    std::memcpy(buffer, list.data(), copied);
    buffer[copied] = 0;
    return static_cast<int>(copied);
}

// Paragraphs -----------------------------------------------------------------

reef_ui_paragraph* paragraphCreate(const char* text, const reef_ui_text_run* runs, unsigned count,
                                   const reef_ui_paragraph_style* style) {
    auto* paragraph = new reef_ui_paragraph;
    paragraph->text = text ? text : "";
    for (unsigned i = 0; i < count; ++i)
        paragraph->runs.push_back(runs[i]);
    if (style)
        paragraph->style = *style;

    const double maxWidth = paragraph->style.width > 0 ? paragraph->style.width : 1e9;
    const double indent = paragraph->style.firstLineIndent;
    size_t lineStart = 0;
    double y = 0;
    while (lineStart <= paragraph->text.size()) {
        const size_t newline = paragraph->text.find('\n', lineStart);
        const size_t hardEnd = newline == std::string::npos ? paragraph->text.size() : newline;
        size_t lineEnd = hardEnd;
        double width = 0;
        size_t i = lineStart;
        while (i < hardEnd) {
            const reef_ui_text_run* run = runAt(*paragraph, i);
            const mayo::Font font = fontFor(run ? run->family : nullptr, run ? run->size : 13, run && run->bold,
                                            run && run->italic);
            unsigned char lead = static_cast<unsigned char>(paragraph->text[i]);
            size_t length = 1;
            if ((lead & 0xe0) == 0xc0 && i + 1 < hardEnd) length = 2;
            else if ((lead & 0xf0) == 0xe0 && i + 2 < hardEnd) length = 3;
            else if ((lead & 0xf8) == 0xf0 && i + 3 < hardEnd) length = 4;
            char32_t cp = 0;
            for (size_t j = 0; j < length; ++j)
                cp = (cp << 6) | (static_cast<unsigned char>(paragraph->text[i + j]) & 0x3fu);
            if (length == 1) cp = lead;
            else if (length == 2) cp = lead & 0x1fu;
            else if (length == 3) cp = lead & 0x0fu;
            else cp = lead & 0x07u;
            const double advance = glyphAdvance(cp, font);
            if (paragraph->style.wraps && width + advance > maxWidth && i > lineStart) {
                lineEnd = i;
                break;
            }
            width += advance;
            i += length;
        }
        const reef_ui_text_run* first = runAt(*paragraph, lineStart);
        const mayo::Font font = fontFor(first ? first->family : nullptr, first ? first->size : 13, first && first->bold,
                                        first && first->italic);
        const auto metrics = fontMetrics(font);
        const double height = paragraph->style.minimumLineHeight > 0 ? paragraph->style.minimumLineHeight
                                                                     : font.lineHeight;
        reef_ui_paragraph_line line{};
        line.start = lineStart;
        line.length = lineEnd - lineStart;
        line.x = indent;
        line.y = y;
        line.height = height;
        line.baseline = metrics.ascender;
        line.width = width;
        paragraph->lines.push_back(line);
        y += height;
        if (newline == std::string::npos)
            break;
        lineStart = newline + 1;
    }
    return paragraph;
}

void paragraphDestroy(reef_ui_paragraph* paragraph) { delete paragraph; }

unsigned paragraphLineCount(reef_ui_paragraph* paragraph) { return paragraph ? unsigned(paragraph->lines.size()) : 0; }

void paragraphLine(reef_ui_paragraph* paragraph, unsigned index, reef_ui_paragraph_line* line) {
    if (!line)
        return;
    *line = {};
    if (paragraph && index < paragraph->lines.size())
        *line = paragraph->lines[index];
}

double paragraphOffsetToX(reef_ui_paragraph* paragraph, unsigned index, size_t offset) {
    if (!paragraph || index >= paragraph->lines.size())
        return 0;
    const auto& line = paragraph->lines[index];
    const size_t end = line.start + std::min(line.length, paragraph->text.size() - line.start);
    const size_t clamped = std::clamp(offset, line.start, end);
    return line.x + widthBetween(*paragraph, line.start, clamped);
}

size_t paragraphXToOffset(reef_ui_paragraph* paragraph, unsigned index, double x) {
    if (!paragraph || index >= paragraph->lines.size())
        return 0;
    const auto& line = paragraph->lines[index];
    const size_t end = line.start + std::min(line.length, paragraph->text.size() - line.start);
    double width = line.x;
    size_t i = line.start;
    while (i < end) {
        const reef_ui_text_run* run = runAt(*paragraph, i);
        const mayo::Font font = fontFor(run ? run->family : nullptr, run ? run->size : 13, run && run->bold,
                                        run && run->italic);
        unsigned char lead = static_cast<unsigned char>(paragraph->text[i]);
        size_t length = 1;
        if ((lead & 0xe0) == 0xc0 && i + 1 < end) length = 2;
        else if ((lead & 0xf0) == 0xe0 && i + 2 < end) length = 3;
        else if ((lead & 0xf8) == 0xf0 && i + 3 < end) length = 4;
        char32_t cp = 0;
        for (size_t j = 0; j < length; ++j)
            cp = (cp << 6) | (static_cast<unsigned char>(paragraph->text[i + j]) & 0x3fu);
        if (length == 1) cp = lead;
        else if (length == 2) cp = lead & 0x1fu;
        else if (length == 3) cp = lead & 0x0fu;
        else cp = lead & 0x07u;
        const double advance = glyphAdvance(cp, font);
        if (width + advance > x)
            break;
        width += advance;
        i += length;
    }
    return i;
}

void gcDrawParagraph(reef_ui_gc* gc, reef_ui_paragraph* paragraph, double x, double y) {
    if (!gc || !gc->painter || !paragraph)
        return;
    for (const auto& line : paragraph->lines) {
        size_t i = line.start;
        const size_t end = std::min(paragraph->text.size(), line.start + line.length);
        while (i < end) {
            const reef_ui_text_run* run = runAt(*paragraph, i);
            size_t segmentEnd = end;
            for (size_t j = i + 1; j < end; ++j) {
                if (runAt(*paragraph, j) != run) {
                    segmentEnd = j;
                    break;
                }
            }
            const mayo::Font font = fontFor(run ? run->family : nullptr, run ? run->size : 13, run && run->bold,
                                            run && run->italic);
            const mayo::Color color = run ? colorOf(run->red, run->green, run->blue, run->alpha) : gc->state.fill;
            const std::string segment = paragraph->text.substr(i, segmentEnd - i);
            const double segmentX = x + line.x + widthBetween(*paragraph, line.start, i);
            const mayo::Point baseline = mappedPoint(*gc, segmentX, y + line.y + line.baseline);
            const mayo::Color drawn = withAlpha(color, gc->state.alpha);
            if (mayo_host::debugEnabled() && gc->window && gc->window->size.width <= 700 &&
                gc->window->size.height >= 300) {
                std::fprintf(stderr,
                             "mayo-host: panel paragraph '%s' at %.1f,%.1f mapped %.1f,%.1f size=%.1f "
                             "color=%.2f,%.2f,%.2f,%.2f\n",
                             segment.c_str(), segmentX, y + line.y + line.baseline, baseline.x, baseline.y, font.size,
                             drawn.r, drawn.g, drawn.b, drawn.a);
            }
            gc->painter->drawText(segment, baseline, font, drawn);
            if (run && run->underline) {
                const mayo::Point left = mappedPoint(*gc, segmentX, y + line.y + line.baseline + 2);
                const mayo::Point right = mappedPoint(*gc, segmentX + textWidth(segment, font),
                                                      y + line.y + line.baseline + 2);
                gc->painter->drawLine(left, right, withAlpha(color, gc->state.alpha), 1);
            }
            i = segmentEnd;
        }
    }
}

// Faces and glyphs ------------------------------------------------------------

reef_ui_face* faceMatch(const reef_ui_face_query* query, int* exact) {
    if (exact) *exact = 0;
    auto* face = new reef_ui_face;
    face->family = query && query->family ? query->family : "monospace";
    face->size = 12;
    if (const auto found = mayo::systemFontFamily(face->family)) {
        face->fontFamily = *found;
        if (exact) *exact = 1;
    }
    return face;
}

int faceList(const reef_ui_face_query*, char* buffer, int size) {
    std::string list;
    for (const auto& family : mayo::systemFontFamilies(false)) {
        if (!list.empty()) list += '\n';
        list += family;
    }
    if (!buffer || size <= 0)
        return static_cast<int>(list.size());
    const size_t copied = std::min(list.size(), static_cast<size_t>(size - 1));
    std::memcpy(buffer, list.data(), copied);
    buffer[copied] = 0;
    return static_cast<int>(copied);
}

reef_ui_face* faceFromFile(const char*, int) {
    auto* face = new reef_ui_face;
    face->family = "monospace";
    return face;
}

reef_ui_face* faceFromData(const void*, size_t, int) { return faceFromFile(nullptr, 0); }

void faceRetain(reef_ui_face* face) {
    if (face)
        ++face->references;
}

void faceRelease(reef_ui_face* face) {
    if (face && --face->references == 0)
        delete face;
}

void faceMetrics(reef_ui_face* face, reef_ui_face_metrics* metrics) {
    if (!face || !metrics)
        return;
    *metrics = {};
    const auto line = fontMetrics(fontFor(face->family.c_str(), 1000, false, false));
    metrics->unitsPerEm = 1000;
    metrics->ascent = line.ascender / 1000.0;
    metrics->descent = line.descender / 1000.0;
    metrics->leading = line.lineGap / 1000.0;
    metrics->capHeight = line.capHeight / 1000.0;
    metrics->xHeight = line.capHeight / 1400.0;
    metrics->glyphCount = 0x110000;
    metrics->flags = 0x10;
}

int faceName(reef_ui_face* face, int, char* buffer, int size) {
    if (!face || !buffer || size <= 0)
        return 0;
    const size_t copied = std::min(face->family.size(), static_cast<size_t>(size - 1));
    std::memcpy(buffer, face->family.data(), copied);
    buffer[copied] = 0;
    return static_cast<int>(copied);
}

void faceGlyphs(reef_ui_face*, const uint32_t* characters, uint32_t count, uint32_t* glyphs) {
    if (characters && glyphs)
        std::copy(characters, characters + count, glyphs);
}

void faceAdvances(reef_ui_face* face, const uint32_t* glyphs, uint32_t count, int, double* advances) {
    if (!face || !glyphs || !advances)
        return;
    const mayo::Font font = fontFor(face->family.c_str(), face->size, false, false);
    for (uint32_t i = 0; i < count; ++i)
        advances[i] = glyphAdvance(static_cast<char32_t>(glyphs[i]), font);
}

void faceBounds(reef_ui_face* face, const uint32_t* glyphs, uint32_t count, double* bounds) {
    if (!bounds)
        return;
    const mayo::Font font = fontFor(face ? face->family.c_str() : nullptr, face ? face->size : 12, false, false);
    const auto metrics = fontMetrics(font);
    for (uint32_t i = 0; i < count; ++i) {
        const double width = glyphAdvance(static_cast<char32_t>(glyphs[i]), font);
        bounds[i * 4] = 0;
        bounds[i * 4 + 1] = -metrics.descender;
        bounds[i * 4 + 2] = width;
        bounds[i * 4 + 3] = metrics.ascender;
    }
}

uint32_t faceOutline(reef_ui_face*, uint32_t, reef_ui_path_element*, uint32_t) { return 0; }

int faceGlyphName(reef_ui_face*, uint32_t glyph, char* buffer, int size) {
    if (!buffer || size <= 0)
        return 0;
    const int length = std::snprintf(buffer, static_cast<size_t>(size), "glyph%u", glyph);
    return std::max(0, length);
}

uint32_t faceGlyphNamed(reef_ui_face*, const char* name) { return name ? static_cast<uint32_t>(std::strtoul(name, nullptr, 10)) : 0; }

size_t faceTable(reef_ui_face*, uint32_t, void*, size_t) { return 0; }
uint32_t faceTables(reef_ui_face*, uint32_t*, uint32_t) { return 0; }
uint32_t faceCharacterRanges(reef_ui_face*, uint32_t*, uint32_t) { return 0; }
int faceLanguages(reef_ui_face*, char* buffer, int size) {
    if (buffer && size > 0) {
        buffer[0] = 0;
        return 0;
    }
    return 0;
}

reef_ui_face* faceFallback(reef_ui_face* face, uint32_t, const char*) {
    if (face) { faceRetain(face); return face; }
    return faceMatch(nullptr, nullptr);
}

uint32_t faceShape(reef_ui_face* face, const uint16_t* text, uint32_t length, uint32_t start, uint32_t count,
                   double size, int, uint32_t, const char*, const reef_ui_feature*, uint32_t, reef_ui_glyph* glyphs,
                   uint32_t capacity) {
    if (!face || !text || !glyphs || start >= length || !count || !capacity)
        return 0;
    const uint32_t available = std::min({count, capacity, length - start});
    const mayo::Font font = fontFor(face->family.c_str(), size, false, false);
    uint32_t written = 0;
    for (uint32_t i = start; i < length && written < available;) {
        const uint32_t cluster = i;
        char32_t cp = text[i++];
        // The ABI hands UTF-16 code units; Mayonnaise consumes Unicode scalars.
        if (cp >= 0xd800 && cp <= 0xdbff && i < length) {
            const uint32_t low = text[i];
            if (low >= 0xdc00 && low <= 0xdfff) {
                cp = 0x10000 + ((cp - 0xd800) << 10) + (low - 0xdc00);
                ++i;
            }
        }
        if (cp >= 0xd800 && cp <= 0xdfff)
            cp = 0xfffd;
        glyphs[written].glyph = static_cast<uint32_t>(cp);
        glyphs[written].cluster = cluster;
        glyphs[written].xAdvance = glyphAdvance(cp, font);
        glyphs[written].yAdvance = 0;
        glyphs[written].xOffset = glyphs[written].yOffset = 0;
        ++written;
    }
    return written;
}

uint32_t faceAxes(reef_ui_face*, reef_ui_face_axis*, uint32_t) { return 0; }
uint32_t faceCoordinates(reef_ui_face*, uint32_t*, double*, uint32_t) { return 0; }

reef_ui_face* faceWithVariations(reef_ui_face* face, const uint32_t*, const double*, uint32_t) {
    if (face) { faceRetain(face); return face; }
    return nullptr;
}

int fontRegister(const char*) { return 1; }
int fontUnregister(const char*) { return 1; }

const char* hostSystemFixedFontFamily() {
    auto& family = state().fixedFamily;
    const auto families = mayo::systemFontFamilies(true);
    family = families.empty() ? "monospace" : families.front();
    return family.c_str();
}

void gcDrawGlyphs(reef_ui_gc* gc, reef_ui_face* face, const double* matrix, const uint32_t* glyphs,
                  const double* positions, uint32_t count, int) {
    if (!gc || !gc->painter || !face || !glyphs || !positions || !count)
        return;
    if (mayo_host::debugEnabled())
        std::fprintf(stderr, "mayo-host: draw glyphs count=%u face=%s size=%.1f first=%u\n", count,
                     face->family.c_str(), face->size, glyphs[0]);
    const float size = matrix && std::abs(matrix[3]) > 0.001 ? static_cast<float>(std::abs(matrix[3]))
                                                              : static_cast<float>(face->size);
    const mayo::Font font = fontFor(face->family.c_str(), size, false, false);
    const mayo::Color color = withAlpha(gc->state.fill, gc->state.alpha);
    for (uint32_t i = 0; i < count; ++i) {
        char32_t cp = static_cast<char32_t>(glyphs[i]);
        char encoded[4] = {};
        size_t length = 0;
        if (cp < 0x80) { encoded[0] = char(cp); length = 1; }
        else if (cp < 0x800) { encoded[0] = char(0xc0 | (cp >> 6)); encoded[1] = char(0x80 | (cp & 0x3f)); length = 2; }
        else if (cp < 0x10000) {
            encoded[0] = char(0xe0 | (cp >> 12));
            encoded[1] = char(0x80 | ((cp >> 6) & 0x3f));
            encoded[2] = char(0x80 | (cp & 0x3f));
            length = 3;
        } else {
            encoded[0] = char(0xf0 | (cp >> 18));
            encoded[1] = char(0x80 | ((cp >> 12) & 0x3f));
            encoded[2] = char(0x80 | ((cp >> 6) & 0x3f));
            encoded[3] = char(0x80 | (cp & 0x3f));
            length = 4;
        }
        const double gx = positions[i * 2];
        const double gy = positions[i * 2 + 1];
        const double tx = matrix ? matrix[0] * gx + matrix[2] * gy + matrix[4] : gx;
        const double ty = matrix ? matrix[1] * gx + matrix[3] * gy + matrix[5] : gy;
        const mayo::Point baseline = mappedPoint(*gc, tx, ty);
        gc->painter->drawText(std::string_view(encoded, length), baseline, font, color);
    }
}

void gcFillColor(reef_ui_gc* gc, double* color) {
    if (!gc || !color)
        return;
    color[0] = gc->state.fill.r;
    color[1] = gc->state.fill.g;
    color[2] = gc->state.fill.b;
    color[3] = gc->state.fill.a;
}

// Images, clipboard and menus -------------------------------------------------

void* pixelsDecode(const char* path, const void* bytes, size_t size, int* width, int* height) {
    mayo::render::DecodedImage image;
    const bool decoded = path && *path ? mayo::render::loadImageFile(path, image)
                                       : mayo::render::decodeImage(std::span<const std::uint8_t>(
                                             static_cast<const std::uint8_t*>(bytes), size), image);
    if (!decoded) {
        if (width) *width = 0;
        if (height) *height = 0;
        return nullptr;
    }
    if (width) *width = image.width;
    if (height) *height = image.height;
    std::vector<uint8_t> argb = rgbaToArgb(image.pixels);
    void* result = std::malloc(argb.size());
    if (result)
        std::memcpy(result, argb.data(), argb.size());
    return result;
}

void pixelsFree(void* pixels) { std::free(pixels); }

void* pixelsEncodePng(const void* pixels, int width, int height, size_t stride, size_t* size) {
    if (!size)
        return nullptr;
    *size = 0;
    const std::vector<uint8_t> rgba = argbToRgba(pixels, width, height, stride, false);
    // writePng writes to a file; reuse a project-relative artifacts path for
    // the memory result. The run script creates this directory.
    const char* directory = std::getenv("REEF_ARTIFACTS_DIR");
    const std::string path = std::string(directory ? directory : "artifacts") + "/reef-mayo-encode-" +
                             std::to_string(reinterpret_cast<uintptr_t>(pixels)) + ".png";
    if (!mayo::render::writePng(path, width, height, rgba))
        return nullptr;
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
        return nullptr;
    std::fseek(file, 0, SEEK_END);
    const long length = std::ftell(file);
    std::fseek(file, 0, SEEK_SET);
    void* result = std::malloc(static_cast<size_t>(length));
    if (result && std::fread(result, 1, static_cast<size_t>(length), file) != static_cast<size_t>(length)) {
        std::free(result);
        result = nullptr;
    }
    std::fclose(file);
    std::remove(path.c_str());
    if (result)
        *size = static_cast<size_t>(length);
    return result;
}

void hostClipboardSetText(const char* text) {
    mayo::platform::Platform::setClipboardText(text ? text : "");
    state().clipboardText = text ? text : "";
    ++state().clipboardGeneration;
}

void hostClipboardRequestText(void (*callback)(void* context, const char* text), void* context) {
    if (!callback)
        return;
    const std::string text = mayo::platform::Platform::clipboardText();
    callback(context, text.c_str());
}

int hostClipboardSetData(const reef_ui_mime_data* items, unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
        if (!items[i].type || !items[i].bytes)
            continue;
        const std::string type(items[i].type);
        if (type == "text/plain" || type == "UTF8_STRING" || type == "STRING" || type == "text/plain;charset=utf-8") {
            hostClipboardSetText(static_cast<const char*>(items[i].bytes));
            return 1;
        }
    }
    return 0;
}

long hostClipboardChanges() { return static_cast<long>(state().clipboardGeneration); }

int hostClipboardTypes(char* buffer, int size) {
    const char* types = "text/plain\n";
    if (!buffer || size <= 0)
        return static_cast<int>(std::strlen(types));
    const size_t copied = std::min(std::strlen(types), static_cast<size_t>(size - 1));
    std::memcpy(buffer, types, copied);
    buffer[copied] = 0;
    return static_cast<int>(copied);
}

int hostClipboardOwnsData() { return 0; }

void hostClipboardRequestData(const char*, void (*callback)(void* context, const void* bytes, size_t size, int found),
                              void* context) {
    if (!callback)
        return;
    const std::string text = mayo::platform::Platform::clipboardText();
    callback(context, text.data(), text.size(), 1);
}

reef_ui_menu* hostMenuCreate() {
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: hostMenuCreate\n");
    return new reef_ui_menu;
}

void hostMenuDestroy(reef_ui_menu* menu) {
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: hostMenuDestroy %p\n", static_cast<void*>(menu));
    if (menu && mayo_host::state().mainMenu == menu)
        mayo_host::state().mainMenu = nullptr;
    delete menu;
}

void hostMenuSetItems(reef_ui_menu* menu, const reef_ui_menu_item* items, unsigned count) {
    if (debugEnabled()) {
        std::fprintf(stderr, "mayo-host: hostMenuSetItems %p count=%u\n", static_cast<void*>(menu), count);
        for (unsigned i = 0; i < count; ++i) {
            const reef_ui_menu_item& item = items[i];
            if (item.depth != 0)
                continue;
            std::fprintf(stderr, "  root[%u] flags=%u title=%s\n", i, item.flags, item.title ? item.title : "");
        }
    }
    if (std::getenv("MAYO_HOST_MENU_DUMP")) {
        for (unsigned i = 0; i < count; ++i) {
            const reef_ui_menu_item& item = items[i];
            if (item.depth > 3)
                continue;
            std::fprintf(stderr, "  menu[%u] depth=%d flags=%u key=%s title=%s\n", i, item.depth, item.flags,
                         item.key ? item.key : "", item.title ? item.title : "");
        }
    }
    if (!menu)
        return;
    menu->items.clear();
    menu->entries.clear();
    for (unsigned i = 0; i < count; ++i) {
        const reef_ui_menu_item& item = items[i];
        menu->items.push_back(item);
        mayo_host::MenuEntry entry;
        entry.title = item.title ? item.title : "";
        entry.item = item.item;
        entry.depth = item.depth;
        entry.flags = item.flags;
        entry.key = item.key ? item.key : "";
        entry.modifiers = item.modifiers;
        entry.source = i;
        menu->entries.push_back(std::move(entry));
    }
    ++menu->revision;
    if (menu == mayo_host::state().mainMenu) {
        auto& bars = mayo_host::state().menuBars;
        for (size_t i = 0; i < bars.size();) {
            if (auto bar = bars[i].lock()) {
                bar->setEntries(menu->entries);
                ++i;
            } else {
                bars[i] = std::move(bars.back());
                bars.pop_back();
            }
        }
    }
}

void hostMenuSetMain(reef_ui_menu* menu) {
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: hostMenuSetMain %p\n", static_cast<void*>(menu));
    if (menu) {
        menu->main = true;
        mayo_host::state().mainMenu = menu;
        for (auto& weak : mayo_host::state().menuBars)
            if (auto bar = weak.lock())
                bar->setEntries(menu->entries);
    }
}
void hostMenuSetDock(reef_ui_menu* menu) {
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: hostMenuSetDock %p\n", static_cast<void*>(menu));
    if (menu)
        menu->dock = true;
}

}  // namespace cutefish::reef

namespace mayo_host {

std::vector<NativeControlObservation> nativeControlsFromPaths(const std::vector<PathObservation>& paths) {
    return cutefish::reef::recognizeNativeControls(paths);
}

}  // namespace mayo_host
