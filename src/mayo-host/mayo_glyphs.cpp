// SPDX-License-Identifier: GPL-3.0-only
// CPU raster of Mayonnaise's built-in Icon shapes. The host ABI asks for raw
// pixels, while Painter::drawIcon needs a live renderer, so the same 20x20
// design grid is sampled here into premultiplied ARGB32. Every shape below is
// one of mayo::Icon's vector glyphs; no desktop font or fake glyph is used.

#include "mayo_glyphs.hpp"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mayo_host {
namespace {

struct PointF {
    float x;
    float y;
};

struct RectF {
    float x;
    float y;
    float width;
    float height;
};

float distanceToSegment(PointF p, PointF a, PointF b) {
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float lengthSq = dx * dx + dy * dy;
    float t = lengthSq > 0 ? ((p.x - a.x) * dx + (p.y - a.y) * dy) / lengthSq : 0;
    t = std::clamp(t, 0.0f, 1.0f);
    return std::hypot(p.x - (a.x + t * dx), p.y - (a.y + t * dy));
}

bool insidePolygon(PointF p, const std::vector<PointF>& points) {
    bool inside = false;
    for (size_t i = 0, j = points.size() - 1; i < points.size(); j = i++) {
        const PointF& a = points[i];
        const PointF& b = points[j];
        if ((a.y > p.y) != (b.y > p.y) &&
            p.x < (b.x - a.x) * (p.y - a.y) / (b.y - a.y) + a.x)
            inside = !inside;
    }
    return inside;
}

class Raster {
public:
    Raster(int width, int height, uint32_t tint)
        : m_width(width), m_height(height), m_tint(tint), m_pixels(static_cast<size_t>(width * height), 0) {}

    template <class Inside>
    void paint(Inside inside) {
        for (int y = 0; y < m_height; ++y) {
            for (int x = 0; x < m_width; ++x) {
                int hits = 0;
                for (int sy = 0; sy < 4; ++sy) {
                    for (int sx = 0; sx < 4; ++sx) {
                        const PointF p{static_cast<float>(x) + (sx + 0.5f) / 4.0f,
                                       static_cast<float>(y) + (sy + 0.5f) / 4.0f};
                        if (inside(p))
                            ++hits;
                    }
                }
                if (hits > 0)
                    blend(x, y, static_cast<float>(hits) / 16.0f);
            }
        }
    }

    void* take(int* width, int* height) {
        void* result = std::malloc(m_pixels.size() * sizeof(uint32_t));
        if (!result)
            return nullptr;
        std::memcpy(result, m_pixels.data(), m_pixels.size() * sizeof(uint32_t));
        *width = m_width;
        *height = m_height;
        return result;
    }

private:
    void blend(int x, int y, float coverage) {
        uint32_t& pixel = m_pixels[static_cast<size_t>(y) * m_width + x];
        const uint32_t added = static_cast<uint32_t>(std::lround(coverage * 255.0f));
        const uint32_t previous = pixel >> 24;
        const uint32_t alpha = std::max(previous, added);
        // The host contracts for premultiplied ARGB in memory (B, G, R, A).
        const auto premultiply = [alpha](uint32_t channel) { return channel * alpha / 255u; };
        pixel = alpha << 24 | premultiply((m_tint >> 16) & 0xffu) << 16 |
                premultiply((m_tint >> 8) & 0xffu) << 8 | premultiply(m_tint & 0xffu);
    }

    int m_width;
    int m_height;
    uint32_t m_tint;
    std::vector<uint32_t> m_pixels;
};

class Pen {
public:
    Pen(Raster& raster, RectF rect) : m_raster(raster) {
        const float side = std::min(rect.width, rect.height);
        m_unit = side / 20.0f;
        m_origin = {rect.x + rect.width * 0.5f - side * 0.5f, rect.y + rect.height * 0.5f - side * 0.5f};
    }

    PointF at(float x, float y) const { return {m_origin.x + x * m_unit, m_origin.y + y * m_unit}; }

    void line(float x1, float y1, float x2, float y2, float width = 1.7f) {
        const PointF a = at(x1, y1);
        const PointF b = at(x2, y2);
        const float radius = std::max(0.5f, width * m_unit * 0.5f);
        m_raster.paint([a, b, radius](PointF p) { return distanceToSegment(p, a, b) <= radius; });
    }

    void poly(std::vector<PointF> points, bool closed, bool fill = false, float width = 1.7f) {
        std::vector<PointF> mapped;
        for (const PointF& p : points)
            mapped.push_back(at(p.x, p.y));
        if (fill) {
            m_raster.paint([mapped](PointF p) { return insidePolygon(p, mapped); });
            return;
        }
        for (size_t i = 1; i < mapped.size(); ++i)
            line(points[i - 1].x, points[i - 1].y, points[i].x, points[i].y, width);
        if (closed && mapped.size() > 2)
            line(points.back().x, points.back().y, points.front().x, points.front().y, width);
    }

    void circle(float cx, float cy, float radius, bool fill = false, float width = 1.7f) {
        const PointF center = at(cx, cy);
        const float r = radius * m_unit;
        const float half = std::max(0.5f, width * m_unit * 0.5f);
        if (fill)
            m_raster.paint([center, r](PointF p) { return std::hypot(p.x - center.x, p.y - center.y) <= r; });
        else
            m_raster.paint([center, r, half](PointF p) {
                const float d = std::hypot(p.x - center.x, p.y - center.y);
                return d >= r - half && d <= r + half;
            });
    }

    void arc(float cx, float cy, float radius, float start, float sweep, float width = 1.7f) {
        constexpr int steps = 24;
        PointF previous = at(cx + radius * std::cos(start), cy + radius * std::sin(start));
        for (int i = 1; i <= steps; ++i) {
            const float angle = start + sweep * i / steps;
            const PointF next = at(cx + radius * std::cos(angle), cy + radius * std::sin(angle));
            const float r = std::max(0.5f, width * m_unit * 0.5f);
            m_raster.paint([previous, next, r](PointF p) { return distanceToSegment(p, previous, next) <= r; });
            previous = next;
        }
    }

    void rect(RectF r, bool fill = false, float width = 1.7f, float radius = 2.0f) {
        const PointF origin = at(r.x, r.y);
        const float w = r.width * m_unit;
        const float h = r.height * m_unit;
        const float rad = std::min(radius * m_unit, std::min(w, h) * 0.5f);
        if (fill) {
            m_raster.paint([origin, w, h](PointF p) {
                return p.x >= origin.x && p.x <= origin.x + w && p.y >= origin.y && p.y <= origin.y + h;
            });
            return;
        }
        line(r.x + rad, r.y, r.x + r.width - rad, r.y, width);
        line(r.x + rad, r.y + r.height, r.x + r.width - rad, r.y + r.height, width);
        line(r.x, r.y + rad, r.x, r.y + r.height - rad, width);
        line(r.x + r.width, r.y + rad, r.x + r.width, r.y + r.height - rad, width);
        arc(r.x + rad, r.y + rad, rad, -3.14159265f, 1.5707963f, width);
        arc(r.x + r.width - rad, r.y + rad, rad, -1.5707963f, 1.5707963f, width);
        arc(r.x + r.width - rad, r.y + r.height - rad, rad, 0, 1.5707963f, width);
        arc(r.x + rad, r.y + r.height - rad, rad, 1.5707963f, 1.5707963f, width);
    }

    void dot(float cx, float cy, float radius) { circle(cx, cy, radius, true); }

private:
    Raster& m_raster;
    PointF m_origin{};
    float m_unit = 1;
};

void drawSidebar(Pen& pen, bool right) {
    // Exactly the Mayonnaise Sidebar icon, mirrored for `sidebar.right`.
    pen.rect({2.5f, 4, 15, 12}, false, 1.7f, 2.5f);
    pen.line(right ? 12 : 8, 4, right ? 12 : 8, 16, 1.7f);
    if (right) {
        pen.line(14, 7, 15.5f, 7, 1.7f);
        pen.line(14, 9.5f, 15.5f, 9.5f, 1.7f);
    } else {
        pen.line(4.5f, 7, 6, 7, 1.7f);
        pen.line(4.5f, 9.5f, 6, 9.5f, 1.7f);
    }
}

void drawGlyph(Raster& raster, RectF rect, const MayoGlyph& glyph) {
    Pen pen(raster, rect);
    const float w = 1.7f;
    if (glyph.circled)
        pen.circle(10, 10, 8, false, w);
    switch (glyph.icon) {
        case mayo::Icon::None: break;
        case mayo::Icon::Checkmark: pen.poly({{4.5f, 10.5f}, {8.2f, 14.5f}, {15.5f, 5.5f}}, false, false, w); break;
        case mayo::Icon::Xmark:
            pen.line(5, 5, 15, 15, w);
            pen.line(15, 5, 5, 15, w);
            break;
        case mayo::Icon::Plus:
            pen.line(10, 4, 10, 16, w);
            pen.line(4, 10, 16, 10, w);
            break;
        case mayo::Icon::Minus: pen.line(4, 10, 16, 10, w); break;
        case mayo::Icon::Ellipsis:
            pen.dot(4.5f, 10, 1.4f);
            pen.dot(10, 10, 1.4f);
            pen.dot(15.5f, 10, 1.4f);
            break;
        case mayo::Icon::ChevronLeft: pen.poly({{12.5f, 4}, {6.5f, 10}, {12.5f, 16}}, false, false, w); break;
        case mayo::Icon::ChevronRight: pen.poly({{7.5f, 4}, {13.5f, 10}, {7.5f, 16}}, false, false, w); break;
        case mayo::Icon::ChevronUp: pen.poly({{4, 12.5f}, {10, 6.5f}, {16, 12.5f}}, false, false, w); break;
        case mayo::Icon::ChevronDown: pen.poly({{4, 7.5f}, {10, 13.5f}, {16, 7.5f}}, false, false, w); break;
        case mayo::Icon::ChevronUpDown:
            pen.poly({{6, 7.5f}, {10, 3.5f}, {14, 7.5f}}, false, false, w);
            pen.poly({{6, 12.5f}, {10, 16.5f}, {14, 12.5f}}, false, false, w);
            break;
        case mayo::Icon::ArrowLeft:
            pen.line(16, 10, 4, 10, w);
            pen.poly({{9, 5}, {4, 10}, {9, 15}}, false, false, w);
            break;
        case mayo::Icon::ArrowRight:
            pen.line(4, 10, 16, 10, w);
            pen.poly({{11, 5}, {16, 10}, {11, 15}}, false, false, w);
            break;
        case mayo::Icon::ArrowUp:
            pen.line(10, 16, 10, 4, w);
            pen.poly({{5, 9}, {10, 4}, {15, 9}}, false, false, w);
            break;
        case mayo::Icon::ArrowDown:
            pen.line(10, 4, 10, 16, w);
            pen.poly({{5, 11}, {10, 16}, {15, 11}}, false, false, w);
            break;
        case mayo::Icon::Magnifier:
            pen.circle(8.5f, 8.5f, 5.5f, false, w);
            pen.line(12.6f, 12.6f, 16.5f, 16.5f, w);
            break;
        case mayo::Icon::Gear:
            pen.circle(10, 10, 2.6f, false, w);
            pen.circle(10, 10, 5.6f, false, w);
            for (int i = 0; i < 8; ++i) {
                const float a = static_cast<float>(i) * 3.14159265f / 4.0f;
                pen.line(10 + 5.8f * std::cos(a), 10 + 5.8f * std::sin(a), 10 + 8 * std::cos(a),
                         10 + 8 * std::sin(a), w);
            }
            break;
        case mayo::Icon::Sidebar: drawSidebar(pen, glyph.mirrored); break;
        case mayo::Icon::Info:
            pen.circle(10, 10, 7.5f, false, w);
            pen.dot(10, 6, 0.9f);
            pen.line(10, 9, 10, 14, w);
            break;
        case mayo::Icon::Bell:
            pen.arc(10, 9, 5.5f, -3.14159265f, 3.14159265f, w);
            pen.line(4.5f, 10, 4.5f, 13, w);
            pen.line(15.5f, 10, 15.5f, 13, w);
            pen.line(4.5f, 13, 15.5f, 13, w);
            pen.dot(10, 16, 1.2f);
            break;
        case mayo::Icon::Person:
            pen.circle(10, 6.5f, 3.4f, false, w);
            pen.arc(10, 15, 6.2f, -3.14159265f, 0, w);
            break;
        case mayo::Icon::PersonCircle:
            pen.circle(10, 10, 8, false, w);
            pen.circle(10, 8, 2.4f, false, w);
            pen.arc(10, 16, 4.5f, -3.14159265f, 0, w);
            break;
        case mayo::Icon::Wifi:
            pen.dot(10, 16, 1.4f);
            pen.arc(10, 13, 3.5f, -2.7f, -0.45f, w);
            pen.arc(10, 13, 6.5f, -2.7f, -0.45f, w);
            break;
        case mayo::Icon::Bluetooth:
            pen.line(8, 4, 8, 16, w);
            pen.line(8, 4, 14, 9, w);
            pen.line(8, 9, 14, 4, w);
            pen.line(8, 9, 14, 15, w);
            pen.line(8, 16, 14, 10, w);
            break;
        case mayo::Icon::Globe:
            pen.circle(10, 10, 7.5f, false, w);
            pen.line(10, 2.5f, 10, 17.5f, w);
            pen.line(2.5f, 10, 17.5f, 10, w);
            pen.arc(10, 10, 7.5f, -1.2f, 1.2f, w);
            break;
        case mayo::Icon::Moon: pen.arc(11, 10, 7.5f, 1.1f, 4.3f, w); break;
        case mayo::Icon::Sun:
            pen.circle(10, 10, 4, false, w);
            for (int i = 0; i < 8; ++i) {
                const float a = static_cast<float>(i) * 3.14159265f / 4.0f;
                pen.line(10 + 6 * std::cos(a), 10 + 6 * std::sin(a), 10 + 8.5f * std::cos(a),
                         10 + 8.5f * std::sin(a), w);
            }
            break;
        case mayo::Icon::Lock:
            pen.arc(10, 8, 4.5f, -3.14159265f, 0, w);
            pen.rect({5, 9, 10, 8}, false, w, 2.5f);
            pen.dot(10, 13, 1.1f);
            break;
        case mayo::Icon::Paintbrush:
            pen.line(5, 15, 12, 8, w);
            pen.rect({11, 4, 6, 6}, false, w, 1.5f);
            break;
        case mayo::Icon::Display:
            pen.rect({2, 3, 16, 12}, false, w, 2);
            pen.line(10, 15, 10, 17, w);
            pen.line(6, 17, 14, 17, w);
            break;
        case mayo::Icon::Battery:
            pen.rect({2, 6, 15, 8}, false, w, 2);
            pen.line(18, 9, 18, 11, 2.5f);
            pen.rect({4, 8, 8, 4}, true, w, 1);
            break;
        case mayo::Icon::Speaker:
            pen.poly({{3, 8}, {6, 8}, {10, 4}, {10, 16}, {6, 12}, {3, 12}}, true, false, w);
            pen.arc(11, 10, 4, -1.0f, 1.0f, w);
            break;
        case mayo::Icon::SpeakerSlash:
            pen.poly({{3, 8}, {6, 8}, {10, 4}, {10, 16}, {6, 12}, {3, 12}}, true, false, w);
            pen.line(13, 6, 18, 14, w);
            break;
        case mayo::Icon::Heart:
        case mayo::Icon::HeartFill:
            pen.poly({{2, 8}, {2, 5}, {4, 3}, {7, 3}, {10, 6}, {13, 3}, {16, 3}, {18, 5}, {18, 8},
                      {10, 17}}, true, glyph.filled);
            break;
        case mayo::Icon::Star: {
            std::vector<PointF> points;
            for (int i = 0; i < 10; ++i) {
                const float a = -1.5707963f + static_cast<float>(i) * 3.14159265f / 5.0f;
                const float r = i % 2 == 0 ? 8.2f : 3.6f;
                points.push_back({10 + r * std::cos(a), 10.6f + r * std::sin(a)});
            }
            pen.poly(points, true, glyph.filled, w);
            break;
        }
        case mayo::Icon::Folder:
            pen.poly({{2, 6}, {7, 6}, {9, 3}, {18, 3}, {18, 16}, {2, 16}}, true, false, w);
            break;
        case mayo::Icon::FolderPlus:
            pen.poly({{2, 6}, {7, 6}, {9, 3}, {18, 3}, {18, 16}, {2, 16}}, true, false, w);
            pen.line(10, 9, 10, 14, w);
            pen.line(7, 11.5f, 13, 11.5f, w);
            break;
        case mayo::Icon::Document:
        case mayo::Icon::DocOnDoc:
            pen.rect({5, 2, 10, 16}, false, w, 1.5f);
            pen.line(7, 7, 13, 7, w);
            pen.line(7, 10, 13, 10, w);
            pen.line(7, 13, 11, 13, w);
            if (glyph.icon == mayo::Icon::DocOnDoc)
                pen.rect({2, 4, 10, 15}, false, w, 1.5f);
            break;
        case mayo::Icon::Trash:
            pen.line(3, 5, 17, 5, w);
            pen.line(8, 5, 8, 3, w);
            pen.rect({5, 6, 10, 11}, false, w, 1.5f);
            pen.line(8, 9, 8, 14, w);
            pen.line(12, 9, 12, 14, w);
            break;
        case mayo::Icon::Share:
            pen.rect({3, 9, 10, 9}, false, w, 1.5f);
            pen.line(8, 9, 8, 2, w);
            pen.poly({{5, 5}, {8, 2}, {11, 5}}, false, false, w);
            break;
        case mayo::Icon::House:
            pen.poly({{2, 9}, {10, 2}, {18, 9}}, false, false, w);
            pen.rect({4, 9, 12, 9}, false, w, 1);
            pen.line(8, 18, 8, 13, w);
            pen.line(12, 18, 12, 13, w);
            break;
        case mayo::Icon::Clock:
            pen.circle(10, 10, 7.5f, false, w);
            pen.line(10, 10, 10, 5.5f, w);
            pen.line(10, 10, 14, 12, w);
            break;
        case mayo::Icon::Hand:
            pen.line(5, 11, 5, 7, w);
            pen.line(8, 11, 8, 4, w);
            pen.line(11, 11, 11, 5, w);
            pen.line(14, 11, 14, 8, w);
            pen.line(5, 11, 5, 14, w);
            pen.line(5, 14, 14, 14, w);
            break;
        case mayo::Icon::Keyboard:
            pen.rect({2, 5, 16, 10}, false, w, 2);
            for (float x : {5.0f, 8.0f, 11.0f, 14.0f})
                pen.dot(x, 9, 0.7f);
            pen.line(6, 12.5f, 14, 12.5f, w);
            break;
        case mayo::Icon::Photo:
            pen.rect({2, 3, 16, 14}, false, w, 2);
            pen.circle(7, 7, 1.6f, false, w);
            pen.poly({{3, 15}, {8, 9}, {12, 13}, {15, 10}, {18, 14}}, false, false, w);
            break;
        case mayo::Icon::Square: pen.rect({3, 3, 14, 14}, false, w, 2.5f); break;
        case mayo::Icon::Circle: pen.circle(10, 10, 7.5f, glyph.filled, w); break;
        case mayo::Icon::Grid:
            pen.rect({3, 3, 6, 6}, false, w, 1);
            pen.rect({11, 3, 6, 6}, false, w, 1);
            pen.rect({3, 11, 6, 6}, false, w, 1);
            pen.rect({11, 11, 6, 6}, false, w, 1);
            break;
        case mayo::Icon::List:
            pen.dot(4, 5, 1);
            pen.dot(4, 10, 1);
            pen.dot(4, 15, 1);
            pen.line(7, 5, 17, 5, w);
            pen.line(7, 10, 17, 10, w);
            pen.line(7, 15, 17, 15, w);
            break;
        case mayo::Icon::Bolt:
            pen.poly({{11, 2}, {5, 11}, {9, 11}, {8, 18}, {15, 8}, {11, 8}}, true, glyph.filled, w);
            break;
        case mayo::Icon::Cloud:
            pen.circle(7, 11, 4.5f, false, w);
            pen.circle(13, 10, 5, false, w);
            pen.line(4, 14, 16, 14, w);
            break;
        case mayo::Icon::Envelope:
            pen.rect({2, 4, 16, 12}, false, w, 2);
            pen.poly({{2, 5}, {10, 11}, {18, 5}}, false, false, w);
            break;
        case mayo::Icon::Calendar:
            pen.rect({2, 4, 16, 14}, false, w, 2);
            pen.line(2, 8, 18, 8, w);
            pen.line(6, 2, 6, 6, w);
            pen.line(14, 2, 14, 6, w);
            break;
        case mayo::Icon::Pencil:
            pen.line(4, 16, 15, 5, w);
            pen.line(13, 3, 17, 7, w);
            pen.line(4, 16, 3, 18, w);
            break;
        case mayo::Icon::Import:
            pen.line(10, 2, 10, 13, w);
            pen.poly({{6, 9}, {10, 13}, {14, 9}}, false, false, w);
            pen.poly({{3, 14}, {3, 18}, {17, 18}, {17, 14}}, false, false, w);
            break;
        case mayo::Icon::ZoomIn:
        case mayo::Icon::ZoomOut:
            pen.circle(8.5f, 8.5f, 5.5f, false, w);
            pen.line(12.6f, 12.6f, 16.5f, 16.5f, w);
            pen.line(5.5f, 8.5f, 11.5f, 8.5f, w);
            if (glyph.icon == mayo::Icon::ZoomIn)
                pen.line(8.5f, 5.5f, 8.5f, 11.5f, w);
            break;
        case mayo::Icon::Play: pen.poly({{5, 3}, {17, 10}, {5, 17}}, true, glyph.filled, w); break;
        case mayo::Icon::Pause:
            pen.line(7, 4, 7, 16, 3);
            pen.line(13, 4, 13, 16, 3);
            break;
        case mayo::Icon::SkipBack:
            pen.poly({{17, 3}, {17, 17}, {6, 10}}, true, glyph.filled, w);
            pen.line(4, 3, 4, 17, w);
            break;
        case mayo::Icon::SkipForward:
            pen.poly({{3, 3}, {3, 17}, {14, 10}}, true, glyph.filled, w);
            pen.line(16, 3, 16, 17, w);
            break;
        case mayo::Icon::Backward:
            pen.poly({{17, 3}, {9, 10}, {17, 17}}, false, false, w);
            pen.poly({{9, 3}, {1, 10}, {9, 17}}, false, false, w);
            break;
        case mayo::Icon::Forward:
            pen.poly({{3, 3}, {11, 10}, {3, 17}}, false, false, w);
            pen.poly({{11, 3}, {19, 10}, {11, 17}}, false, false, w);
            break;
        case mayo::Icon::Expand:
            pen.poly({{8, 3}, {3, 3}, {3, 8}}, false, false, w);
            pen.poly({{12, 17}, {17, 17}, {17, 12}}, false, false, w);
            pen.poly({{3, 3}, {9, 9}}, false, false, w);
            pen.poly({{17, 17}, {11, 11}}, false, false, w);
            break;
        case mayo::Icon::Contract:
            pen.poly({{9, 9}, {3, 3}, {3, 9}, {9, 9}}, false, false, w);
            pen.poly({{11, 11}, {17, 17}, {17, 11}, {11, 11}}, false, false, w);
            break;
        case mayo::Icon::Film:
            pen.rect({2, 3, 16, 14}, false, w, 1.5f);
            for (float x : {6.0f, 14.0f})
                pen.line(x, 3, x, 17, w);
            break;
        case mayo::Icon::Repeat:
            pen.poly({{4, 7}, {4, 14}, {14, 14}, {16, 12}}, false, false, w);
            pen.poly({{16, 13}, {16, 6}, {6, 6}, {4, 8}}, false, false, w);
            pen.poly({{14, 10}, {16, 13}, {18, 10}}, false, false, w);
            break;
        case mayo::Icon::RepeatOne:
            pen.poly({{4, 7}, {4, 14}, {14, 14}, {16, 12}}, false, false, w);
            pen.line(10, 7, 12, 7, w);
            pen.line(11, 7, 11, 12, w);
            break;
        case mayo::Icon::ArrowDownCircle:
            pen.circle(10, 10, 8, false, w);
            pen.line(10, 5, 10, 15, w);
            pen.poly({{6, 11}, {10, 15}, {14, 11}}, false, false, w);
            break;
        case mayo::Icon::ArrowUpRight:
            pen.line(4, 16, 16, 4, w);
            pen.poly({{9, 4}, {16, 4}, {16, 11}}, false, false, w);
            break;
        case mayo::Icon::MusicNote:
            pen.dot(6, 15, 2.3f);
            pen.dot(15, 13, 2.3f);
            pen.line(8, 15, 8, 4, w);
            pen.line(17, 13, 17, 2, w);
            pen.line(8, 4, 17, 2, w);
            break;
        case mayo::Icon::HardDrive:
            pen.rect({2, 5, 16, 10}, false, w, 2);
            pen.dot(5, 10, 1.1f);
            pen.line(8, 10, 16, 10, w);
            break;
        case mayo::Icon::Eject: pen.poly({{3, 13}, {10, 4}, {17, 13}}, true, glyph.filled, w); break;
        case mayo::Icon::Columns:
            pen.rect({2, 3, 16, 14}, false, w, 2);
            pen.line(10, 3, 10, 17, w);
            break;
        case mayo::Icon::Tag:
            pen.poly({{2, 10}, {10, 2}, {18, 2}, {18, 10}, {10, 18}}, true, false, w);
            pen.dot(14.5f, 5.5f, 1.1f);
            break;
        case mayo::Icon::Terminal:
            pen.rect({2, 3, 16, 14}, false, w, 2);
            pen.poly({{5, 7}, {8, 10}, {5, 13}}, false, false, w);
            pen.line(10, 13, 15, 13, w);
            break;
        case mayo::Icon::Mouse:
            pen.rect({6, 2, 8, 16}, false, w, 4);
            pen.line(10, 2, 10, 8, w);
            break;
        case mayo::Icon::Accessibility:
            pen.circle(10, 3.5f, 1.8f, false, w);
            pen.line(10, 6, 10, 12, w);
            pen.line(4, 8, 16, 8, w);
            pen.line(10, 12, 5, 18, w);
            pen.line(10, 12, 15, 18, w);
            break;
        case mayo::Icon::Network:
            pen.rect({7, 2, 6, 5}, false, w, 1);
            pen.rect({2, 13, 6, 5}, false, w, 1);
            pen.rect({12, 13, 6, 5}, false, w, 1);
            pen.line(10, 7, 10, 13, w);
            pen.line(5, 13, 15, 13, w);
            break;
        case mayo::Icon::Windows:
            pen.rect({2, 3, 7, 6}, false, w, 1);
            pen.rect({11, 3, 7, 6}, false, w, 1);
            pen.rect({2, 11, 7, 6}, false, w, 1);
            pen.rect({11, 11, 7, 6}, false, w, 1);
            break;
        case mayo::Icon::Hourglass:
            pen.line(5, 2, 15, 2, w);
            pen.line(5, 18, 15, 18, w);
            pen.poly({{6, 2}, {6, 7}, {10, 10}, {14, 7}, {14, 2}}, false, false, w);
            pen.poly({{6, 18}, {6, 13}, {10, 10}, {14, 13}, {14, 18}}, false, false, w);
            break;
        case mayo::Icon::Shield:
            pen.poly({{10, 2}, {17, 5}, {16, 13}, {10, 18}, {4, 13}, {3, 5}}, true, glyph.filled, w);
            break;
        case mayo::Icon::Printer:
            pen.rect({5, 6, 10, 7}, false, w, 1);
            pen.line(5, 13, 5, 18, w);
            pen.line(15, 13, 15, 18, w);
            pen.line(6, 16, 14, 16, w);
            pen.line(7, 6, 7, 2, w);
            pen.line(13, 6, 13, 2, w);
            break;
        case mayo::Icon::Sparkles:
            pen.poly({{4, 3}, {5.5f, 8}, {10, 9.5f}, {5.5f, 11}, {4, 16}, {2.5f, 11}, {0, 9.5f}, {2.5f, 8}},
                     true, glyph.filled, w);
            pen.poly({{14, 8}, {15, 12}, {19, 13}, {15, 14}, {14, 18}, {13, 14}, {9, 13}, {13, 12}}, true, glyph.filled, w);
            break;
        case mayo::Icon::Captions:
            pen.rect({2, 4, 16, 12}, false, w, 2);
            pen.arc(7.5f, 12, 2, -3.14159265f, 0, w);
            pen.arc(14, 12, 2, -3.14159265f, 0, w);
            break;
        case mayo::Icon::Library:
            pen.line(3, 3, 3, 17, 2.5f);
            pen.line(8, 3, 8, 17, 2.5f);
            pen.line(13, 4, 18, 16, 2.5f);
            break;
        case mayo::Icon::Shuffle:
            pen.poly({{2, 5}, {6, 5}, {14, 15}, {18, 15}}, false, false, w);
            pen.poly({{2, 15}, {6, 15}, {14, 5}, {18, 5}}, false, false, w);
            pen.poly({{15, 2}, {18, 5}, {15, 8}}, false, false, w);
            pen.poly({{15, 12}, {18, 15}, {15, 18}}, false, false, w);
            break;
        case mayo::Icon::Album:
            pen.circle(10, 10, 8, false, w);
            pen.circle(10, 10, 3, false, w);
            break;
    }
}

std::string normalize(const char* name) {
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
    while (result.size() > 1 && result.front() == '-')
        result.erase(result.begin());
    return result;
}

struct GlyphEntry {
    const char* name;
    mayo::Icon icon;
    bool filled = false;
    bool mirrored = false;
    bool circled = false;
};

constexpr GlyphEntry kGlyphs[] = {
    {"checkmark", mayo::Icon::Checkmark}, {"check", mayo::Icon::Checkmark},
    {"xmark", mayo::Icon::Xmark}, {"x", mayo::Icon::Xmark}, {"close", mayo::Icon::Xmark},
    {"plus", mayo::Icon::Plus}, {"add", mayo::Icon::Plus},
    {"minus", mayo::Icon::Minus}, {"remove", mayo::Icon::Minus},
    {"ellipsis", mayo::Icon::Ellipsis}, {"more", mayo::Icon::Ellipsis},
    {"chevron-left", mayo::Icon::ChevronLeft}, {"chevron-right", mayo::Icon::ChevronRight},
    {"chevron-up", mayo::Icon::ChevronUp}, {"chevron-down", mayo::Icon::ChevronDown},
    {"chevron-up-down", mayo::Icon::ChevronUpDown},
    {"arrow-left", mayo::Icon::ArrowLeft}, {"arrow-right", mayo::Icon::ArrowRight},
    {"arrow-up", mayo::Icon::ArrowUp}, {"arrow-down", mayo::Icon::ArrowDown},
    {"arrow-backward", mayo::Icon::ArrowLeft}, {"arrow-forward", mayo::Icon::ArrowRight},
    {"arrow-forward-circle", mayo::Icon::ArrowRight, false, false, true},
    {"arrow-up-right", mayo::Icon::ArrowUpRight},
    {"magnifier", mayo::Icon::Magnifier}, {"search", mayo::Icon::Magnifier},
    {"zoom-in", mayo::Icon::ZoomIn}, {"zoom-out", mayo::Icon::ZoomOut},
    {"gear", mayo::Icon::Gear}, {"cog", mayo::Icon::Gear},
    {"sidebar", mayo::Icon::Sidebar}, {"sidebar-left", mayo::Icon::Sidebar},
    {"sidebar-right", mayo::Icon::Sidebar, false, true},
    {"info", mayo::Icon::Info}, {"bell", mayo::Icon::Bell},
    {"person", mayo::Icon::Person}, {"person-circle", mayo::Icon::PersonCircle},
    {"wifi", mayo::Icon::Wifi}, {"bluetooth", mayo::Icon::Bluetooth}, {"globe", mayo::Icon::Globe},
    {"moon", mayo::Icon::Moon}, {"sun", mayo::Icon::Sun}, {"lock", mayo::Icon::Lock},
    {"paintbrush", mayo::Icon::Paintbrush}, {"display", mayo::Icon::Display}, {"monitor", mayo::Icon::Display},
    {"battery", mayo::Icon::Battery}, {"speaker", mayo::Icon::Speaker},
    {"heart", mayo::Icon::Heart}, {"heart-fill", mayo::Icon::HeartFill},
    {"star", mayo::Icon::Star}, {"folder", mayo::Icon::Folder}, {"folder-plus", mayo::Icon::FolderPlus},
    {"document", mayo::Icon::Document}, {"doc", mayo::Icon::Document}, {"file", mayo::Icon::Document},
    {"doc-on-doc", mayo::Icon::DocOnDoc}, {"trash", mayo::Icon::Trash}, {"share", mayo::Icon::Share},
    {"house", mayo::Icon::House}, {"home", mayo::Icon::House}, {"clock", mayo::Icon::Clock},
    {"keyboard", mayo::Icon::Keyboard}, {"photo", mayo::Icon::Photo}, {"image", mayo::Icon::Photo},
    {"square", mayo::Icon::Square}, {"circle", mayo::Icon::Circle}, {"circle-fill", mayo::Icon::Circle, true},
    {"smallcircle-fill", mayo::Icon::Circle, true}, {"dot", mayo::Icon::Circle, true},
    {"grid", mayo::Icon::Grid}, {"list", mayo::Icon::List}, {"list-bullet-indent", mayo::Icon::List},
    {"bolt", mayo::Icon::Bolt}, {"cloud", mayo::Icon::Cloud}, {"envelope", mayo::Icon::Envelope},
    {"calendar", mayo::Icon::Calendar}, {"pencil", mayo::Icon::Pencil},
    {"play", mayo::Icon::Play}, {"pause", mayo::Icon::Pause}, {"skip-back", mayo::Icon::SkipBack},
    {"skip-forward", mayo::Icon::SkipForward}, {"backward", mayo::Icon::Backward}, {"forward", mayo::Icon::Forward},
    {"expand", mayo::Icon::Expand}, {"contract", mayo::Icon::Contract},
    {"film", mayo::Icon::Film}, {"repeat", mayo::Icon::Repeat}, {"repeat-one", mayo::Icon::RepeatOne},
    {"music-note", mayo::Icon::MusicNote}, {"hard-drive", mayo::Icon::HardDrive}, {"eject", mayo::Icon::Eject},
    {"columns", mayo::Icon::Columns}, {"tag", mayo::Icon::Tag}, {"terminal", mayo::Icon::Terminal},
    {"mouse", mayo::Icon::Mouse}, {"accessibility", mayo::Icon::Accessibility}, {"network", mayo::Icon::Network},
    {"windows", mayo::Icon::Windows}, {"hourglass", mayo::Icon::Hourglass}, {"shield", mayo::Icon::Shield},
    {"printer", mayo::Icon::Printer}, {"sparkles", mayo::Icon::Sparkles}, {"captions", mayo::Icon::Captions},
    {"library", mayo::Icon::Library}, {"shuffle", mayo::Icon::Shuffle}, {"album", mayo::Icon::Album},

    // CotEditor and the host ask for AppKit/SF-symbol names. Mayonnaise has no
    // SF Symbols, so every missing name resolves to one of its own vector
    // glyphs instead of leaving an empty image.
    {"applescript", mayo::Icon::Terminal}, {"applescript-fill", mayo::Icon::Terminal},
    {"script", mayo::Icon::Terminal}, {"terminal-fill", mayo::Icon::Terminal},
    {"apple-terminal-fill", mayo::Icon::Terminal},
    {"dog", mayo::Icon::Document}, {"dog-fill", mayo::Icon::Document},
    {"exclamationmark-triangle", mayo::Icon::Info},
    {"exclamationmark-triangle-fill", mayo::Icon::Info}, {"warning", mayo::Icon::Info},
    {"alert-triangle", mayo::Icon::Info},
    {"gearshape", mayo::Icon::Gear}, {"gearshape-fill", mayo::Icon::Gear},
    {"ellipsis-circle", mayo::Icon::Ellipsis, false, false, true},
    {"circle-ellipsis", mayo::Icon::Ellipsis, false, false, true},
    {"info-circle", mayo::Icon::Info, false, false, true},
    {"arrow-backward-circle", mayo::Icon::ArrowLeft, false, false, true},
    {"arrow-left-circle", mayo::Icon::ArrowLeft, false, false, true},
    {"arrow-right-circle", mayo::Icon::ArrowRight, false, false, true},
    {"arrow-up-circle", mayo::Icon::ArrowUp, false, false, true},
    {"arrow-down-circle", mayo::Icon::ArrowDown, false, false, true},
    {"list-bullet", mayo::Icon::List}, {"list-bullet-indent", mayo::Icon::List},
    {"doc-text", mayo::Icon::Document}, {"file-text", mayo::Icon::Document},
    {"scroll-text", mayo::Icon::Document}, {"scan-text", mayo::Icon::Document},
    {"square-pen", mayo::Icon::Pencil}, {"pencil-square", mayo::Icon::Pencil},
    {"switch-2", mayo::Icon::Columns}, {"eyeglasses", mayo::Icon::Display},
    {"uiwindow-split-2x1", mayo::Icon::Columns},
    {"rotate-cw", mayo::Icon::ArrowRight}, {"download", mayo::Icon::ArrowDown},
    {"copy-plus", mayo::Icon::FolderPlus},
    {"arrow-backward-to-line", mayo::Icon::ArrowLeft},
    {"arrow-forward-to-line", mayo::Icon::ArrowRight},
    {"arrow-left-to-line", mayo::Icon::ArrowLeft},
    {"arrow-right-to-line", mayo::Icon::ArrowRight},
    {"fold-horizontal", mayo::Icon::Contract},
};

}  // namespace

static bool assignGlyph(const GlyphEntry& entry, const std::string& key, MayoGlyph* glyph) {
    if (!glyph || entry.icon == mayo::Icon::None)
        return false;
    glyph->icon = entry.icon;
    glyph->filled = entry.filled || key.find("-fill") != std::string::npos;
    glyph->mirrored = entry.mirrored;
    glyph->circled = entry.circled;
    return true;
}

bool mayoGlyphForName(const char* name, MayoGlyph* glyph) {
    const std::string key = normalize(name);
    if (key.empty())
        return false;
    for (const GlyphEntry& entry : kGlyphs) {
        if (key == entry.name)
            return assignGlyph(entry, key, glyph);
    }
    for (const GlyphEntry& entry : kGlyphs) {
        if (key.rfind(entry.name, 0) == 0)
            return assignGlyph(entry, key, glyph);
    }
    // Symbol names are often a longer composition ("arrow.forward.circle.fill").
    // Match the most specific suffix after normalising the separators.
    for (const GlyphEntry& entry : kGlyphs) {
        const std::string suffix = std::string("-") + entry.name;
        if (key.size() > suffix.size() && key.compare(key.size() - suffix.size(), suffix.size(), suffix) == 0)
            return assignGlyph(entry, key, glyph);
    }
    return false;
}

bool mayoGlyphExists(const char* name) {
    MayoGlyph glyph;
    return mayoGlyphForName(name, &glyph) && glyph.icon != mayo::Icon::None;
}

void mayoGlyphBounds(const char* name, double* bounds) {
    if (!bounds)
        return;
    MayoGlyph glyph;
    if (!mayoGlyphForName(name, &glyph)) {
        bounds[0] = bounds[1] = bounds[2] = bounds[3] = 0;
        return;
    }
    bounds[0] = 0;
    bounds[1] = 0;
    bounds[2] = 20;
    bounds[3] = 20;
}

void* mayoGlyphPixels(const char* name, int width, int height, const double* rect, double weight, uint32_t tint,
                      int* outWidth, int* outHeight) {
    MayoGlyph glyph;
    if (!mayoGlyphForName(name, &glyph) || glyph.icon == mayo::Icon::None || width <= 0 || height <= 0)
        return nullptr;
    const RectF box = rect ? RectF{static_cast<float>(rect[0]), static_cast<float>(rect[1]),
                                   static_cast<float>(rect[2]), static_cast<float>(rect[3])}
                           : RectF{0, 0, static_cast<float>(width), static_cast<float>(height)};
    Raster raster(width, height, tint);
    drawGlyph(raster, box, glyph);
    (void)weight;
    return raster.take(outWidth, outHeight);
}

void* mayoGlyphImage(const char* name, int size, uint32_t tint, int* outWidth, int* outHeight) {
    return mayoGlyphPixels(name, size, size, nullptr, 1.7, tint, outWidth, outHeight);
}

}  // namespace mayo_host
