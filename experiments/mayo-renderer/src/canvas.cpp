// SPDX-License-Identifier: GPL-3.0-only

#include "mayo_renderer/canvas.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <utility>

#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H

namespace reef::mayo_renderer {

struct Canvas::Mask {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> v;
};

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kKappa = 0.5522847498307936;

std::uint8_t clampByte(double value)
{
    return static_cast<std::uint8_t>(std::clamp(value, 0.0, 255.0));
}

Color mixColor(const Color& a, const Color& b, double t)
{
    const auto mix = [t](std::uint8_t x, std::uint8_t y) {
        return clampByte(x + (y - x) * t);
    };
    return {mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b), mix(a.a, b.a)};
}

double pointDistanceSquared(const Point& p, const Point& a, const Point& b)
{
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double length = dx * dx + dy * dy;
    if (length <= 1e-12)
        return (p.x - a.x) * (p.x - a.x) + (p.y - a.y) * (p.y - a.y);
    double t = ((p.x - a.x) * dx + (p.y - a.y) * dy) / length;
    t = std::clamp(t, 0.0, 1.0);
    const double x = a.x + t * dx;
    const double y = a.y + t * dy;
    return (p.x - x) * (p.x - x) + (p.y - y) * (p.y - y);
}

std::uint32_t nextUtf8(std::string_view text, std::size_t& at)
{
    const auto byte = [&](std::size_t index) { return static_cast<unsigned char>(text[index]); };
    const unsigned char first = byte(at);
    if (first < 0x80) {
        at += 1;
        return first;
    }
    if ((first & 0xE0) == 0xC0 && at + 1 < text.size()) {
        const std::uint32_t cp = ((first & 0x1F) << 6) | (byte(at + 1) & 0x3F);
        at += 2;
        return cp;
    }
    if ((first & 0xF0) == 0xE0 && at + 2 < text.size()) {
        const std::uint32_t cp = ((first & 0x0F) << 12) | ((byte(at + 1) & 0x3F) << 6) | (byte(at + 2) & 0x3F);
        at += 3;
        return cp;
    }
    if ((first & 0xF8) == 0xF0 && at + 3 < text.size()) {
        const std::uint32_t cp = ((first & 0x07) << 18) | ((byte(at + 1) & 0x3F) << 12) |
                                 ((byte(at + 2) & 0x3F) << 6) | (byte(at + 3) & 0x3F);
        at += 4;
        return cp;
    }
    at += 1;
    return 0xFFFD;
}

struct FaceKey {
    std::string family;
    int pixels = 0;
    bool bold = false;
    bool italic = false;

    bool operator<(const FaceKey& other) const
    {
        if (family != other.family)
            return family < other.family;
        if (pixels != other.pixels)
            return pixels < other.pixels;
        if (bold != other.bold)
            return bold < other.bold;
        return italic < other.italic;
    }
};

FT_Library& library()
{
    static FT_Library value = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        if (FT_Init_FreeType(&value) != 0)
            value = nullptr;
    }
    return value;
}

FT_Face faceFor(const std::string& family, int pixels, bool bold, bool italic)
{
    static std::map<FaceKey, FT_Face> faces;
    const FaceKey key{family, pixels, bold, italic};
    const auto found = faces.find(key);
    if (found != faces.end())
        return found->second;
    if (!library())
        return nullptr;

    FcPattern* pattern = FcPatternCreate();
    FcPatternAddString(pattern, FC_FAMILY, reinterpret_cast<const FcChar8*>(family.c_str()));
    FcPatternAddInteger(pattern, FC_WEIGHT, bold ? FC_WEIGHT_BOLD : FC_WEIGHT_REGULAR);
    FcPatternAddInteger(pattern, FC_SLANT, italic ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
    FcConfigSubstitute(nullptr, pattern, FcMatchPattern);
    FcDefaultSubstitute(pattern);
    FcResult result = FcResultNoMatch;
    FcPattern* match = FcFontMatch(nullptr, pattern, &result);
    FcPatternDestroy(pattern);

    FT_Face face = nullptr;
    if (match) {
        FcChar8* file = nullptr;
        if (FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch && file)
            FT_New_Face(library(), reinterpret_cast<const char*>(file), 0, &face);
        FcPatternDestroy(match);
    }
    if (face) {
        FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(std::max(1, pixels)));
        faces.emplace(key, face);
    }
    return face;
}

}  // namespace

Matrix Matrix::rotation(double degrees)
{
    const double radians = degrees * kPi / 180.0;
    return {std::cos(radians), std::sin(radians), -std::sin(radians), std::cos(radians), 0, 0};
}

Color LinearGradient::at(double t) const
{
    if (stops.empty())
        return Color::transparent();
    if (stops.size() == 1)
        return stops.front().color;
    t = std::clamp(t, 0.0, 1.0);
    if (t <= stops.front().offset)
        return stops.front().color;
    if (t >= stops.back().offset)
        return stops.back().color;
    for (std::size_t i = 1; i < stops.size(); i++) {
        if (t <= stops[i].offset) {
            const double span = stops[i].offset - stops[i - 1].offset;
            const double local = span <= 1e-12 ? 0.0 : (t - stops[i - 1].offset) / span;
            return mixColor(stops[i - 1].color, stops[i].color, local);
        }
    }
    return stops.back().color;
}

Color RadialGradient::at(double t) const
{
    return LinearGradient{{}, {}, stops}.at(t);
}

void Path::addRect(const Rect& rect)
{
    moveTo({rect.x, rect.y});
    lineTo({rect.right(), rect.y});
    lineTo({rect.right(), rect.bottom()});
    lineTo({rect.x, rect.bottom()});
    close();
}

void Path::addRoundedRect(const Rect& rect, double radius)
{
    const double r = std::clamp(radius, 0.0, std::min(rect.width, rect.height) / 2);
    if (r <= 0) {
        addRect(rect);
        return;
    }
    const double k = r * kKappa;
    moveTo({rect.x + r, rect.y});
    lineTo({rect.right() - r, rect.y});
    cubicTo({rect.right() - r + k, rect.y}, {rect.right(), rect.y + r - k}, {rect.right(), rect.y + r});
    lineTo({rect.right(), rect.bottom() - r});
    cubicTo({rect.right(), rect.bottom() - r + k}, {rect.right() - r + k, rect.bottom()},
            {rect.right() - r, rect.bottom()});
    lineTo({rect.x + r, rect.bottom()});
    cubicTo({rect.x + r - k, rect.bottom()}, {rect.x, rect.bottom() - r + k}, {rect.x, rect.bottom() - r});
    lineTo({rect.x, rect.y + r});
    cubicTo({rect.x, rect.y + r - k}, {rect.x + r - k, rect.y}, {rect.x + r, rect.y});
    close();
}

Image Image::checkerboard(int width, int height, int cell)
{
    Image image;
    image.width = std::max(1, width);
    image.height = std::max(1, height);
    image.rgba.resize(std::size_t(image.width) * std::size_t(image.height) * 4);
    const Color light = Color::hex(0xE8EEF6);
    const Color dark = Color::hex(0x3A7BD5);
    for (int y = 0; y < image.height; y++) {
        for (int x = 0; x < image.width; x++) {
            const Color color = ((x / std::max(1, cell)) + (y / std::max(1, cell))) % 2 ? light : dark;
            const std::size_t at = (std::size_t(y) * image.width + x) * 4;
            image.rgba[at + 0] = color.r;
            image.rgba[at + 1] = color.g;
            image.rgba[at + 2] = color.b;
            image.rgba[at + 3] = color.a;
        }
    }
    return image;
}

Canvas::Canvas(int width, int height, double deviceScale, int supersample)
    : m_width(std::max(1, width)),
      m_height(std::max(1, height)),
      m_scale(std::max(0.05, deviceScale)),
      m_supersample(std::clamp(supersample, 1, 8))
{
    m_bufferWidth = std::max(1, int(std::lround(m_width * m_scale * m_supersample)));
    m_bufferHeight = std::max(1, int(std::lround(m_height * m_scale * m_supersample)));
    m_pixels.assign(std::size_t(m_bufferWidth) * m_bufferHeight * 4, 0);
    m_clip = makeMask();
    for (std::uint8_t& value : m_clip->v)
        value = 255;
}

Canvas::~Canvas() = default;

std::shared_ptr<Canvas::Mask> Canvas::makeMask() const
{
    auto mask = std::make_shared<Mask>();
    mask->width = m_bufferWidth;
    mask->height = m_bufferHeight;
    mask->v.assign(std::size_t(m_bufferWidth) * m_bufferHeight, 0);
    return mask;
}

void Canvas::clear(Color color)
{
    for (std::size_t i = 0; i < m_pixels.size(); i += 4) {
        m_pixels[i + 0] = color.r;
        m_pixels[i + 1] = color.g;
        m_pixels[i + 2] = color.b;
        m_pixels[i + 3] = color.a;
    }
}

void Canvas::clearRect(const Rect& rect)
{
    const double units = deviceUnits();
    const Point a = m_ctm.apply({rect.x, rect.y});
    const Point b = m_ctm.apply({rect.right(), rect.bottom()});
    const int x0 = std::clamp(int(std::floor(std::min(a.x, b.x) * units)), 0, m_bufferWidth);
    const int y0 = std::clamp(int(std::floor(std::min(a.y, b.y) * units)), 0, m_bufferHeight);
    const int x1 = std::clamp(int(std::ceil(std::max(a.x, b.x) * units)), 0, m_bufferWidth);
    const int y1 = std::clamp(int(std::ceil(std::max(a.y, b.y) * units)), 0, m_bufferHeight);
    for (int y = y0; y < y1; y++) {
        std::memset(m_pixels.data() + (std::size_t(y) * m_bufferWidth + x0) * 4, 0,
                    std::size_t(std::max(0, x1 - x0)) * 4);
    }
}

void Canvas::save()
{
    m_stack.push_back({m_ctm, m_alpha, m_clip});
}

void Canvas::restore()
{
    if (m_stack.empty())
        return;
    const State state = m_stack.back();
    m_stack.pop_back();
    m_ctm = state.ctm;
    m_alpha = state.alpha;
    m_clip = state.clip;
}

void Canvas::translate(double x, double y)
{
    concat(Matrix::translation(x, y));
}

void Canvas::scale(double x, double y)
{
    concat(Matrix::scaling(x, y));
}

void Canvas::rotate(double degrees)
{
    concat(Matrix::rotation(degrees));
}

void Canvas::concat(const Matrix& matrix)
{
    m_ctm = m_ctm * matrix;
}

void Canvas::setGlobalAlpha(double alpha)
{
    m_alpha = std::clamp(alpha, 0.0, 1.0);
}

void Canvas::intersectClip(const std::shared_ptr<Mask>& mask)
{
    if (!mask)
        return;
    auto result = std::make_shared<Mask>(*m_clip);
    for (std::size_t i = 0; i < result->v.size(); i++)
        result->v[i] = static_cast<std::uint8_t>((result->v[i] * mask->v[i]) / 255);
    m_clip = std::move(result);
}

void Canvas::clipRect(const Rect& rect)
{
    auto mask = makeMask();
    const double units = deviceUnits();
    const Point a = m_ctm.apply({rect.x, rect.y});
    const Point b = m_ctm.apply({rect.right(), rect.bottom()});
    const int x0 = std::clamp(int(std::floor(std::min(a.x, b.x) * units)), 0, m_bufferWidth);
    const int y0 = std::clamp(int(std::floor(std::min(a.y, b.y) * units)), 0, m_bufferHeight);
    const int x1 = std::clamp(int(std::ceil(std::max(a.x, b.x) * units)), 0, m_bufferWidth);
    const int y1 = std::clamp(int(std::ceil(std::max(a.y, b.y) * units)), 0, m_bufferHeight);
    for (int y = y0; y < y1; y++) {
        std::uint8_t* row = mask->v.data() + std::size_t(y) * m_bufferWidth;
        std::memset(row + x0, 255, std::size_t(std::max(0, x1 - x0)));
    }
    intersectClip(mask);
}

std::vector<Canvas::Contour> Canvas::flatten(const Path& path) const
{
    std::vector<Contour> contours;
    Contour current;
    Point cursor;
    Point start;
    const double units = deviceUnits();

    const auto device = [&](Point p) {
        const Point logical = m_ctm.apply(p);
        return Point{logical.x * units, logical.y * units};
    };
    const auto flush = [&] {
        if (current.points.size() >= 2)
            contours.push_back(current);
        current = {};
    };

    for (const Path::Command& command : path.commands()) {
        switch (command.type) {
        case Path::Type::Move:
            flush();
            cursor = start = command.p[0];
            current.points.push_back(device(cursor));
            break;
        case Path::Type::Line:
            cursor = command.p[0];
            current.points.push_back(device(cursor));
            break;
        case Path::Type::Quad: {
            const Point from = cursor;
            const Point control = command.p[0];
            cursor = command.p[1];
            constexpr int steps = 16;
            for (int i = 1; i <= steps; i++) {
                const double t = double(i) / steps;
                const double u = 1 - t;
                const Point p = {u * u * from.x + 2 * u * t * control.x + t * t * cursor.x,
                                 u * u * from.y + 2 * u * t * control.y + t * t * cursor.y};
                current.points.push_back(device(p));
            }
            break;
        }
        case Path::Type::Cubic: {
            const Point from = cursor;
            const Point c1 = command.p[0];
            const Point c2 = command.p[1];
            cursor = command.p[2];
            constexpr int steps = 24;
            for (int i = 1; i <= steps; i++) {
                const double t = double(i) / steps;
                const double u = 1 - t;
                const Point p = {u * u * u * from.x + 3 * u * u * t * c1.x + 3 * u * t * t * c2.x +
                                     t * t * t * cursor.x,
                                 u * u * u * from.y + 3 * u * u * t * c1.y + 3 * u * t * t * c2.y +
                                     t * t * t * cursor.y};
                current.points.push_back(device(p));
            }
            break;
        }
        case Path::Type::Close:
            current.closed = true;
            flush();
            cursor = start;
            current.points.push_back(device(cursor));
            break;
        }
    }
    if (current.points.size() >= 2)
        contours.push_back(current);
    return contours;
}

void Canvas::fillRect(const Rect& rect, Color color)
{
    Path path;
    path.addRect(rect);
    fillPath(path, color);
}

void Canvas::fillRect(const Rect& rect, const LinearGradient& gradient)
{
    Path path;
    path.addRect(rect);
    fillPath(path, gradient);
}

void Canvas::fillPath(const Path& path, Color color, FillRule rule)
{
    fillContours(flatten(path), rule, color, nullptr, nullptr);
}

void Canvas::fillPath(const Path& path, const LinearGradient& gradient, FillRule rule)
{
    LinearGradient local = gradient;
    const double units = deviceUnits();
    local.from = m_ctm.apply(local.from);
    local.to = m_ctm.apply(local.to);
    local.from = {local.from.x * units, local.from.y * units};
    local.to = {local.to.x * units, local.to.y * units};
    fillContours(flatten(path), rule, Color::transparent(), &local, nullptr);
}

void Canvas::fillPath(const Path& path, const RadialGradient& gradient, FillRule rule)
{
    RadialGradient local = gradient;
    const double units = deviceUnits();
    const Point center = m_ctm.apply(local.center);
    const double scale = std::sqrt(std::abs(m_ctm.determinant()));
    local.center = {center.x * units, center.y * units};
    local.radius = std::max(1e-6, local.radius * scale * units);
    fillContours(flatten(path), rule, Color::transparent(), nullptr, &local);
}

void Canvas::fillContours(const std::vector<Contour>& contours, FillRule rule, Color color,
                          const LinearGradient* linear, const RadialGradient* radial)
{
    if (contours.empty())
        return;

    double minY = 1e300, maxY = -1e300;
    for (const Contour& contour : contours) {
        for (const Point& p : contour.points) {
            minY = std::min(minY, p.y);
            maxY = std::max(maxY, p.y);
        }
    }
    const int y0 = std::clamp(int(std::floor(minY)), 0, m_bufferHeight);
    const int y1 = std::clamp(int(std::ceil(maxY)), 0, m_bufferHeight);
    if (y0 >= y1)
        return;

    std::vector<std::pair<double, int>> intersections;
    intersections.reserve(64);

    for (int y = y0; y < y1; y++) {
        const double scan = y + 0.5;
        intersections.clear();
        for (const Contour& contour : contours) {
            const std::size_t count = contour.points.size();
            if (count < 2)
                continue;
            for (std::size_t i = 0; i < count; i++) {
                const Point& a = contour.points[i];
                const Point& b = contour.points[(i + 1) % count];
                if ((a.y <= scan && b.y > scan) || (b.y <= scan && a.y > scan)) {
                    const double t = (scan - a.y) / (b.y - a.y);
                    intersections.emplace_back(a.x + t * (b.x - a.x), b.y > a.y ? 1 : -1);
                }
            }
        }
        if (intersections.empty())
            continue;
        std::sort(intersections.begin(), intersections.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });

        if (rule == FillRule::EvenOdd) {
            for (std::size_t i = 0; i + 1 < intersections.size(); i += 2) {
                fillSpan(y, int(std::ceil(intersections[i].first - 0.5)),
                         int(std::floor(intersections[i + 1].first - 0.5)), color, linear, radial);
            }
        } else {
            int winding = 0;
            for (std::size_t i = 0; i < intersections.size(); i++) {
                winding += intersections[i].second;
                if (winding != 0 && i + 1 < intersections.size()) {
                    fillSpan(y, int(std::ceil(intersections[i].first - 0.5)),
                             int(std::floor(intersections[i + 1].first - 0.5)), color, linear, radial);
                }
            }
        }
    }
}

void Canvas::fillSpan(int y, int x0, int x1, Color color, const LinearGradient* linear,
                      const RadialGradient* radial)
{
    x0 = std::clamp(x0, 0, m_bufferWidth);
    x1 = std::clamp(x1, -1, m_bufferWidth - 1);
    for (int x = x0; x <= x1; x++) {
        const double coverage = m_clip->v[std::size_t(y) * m_bufferWidth + x] / 255.0;
        if (coverage <= 0)
            continue;
        Color sample = color;
        if (linear) {
            const double dx = linear->to.x - linear->from.x;
            const double dy = linear->to.y - linear->from.y;
            const double length = dx * dx + dy * dy;
            const double t = length <= 1e-12
                                 ? 0.0
                                 : ((x + 0.5 - linear->from.x) * dx + (y + 0.5 - linear->from.y) * dy) /
                                       length;
            sample = linear->at(t);
        } else if (radial) {
            const double dx = x + 0.5 - radial->center.x;
            const double dy = y + 0.5 - radial->center.y;
            sample = radial->at(std::sqrt(dx * dx + dy * dy) / radial->radius);
        }
        blendPixel(x, y, sample, coverage);
    }
}

void Canvas::blendPixel(int x, int y, Color source, double coverage)
{
    if (x < 0 || y < 0 || x >= m_bufferWidth || y >= m_bufferHeight)
        return;
    std::uint8_t* destination = m_pixels.data() + (std::size_t(y) * m_bufferWidth + x) * 4;
    const double sourceAlpha = (source.a / 255.0) * coverage * m_alpha;
    if (sourceAlpha <= 0)
        return;
    const double destinationAlpha = destination[3] / 255.0;
    const double outAlpha = sourceAlpha + destinationAlpha * (1 - sourceAlpha);
    if (outAlpha <= 0)
        return;
    destination[0] = clampByte((source.r * sourceAlpha +
                                destination[0] * destinationAlpha * (1 - sourceAlpha)) /
                               outAlpha);
    destination[1] = clampByte((source.g * sourceAlpha +
                                destination[1] * destinationAlpha * (1 - sourceAlpha)) /
                               outAlpha);
    destination[2] = clampByte((source.b * sourceAlpha +
                                destination[2] * destinationAlpha * (1 - sourceAlpha)) /
                               outAlpha);
    destination[3] = clampByte(outAlpha * 255.0);
}

void Canvas::strokePath(const Path& path, Color color, double width, LineCap cap, LineJoin join)
{
    (void)cap;
    (void)join;
    const std::vector<Contour> contours = flatten(path);
    if (contours.empty())
        return;

    const double units = deviceUnits();
    const double scale = std::sqrt(std::abs(m_ctm.determinant()));
    const double lineWidth = std::max(0.5, width * scale * units);
    const double half = lineWidth / 2;
    const double halfSquared = half * half;

    double minX = 1e300, minY = 1e300, maxX = -1e300, maxY = -1e300;
    for (const Contour& contour : contours) {
        for (const Point& p : contour.points) {
            minX = std::min(minX, p.x);
            minY = std::min(minY, p.y);
            maxX = std::max(maxX, p.x);
            maxY = std::max(maxY, p.y);
        }
    }
    const int x0 = std::clamp(int(std::floor(minX - half - 1)), 0, m_bufferWidth);
    const int y0 = std::clamp(int(std::floor(minY - half - 1)), 0, m_bufferHeight);
    const int x1 = std::clamp(int(std::ceil(maxX + half + 1)), 0, m_bufferWidth);
    const int y1 = std::clamp(int(std::ceil(maxY + half + 1)), 0, m_bufferHeight);

    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            const double clip = m_clip->v[std::size_t(y) * m_bufferWidth + x] / 255.0;
            if (clip <= 0)
                continue;
            const Point sample = {x + 0.5, y + 0.5};
            double best = 1e300;
            for (const Contour& contour : contours) {
                const std::size_t count = contour.points.size();
                const std::size_t edges = contour.closed ? count : (count > 1 ? count - 1 : 0);
                for (std::size_t i = 0; i < edges; i++) {
                    best = std::min(best, pointDistanceSquared(sample, contour.points[i],
                                                                contour.points[(i + 1) % count]));
                    if (best <= halfSquared)
                        break;
                }
                if (best <= halfSquared)
                    break;
            }
            if (best <= halfSquared)
                blendPixel(x, y, color, clip);
        }
    }
}

std::shared_ptr<Canvas::Mask> Canvas::rasterizeMask(const Path& path, FillRule rule) const
{
    auto mask = makeMask();
    const std::vector<Contour> contours = flatten(path);
    if (contours.empty())
        return mask;

    double minY = 1e300, maxY = -1e300;
    for (const Contour& contour : contours) {
        for (const Point& p : contour.points) {
            minY = std::min(minY, p.y);
            maxY = std::max(maxY, p.y);
        }
    }
    const int y0 = std::clamp(int(std::floor(minY)), 0, m_bufferHeight);
    const int y1 = std::clamp(int(std::ceil(maxY)), 0, m_bufferHeight);
    std::vector<std::pair<double, int>> intersections;

    for (int y = y0; y < y1; y++) {
        const double scan = y + 0.5;
        intersections.clear();
        for (const Contour& contour : contours) {
            const std::size_t count = contour.points.size();
            if (count < 2)
                continue;
            for (std::size_t i = 0; i < count; i++) {
                const Point& a = contour.points[i];
                const Point& b = contour.points[(i + 1) % count];
                if ((a.y <= scan && b.y > scan) || (b.y <= scan && a.y > scan)) {
                    const double t = (scan - a.y) / (b.y - a.y);
                    intersections.emplace_back(a.x + t * (b.x - a.x), b.y > a.y ? 1 : -1);
                }
            }
        }
        if (intersections.empty())
            continue;
        std::sort(intersections.begin(), intersections.end(),
                  [](const auto& a, const auto& b) { return a.first < b.first; });
        const auto fill = [&](double left, double right) {
            const int xa = std::clamp(int(std::ceil(left - 0.5)), 0, m_bufferWidth);
            const int xb = std::clamp(int(std::floor(right - 0.5)), -1, m_bufferWidth - 1);
            std::uint8_t* row = mask->v.data() + std::size_t(y) * m_bufferWidth;
            for (int x = xa; x <= xb; x++)
                row[x] = 255;
        };
        if (rule == FillRule::EvenOdd) {
            for (std::size_t i = 0; i + 1 < intersections.size(); i += 2)
                fill(intersections[i].first, intersections[i + 1].first);
        } else {
            int winding = 0;
            for (std::size_t i = 0; i < intersections.size(); i++) {
                winding += intersections[i].second;
                if (winding != 0 && i + 1 < intersections.size())
                    fill(intersections[i].first, intersections[i + 1].first);
            }
        }
    }
    return mask;
}

void Canvas::clipPath(const Path& path, FillRule rule)
{
    intersectClip(rasterizeMask(path, rule));
}

void Canvas::drawText(std::string_view utf8, Point baseline, const TextFormat& format)
{
    if (utf8.empty())
        return;
    const double units = deviceUnits();
    const double matrixScale = std::sqrt(std::abs(m_ctm.determinant()));
    const int pixels = std::max(1, int(std::lround(format.size * matrixScale * units)));
    FT_Face face = faceFor(format.family.empty() ? "sans-serif" : format.family, pixels, format.bold,
                           format.italic);
    if (!face)
        return;
    FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(pixels));

    const Point originLogical = m_ctm.apply(baseline);
    const double originX = originLogical.x * units;
    const double originY = originLogical.y * units;
    double penX = 0;

    std::size_t at = 0;
    while (at < utf8.size()) {
        const std::uint32_t codepoint = nextUtf8(utf8, at);
        if (codepoint == '\n') {
            penX = 0;
            continue;
        }
        const FT_UInt glyph = FT_Get_Char_Index(face, codepoint);
        if (FT_Load_Char(face, codepoint, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) != 0)
            continue;
        const FT_Bitmap& bitmap = face->glyph->bitmap;
        if (bitmap.width > 0 && bitmap.rows > 0 && bitmap.buffer) {
            const int baseX = int(std::lround(originX + penX)) + face->glyph->bitmap_left;
            const int baseY = int(std::lround(originY)) - face->glyph->bitmap_top;
            for (unsigned row = 0; row < bitmap.rows; row++) {
                const int y = baseY + int(row);
                if (y < 0 || y >= m_bufferHeight)
                    continue;
                const unsigned char* sourceRow = bitmap.buffer + row * std::abs(bitmap.pitch);
                for (unsigned column = 0; column < bitmap.width; column++) {
                    const int x = baseX + int(column);
                    if (x < 0 || x >= m_bufferWidth)
                        continue;
                    const double coverage =
                        (sourceRow[column] / 255.0) * (m_clip->v[std::size_t(y) * m_bufferWidth + x] / 255.0);
                    if (coverage > 0)
                        blendPixel(x, y, format.color, coverage);
                }
            }
        }
        penX += face->glyph->advance.x / 64.0;
    }
}

void Canvas::drawImage(const Image& image, Rect source, Rect destination, double opacity)
{
    if (image.empty() || destination.empty() || opacity <= 0)
        return;

    const double units = deviceUnits();
    const Point corners[4] = {m_ctm.apply({destination.x, destination.y}),
                              m_ctm.apply({destination.right(), destination.y}),
                              m_ctm.apply({destination.x, destination.bottom()}),
                              m_ctm.apply({destination.right(), destination.bottom()})};
    double minX = 1e300, minY = 1e300, maxX = -1e300, maxY = -1e300;
    for (const Point& p : corners) {
        minX = std::min(minX, p.x * units);
        minY = std::min(minY, p.y * units);
        maxX = std::max(maxX, p.x * units);
        maxY = std::max(maxY, p.y * units);
    }
    const int x0 = std::clamp(int(std::floor(minX)), 0, m_bufferWidth);
    const int y0 = std::clamp(int(std::floor(minY)), 0, m_bufferHeight);
    const int x1 = std::clamp(int(std::ceil(maxX)), 0, m_bufferWidth);
    const int y1 = std::clamp(int(std::ceil(maxY)), 0, m_bufferHeight);
    const double width = maxX - minX;
    const double height = maxY - minY;
    if (width <= 0 || height <= 0)
        return;

    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            const double clip = m_clip->v[std::size_t(y) * m_bufferWidth + x] / 255.0;
            if (clip <= 0)
                continue;
            const double u = std::clamp((x + 0.5 - minX) / width, 0.0, 0.999999);
            const double v = std::clamp((y + 0.5 - minY) / height, 0.0, 0.999999);
            const double sx = source.x + u * source.width;
            const double sy = source.y + v * source.height;
            const int ix = std::clamp(int(sx), 0, image.width - 1);
            const int iy = std::clamp(int(sy), 0, image.height - 1);
            const std::size_t index = (std::size_t(iy) * image.width + ix) * 4;
            const Color sample{image.rgba[index], image.rgba[index + 1], image.rgba[index + 2],
                               image.rgba[index + 3]};
            blendPixel(x, y, sample, clip * opacity);
        }
    }
}

std::vector<std::uint8_t> Canvas::rgba() const
{
    const int outWidth = std::max(1, int(std::lround(m_width * m_scale)));
    const int outHeight = std::max(1, int(std::lround(m_height * m_scale)));
    std::vector<std::uint8_t> output(std::size_t(outWidth) * outHeight * 4, 0);

    for (int y = 0; y < outHeight; y++) {
        const int by0 = int(std::uint64_t(y) * m_bufferHeight / outHeight);
        const int by1 = std::max(by0 + 1, int(std::uint64_t(y + 1) * m_bufferHeight / outHeight));
        for (int x = 0; x < outWidth; x++) {
            const int bx0 = int(std::uint64_t(x) * m_bufferWidth / outWidth);
            const int bx1 = std::max(bx0 + 1, int(std::uint64_t(x + 1) * m_bufferWidth / outWidth));
            double r = 0, g = 0, b = 0, a = 0;
            int count = 0;
            for (int sy = by0; sy < by1 && sy < m_bufferHeight; sy++) {
                for (int sx = bx0; sx < bx1 && sx < m_bufferWidth; sx++) {
                    const std::uint8_t* pixel = m_pixels.data() + (std::size_t(sy) * m_bufferWidth + sx) * 4;
                    const double alpha = pixel[3];
                    r += pixel[0] * alpha;
                    g += pixel[1] * alpha;
                    b += pixel[2] * alpha;
                    a += alpha;
                    count++;
                }
            }
            const std::size_t at = (std::size_t(y) * outWidth + x) * 4;
            if (count == 0 || a <= 0)
                continue;
            output[at + 0] = clampByte(r / a);
            output[at + 1] = clampByte(g / a);
            output[at + 2] = clampByte(b / a);
            output[at + 3] = clampByte(a / count);
        }
    }
    return output;
}

std::uint64_t Canvas::hash() const
{
    const std::vector<std::uint8_t> pixels = rgba();
    std::uint64_t value = 1469598103934665603ull;
    for (const std::uint8_t byte : pixels) {
        value ^= byte;
        value *= 1099511628211ull;
    }
    return value;
}

bool Canvas::writePpm(const std::string& path) const
{
    const std::vector<std::uint8_t> pixels = rgba();
    const int outWidth = std::max(1, int(std::lround(m_width * m_scale)));
    const int outHeight = std::max(1, int(std::lround(m_height * m_scale)));
    std::ofstream file(path, std::ios::binary);
    if (!file)
        return false;
    file << "P6\n" << outWidth << ' ' << outHeight << "\n255\n";
    for (std::size_t i = 0; i < pixels.size(); i += 4)
        file.write(reinterpret_cast<const char*>(&pixels[i]), 3);
    return bool(file);
}

}  // namespace reef::mayo_renderer
