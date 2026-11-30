// SPDX-License-Identifier: GPL-3.0-only
//
// Routes the toolkit's Canvas2D calls made by the AppKit host through
// reef::mayo_renderer. The toolkit still owns the window, the event loop and
// the final blit; every content drawing operation is rasterized by the Mayo
// renderer into an RGBA buffer and handed to ui::Painter::drawImage once.
//
// Load with LD_PRELOAD before libcutefish-toolkit.so.1.

#include "ui/bitmap.h"
#include "ui/canvas_2d.h"
#include "ui/image.h"
#include "ui/painter.h"
#include "ui/text_layout.h"

#include "mayo_renderer/canvas.hpp"

#include <algorithm>
#include <cstdarg>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mayo = reef::mayo_renderer;

namespace {

// -- Diagnostics --------------------------------------------------------------

std::string diagnosticPath(const char* name)
{
    const char* directory = std::getenv("REEF_ARTIFACTS_DIR");
    return std::string(directory ? directory : "artifacts") + "/" + name;
}

void trace(const char* format, ...)
{
    static const bool enabled = std::getenv("MAYO_BRIDGE_TRACE") != nullptr;
    if (!enabled)
        return;
    va_list args;
    va_start(args, format);
    FILE* file = std::fopen(diagnosticPath("mayo-bridge-trace.log").c_str(), "a");
    if (file) {
        std::vfprintf(file, format, args);
        std::fclose(file);
    }
    va_end(args);
}

void dumpRgba(const std::vector<std::uint8_t>& rgba, int width, int height)
{
    static int count = 0;
    if (count >= 3)
        return;
    const std::string path = diagnosticPath("mayo-bridge-canvas" + std::to_string(count++) + ".ppm");
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file)
        return;
    std::fprintf(file, "P6\n%d %d\n255\n", width, height);
    for (std::size_t i = 0; i < std::size_t(width) * std::size_t(height) * 4; i += 4) {
        const unsigned a = rgba[i + 3];
        const auto overWhite = [a](std::uint8_t value) {
            return std::uint8_t((std::uint32_t(value) * a + 255u * (255u - a)) / 255u);
        };
        const unsigned char pixel[3] = {overWhite(rgba[i]), overWhite(rgba[i + 1]), overWhite(rgba[i + 2])};
        std::fwrite(pixel, 1, 3, file);
    }
    std::fclose(file);
}

// -- Conversions -------------------------------------------------------------

mayo::Rect toRect(const cutefish::ui::RectF& rect)
{
    return {rect.x, rect.y, rect.width, rect.height};
}

mayo::Color toColor(const cutefish::ui::ColorF& color)
{
    const auto byte = [](double value) {
        return std::uint8_t(std::clamp(std::lround(value * 255.0), 0L, 255L));
    };
    return {byte(color.red), byte(color.green), byte(color.blue), byte(color.alpha)};
}

mayo::Color toColor(const cutefish::ui::Color& color)
{
    return {color.r, color.g, color.b, color.a};
}

mayo::Matrix toMatrix(const cutefish::base::AffineTransform& transform)
{
    return {transform.m11(), transform.m12(), transform.m21(), transform.m22(), transform.dx(), transform.dy()};
}

mayo::Path toPath(const cutefish::ui::Path& path)
{
    mayo::Path result;
    mayo::Point firstControl;
    mayo::Point secondControl;
    int curvePoints = 0;
    for (const cutefish::ui::Path::Element& element : path.elements()) {
        const mayo::Point point{element.x, element.y};
        switch (element.type) {
        case cutefish::ui::Path::Element::Type::MoveTo:
            result.moveTo(point);
            curvePoints = 0;
            break;
        case cutefish::ui::Path::Element::Type::LineTo:
            result.lineTo(point);
            curvePoints = 0;
            break;
        case cutefish::ui::Path::Element::Type::CurveTo:
            firstControl = point;
            curvePoints = 1;
            break;
        case cutefish::ui::Path::Element::Type::CurveToData:
            if (curvePoints == 1) {
                secondControl = point;
                curvePoints = 2;
            } else if (curvePoints == 2) {
                result.cubicTo(firstControl, secondControl, point);
                curvePoints = 0;
            } else {
                result.lineTo(point);
            }
            break;
        }
    }
    // A close is a line to the subpath's start in the toolkit's element list.
    return result;
}

mayo::FillRule fillRuleOf(const cutefish::ui::Path& path)
{
    return path.fillRule() == cutefish::ui::Path::FillRule::EvenOdd ? mayo::FillRule::EvenOdd
                                                                   : mayo::FillRule::NonZero;
}

mayo::LineCap lineCapOf(cutefish::ui::LineCap cap)
{
    switch (cap) {
    case cutefish::ui::LineCap::Round:
        return mayo::LineCap::Round;
    case cutefish::ui::LineCap::Square:
        return mayo::LineCap::Square;
    case cutefish::ui::LineCap::Butt:
        break;
    }
    return mayo::LineCap::Butt;
}

mayo::LineJoin lineJoinOf(cutefish::ui::LineJoin join)
{
    switch (join) {
    case cutefish::ui::LineJoin::Round:
        return mayo::LineJoin::Round;
    case cutefish::ui::LineJoin::Bevel:
        return mayo::LineJoin::Bevel;
    case cutefish::ui::LineJoin::Miter:
        break;
    }
    return mayo::LineJoin::Miter;
}

mayo::Image imageOf(const cutefish::ui::Bitmap& bitmap)
{
    mayo::Image image;
    if (bitmap.isNull())
        return image;
    image.width = bitmap.width();
    image.height = bitmap.height();
    image.rgba.resize(std::size_t(image.width) * std::size_t(image.height) * 4);
    for (int y = 0; y < image.height; y++) {
        for (int x = 0; x < image.width; x++) {
            const std::uint32_t argb = bitmap.pixel(x, y);
            const unsigned alpha = (argb >> 24) & 0xff;
            const std::size_t at = (std::size_t(y) * image.width + x) * 4;
            const auto unscale = [alpha](std::uint32_t value) {
                return std::uint8_t(alpha == 0 ? 0 : std::min(255u, value * 255u / alpha));
            };
            image.rgba[at + 0] = unscale((argb >> 16) & 0xff);
            image.rgba[at + 1] = unscale((argb >> 8) & 0xff);
            image.rgba[at + 2] = unscale(argb & 0xff);
            image.rgba[at + 3] = std::uint8_t(alpha);
        }
    }
    return image;
}

cutefish::ui::Image imageOf(const std::vector<std::uint8_t>& rgba, int width, int height)
{
    cutefish::ui::Image image(width, height);
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            const std::size_t at = (std::size_t(y) * width + x) * 4;
            image.setPixel(x, y,
                           cutefish::ui::Color::fromArgb(std::uint32_t(rgba[at + 3]) << 24
                               | std::uint32_t(rgba[at + 0]) << 16 | std::uint32_t(rgba[at + 1]) << 8
                               | std::uint32_t(rgba[at + 2])));
        }
    }
    return image;
}

// -- The style information the toolkit's TextLayout keeps private ------------

struct LayoutInfo
{
    std::string text;
    cutefish::ui::FontSpec font;
    double tabStop = 0;
    std::vector<cutefish::ui::TextFormatRange> formats;
    cutefish::ui::Color defaultColor = cutefish::ui::Color::rgb(0x000000);

    const cutefish::ui::TextFormatRange* formatAt(std::size_t offset) const
    {
        const cutefish::ui::TextFormatRange* found = nullptr;
        for (const cutefish::ui::TextFormatRange& range : formats) {
            if (offset >= range.start && offset < range.start + range.length)
                found = &range;
        }
        return found;
    }
};

std::mutex& layoutMutex()
{
    static std::mutex mutex;
    return mutex;
}

std::unordered_map<const cutefish::ui::TextLayout*, LayoutInfo>& layouts()
{
    static std::unordered_map<const cutefish::ui::TextLayout*, LayoutInfo> map;
    return map;
}

LayoutInfo infoFor(const cutefish::ui::TextLayout* layout)
{
    std::lock_guard<std::mutex> guard(layoutMutex());
    const auto found = layouts().find(layout);
    return found == layouts().end() ? LayoutInfo{} : found->second;
}

template <typename Function>
Function nextSymbol(const char* name)
{
    return reinterpret_cast<Function>(dlsym(RTLD_NEXT, name));
}

// Tabs are rare in CotEditor's text, and the renderer's text is single-line.
std::string expandTabs(const std::string& text, double tabStop)
{
    const int spaces = tabStop > 0 ? std::clamp(int(std::lround(tabStop / 6.0)), 1, 16) : 4;
    std::string result;
    for (const char ch : text) {
        if (ch == '\t')
            result.append(std::size_t(spaces), ' ');
        else
            result.push_back(ch);
    }
    return result;
}

}  // namespace

struct cutefish::ui::Canvas2D::Owned
{
    Painter* painter = nullptr;
    Bitmap* bitmap = nullptr;
    std::unique_ptr<mayo::Canvas> canvas;
    RectF bounds;
    double scale = 1;
    mayo::Matrix base;
};

namespace {

template <typename Owned>
void applyState(Owned* owned, const cutefish::base::AffineTransform& transform, double alpha)
{
    if (!owned || !owned->canvas)
        return;
    owned->canvas->setTransform(owned->base * toMatrix(transform));
    owned->canvas->setGlobalAlpha(alpha);
}

}  // namespace

namespace cutefish::ui {

// -- TextLayout: remember what the host asks the toolkit to lay out ----------

void TextLayout::setText(std::string text)
{
    using Function = void (*)(TextLayout*, std::string);
    static const Function real = nextSymbol<Function>("_ZN8cutefish2ui10TextLayout7setTextENSt7__cxx1112basic_stringIcSt11char_traitsIcESaIcEEE");
    if (real)
        real(this, std::move(text));
    std::lock_guard<std::mutex> guard(layoutMutex());
    layouts()[this].text = std::move(text);
}

void TextLayout::setFont(const FontSpec& font)
{
    using Function = void (*)(TextLayout*, const FontSpec&);
    static const Function real = nextSymbol<Function>("_ZN8cutefish2ui10TextLayout7setFontERKNS0_8FontSpecE");
    if (real)
        real(this, font);
    std::lock_guard<std::mutex> guard(layoutMutex());
    layouts()[this].font = font;
}

void TextLayout::setTabStopDistance(double distance)
{
    using Function = void (*)(TextLayout*, double);
    static const Function real = nextSymbol<Function>("_ZN8cutefish2ui10TextLayout18setTabStopDistanceEd");
    if (real)
        real(this, distance);
    std::lock_guard<std::mutex> guard(layoutMutex());
    layouts()[this].tabStop = distance;
}

void TextLayout::setFormats(std::vector<TextFormatRange> formats)
{
    using Function = void (*)(TextLayout*, std::vector<TextFormatRange>);
    static const Function real = nextSymbol<Function>("_ZN8cutefish2ui10TextLayout10setFormatsESt6vectorINS0_15TextFormatRangeESaIS3_EE");
    if (real)
        real(this, formats);
    std::lock_guard<std::mutex> guard(layoutMutex());
    layouts()[this].formats = std::move(formats);
}

void TextLayout::setDefaultColor(Color color)
{
    using Function = void (*)(TextLayout*, Color);
    static const Function real = nextSymbol<Function>("_ZN8cutefish2ui10TextLayout15setDefaultColorENS0_5ColorE");
    if (real)
        real(this, color);
    std::lock_guard<std::mutex> guard(layoutMutex());
    layouts()[this].defaultColor = color;
}

// -- Canvas2D ----------------------------------------------------------------

Canvas2D::Canvas2D(Painter& painter)
    : m_canvas(painter.canvas() ? painter.canvas() : reinterpret_cast<SkCanvas*>(1))
    , m_owned(std::make_unique<Owned>())
    , m_baseScale(painter.scale())
{
    Owned* owned = m_owned.get();
    owned->painter = &painter;
    owned->scale = painter.scale() > 0 ? painter.scale() : 1;

    std::vector<RectF> parts = painter.clipRects();
    RectF bounds = parts.empty() ? RectF{0, 0, 1, 1} : parts.front();
    for (const RectF& part : parts) {
        const double right = std::max(bounds.right(), part.right());
        const double bottom = std::max(bounds.bottom(), part.bottom());
        bounds.x = std::min(bounds.x, part.x);
        bounds.y = std::min(bounds.y, part.y);
        bounds.width = right - bounds.x;
        bounds.height = bottom - bounds.y;
    }
    owned->bounds = bounds;

    const int width = std::clamp(int(std::ceil(bounds.width * owned->scale)), 1, 8192);
    const int height = std::clamp(int(std::ceil(bounds.height * owned->scale)), 1, 8192);
    owned->canvas = std::make_unique<mayo::Canvas>(width, height, 1.0, 1);
    owned->base = mayo::Matrix::scaling(owned->scale, owned->scale)
        * mayo::Matrix::translation((painter.offset().x - bounds.x) * owned->scale,
                                    (painter.offset().y - bounds.y) * owned->scale);

    m_state.alpha = painter.opacity();
    m_initialSaveCount = 0;
    trace("ctor-painter bounds %g %g %g %g scale %g offset %g %g buffer %dx%d\n",
          bounds.x, bounds.y, bounds.width, bounds.height, owned->scale,
          painter.offset().x, painter.offset().y, width, height);
}

Canvas2D::Canvas2D(Bitmap& bitmap)
    : m_canvas(reinterpret_cast<SkCanvas*>(1))
    , m_owned(std::make_unique<Owned>())
{
    Owned* owned = m_owned.get();
    owned->bitmap = &bitmap;
    owned->scale = 1;
    owned->bounds = RectF{0, 0, double(bitmap.width()), double(bitmap.height())};
    const int width = std::clamp(bitmap.width(), 1, 8192);
    const int height = std::clamp(bitmap.height(), 1, 8192);
    owned->canvas = std::make_unique<mayo::Canvas>(width, height, 1.0, 1);
    trace("ctor-bitmap %dx%d format %d\n", bitmap.width(), bitmap.height(), int(bitmap.format()));
}

Canvas2D::~Canvas2D()
{
    Owned* owned = m_owned.get();
    if (!owned || !owned->canvas)
        return;
    trace("dtor painter=%d bitmap=%d canvas=%dx%d clip %g %g %g %g\n",
          int(owned->painter != nullptr), int(owned->bitmap != nullptr),
          owned->canvas->width(), owned->canvas->height(),
          owned->bounds.x, owned->bounds.y, owned->bounds.width, owned->bounds.height);
    if (owned->bitmap) {
        Bitmap& bitmap = *owned->bitmap;
        if (bitmap.isNull())
            return;
        // Write through the bitmap's existing pixels. Bitmap::setPixel() would
        // detach a wrapped bitmap and lose the caller's buffer, which is what
        // gcCreateForPixels() hands us.
        uint8_t* const base = const_cast<uint8_t*>(bitmap.constBits());
        if (!base)
            return;
        const std::vector<std::uint8_t> rgba = owned->canvas->rgba();
        for (int y = 0; y < bitmap.height(); y++) {
            uint8_t* row = base + std::size_t(y) * bitmap.stride();
            for (int x = 0; x < bitmap.width(); x++) {
                const std::size_t at = (std::size_t(y) * owned->canvas->width() + x) * 4;
                const unsigned alpha = rgba[at + 3];
                const auto channel = [alpha](std::uint8_t value) {
                    return std::uint8_t(std::min(255u, std::uint32_t(value) * alpha / 255u));
                };
                switch (bitmap.format()) {
                case Bitmap::Format::Argb32Premultiplied: {
                    const std::uint32_t argb = std::uint32_t(alpha) << 24
                        | std::uint32_t(channel(rgba[at + 0])) << 16
                        | std::uint32_t(channel(rgba[at + 1])) << 8
                        | std::uint32_t(channel(rgba[at + 2]));
                    std::memcpy(row + std::size_t(x) * 4, &argb, 4);
                    break;
                }
                case Bitmap::Format::Rgba8888Premultiplied:
                    row[x * 4 + 0] = channel(rgba[at + 0]);
                    row[x * 4 + 1] = channel(rgba[at + 1]);
                    row[x * 4 + 2] = channel(rgba[at + 2]);
                    row[x * 4 + 3] = std::uint8_t(alpha);
                    break;
                case Bitmap::Format::Alpha8:
                    row[x] = std::uint8_t(alpha);
                    break;
                }
            }
        }
    } else if (owned->painter) {
        const int width = owned->canvas->width();
        const int height = owned->canvas->height();
        const std::vector<std::uint8_t> rgba = owned->canvas->rgba();
        if (std::getenv("MAYO_BRIDGE_TRACE"))
            dumpRgba(rgba, width, height);
        owned->painter->drawImage(imageOf(rgba, width, height), owned->bounds);
    }
}

void Canvas2D::save()
{
    m_saved.push_back(m_state);
    m_state.groups = 0;
    if (m_owned && m_owned->canvas)
        m_owned->canvas->save();
}

void Canvas2D::restore()
{
    if (m_saved.empty())
        return;
    while (m_state.groups > 0)
        endGroup();
    m_state = m_saved.back();
    m_saved.pop_back();
    if (m_owned && m_owned->canvas)
        m_owned->canvas->restore();
}

void Canvas2D::setTransform(const base::AffineTransform& transform)
{
    m_state.transform = transform;
}

void Canvas2D::concat(const base::AffineTransform& transform)
{
    m_state.transform = transform * m_state.transform;
}

double Canvas2D::deviceScale() const
{
    return m_baseScale * std::sqrt(std::abs(m_state.transform.determinant()));
}

void Canvas2D::clipToRect(const RectF& rect)
{
    applyState(m_owned.get(), m_state.transform, m_state.alpha);
    if (m_owned && m_owned->canvas)
        m_owned->canvas->clipRect(toRect(rect));
}

void Canvas2D::clipToPath(const Path& path)
{
    applyState(m_owned.get(), m_state.transform, m_state.alpha);
    if (m_owned && m_owned->canvas)
        m_owned->canvas->clipPath(toPath(path), fillRuleOf(path));
}

void Canvas2D::clipToBitmap(const Bitmap& bitmap, const RectF& rect, bool)
{
    // The mask's alpha could be used; the rect is the part that matters most.
    if (bitmap.isNull())
        return;
    clipToRect(rect);
}

void Canvas2D::clipToBitmap(const RetainedBitmap&, const RectF& rect, bool)
{
    clipToRect(rect);
}

RectF Canvas2D::clipBounds() const
{
    const Owned* owned = m_owned.get();
    if (!owned)
        return {};
    const base::AffineTransform inverse = m_state.transform.inverted();
    double minX = 1e300, minY = 1e300, maxX = -1e300, maxY = -1e300;
    const double xs[2] = {owned->bounds.x, owned->bounds.right()};
    const double ys[2] = {owned->bounds.y, owned->bounds.bottom()};
    for (const double x : xs) {
        for (const double y : ys) {
            double mappedX = 0, mappedY = 0;
            inverse.map(x, y, &mappedX, &mappedY);
            minX = std::min(minX, mappedX);
            minY = std::min(minY, mappedY);
            maxX = std::max(maxX, mappedX);
            maxY = std::max(maxY, mappedY);
        }
    }
    return {minX, minY, maxX - minX, maxY - minY};
}

void Canvas2D::setLineDash(std::vector<double> lengths, double offset)
{
    m_state.dashOffset = offset;
    m_state.dashes = std::move(lengths);
}

void Canvas2D::setShadow(PointF offset, double blur, const ColorF& color)
{
    m_state.shadowOffset = offset;
    m_state.shadowBlur = blur;
    m_state.shadowColor = color;
}

void Canvas2D::fillPath(const Path& path)
{
    applyState(m_owned.get(), m_state.transform, m_state.alpha);
    if (m_owned && m_owned->canvas)
        m_owned->canvas->fillPath(toPath(path), toColor(m_state.fill), fillRuleOf(path));
}

void Canvas2D::strokePath(const Path& path)
{
    applyState(m_owned.get(), m_state.transform, m_state.alpha);
    if (m_owned && m_owned->canvas) {
        m_owned->canvas->strokePath(toPath(path), toColor(m_state.stroke), m_state.lineWidth,
                                    lineCapOf(m_state.lineCap), lineJoinOf(m_state.lineJoin));
    }
}

void Canvas2D::fillRect(const RectF& rect)
{
    trace("fillRect %g %g %g %g alpha %g\n", rect.x, rect.y, rect.width, rect.height, m_state.alpha);
    applyState(m_owned.get(), m_state.transform, m_state.alpha);
    if (m_owned && m_owned->canvas)
        m_owned->canvas->fillRect(toRect(rect), toColor(m_state.fill));
}

void Canvas2D::strokeRect(const RectF& rect)
{
    Path path;
    path.addRect(rect);
    strokePath(path);
}

void Canvas2D::clearRect(const RectF& rect)
{
    applyState(m_owned.get(), m_state.transform, m_state.alpha);
    if (m_owned && m_owned->canvas)
        m_owned->canvas->clearRect(toRect(rect));
}

void Canvas2D::fillLinearGradient(const std::vector<GradientStopF>& stops, PointF start, PointF end, bool, bool)
{
    applyState(m_owned.get(), m_state.transform, m_state.alpha);
    if (!m_owned || !m_owned->canvas)
        return;
    mayo::LinearGradient gradient;
    gradient.from = {start.x, start.y};
    gradient.to = {end.x, end.y};
    for (const GradientStopF& stop : stops)
        gradient.stops.push_back({stop.offset, toColor(stop.color)});
    // fillPath with no path fills the clip in the toolkit; a rectangle of the
    // clip is the useful case for the host's gradient fills.
    m_owned->canvas->fillRect(toRect(clipBounds()), gradient);
}

void Canvas2D::fillRadialGradient(const std::vector<GradientStopF>& stops, PointF startCentre, double startRadius,
                                  PointF endCentre, double endRadius, bool, bool)
{
    applyState(m_owned.get(), m_state.transform, m_state.alpha);
    if (!m_owned || !m_owned->canvas)
        return;
    mayo::RadialGradient gradient;
    gradient.center = {endCentre.x, endCentre.y};
    gradient.radius = endRadius > 0 ? endRadius : startRadius;
    for (const GradientStopF& stop : stops)
        gradient.stops.push_back({stop.offset, toColor(stop.color)});
    mayo::Path path;
    path.addRect(toRect(clipBounds()));
    m_owned->canvas->fillPath(path, gradient);
    (void)startCentre;
}

void Canvas2D::drawBitmap(const Bitmap& bitmap, const RectF& rect, bool mirrored)
{
    applyState(m_owned.get(), m_state.transform, m_state.alpha);
    if (!m_owned || !m_owned->canvas || bitmap.isNull())
        return;
    mayo::Image image = imageOf(bitmap);
    mayo::Rect source{0, 0, 1, 1};
    if (mirrored)
        source.x = 1;
    m_owned->canvas->drawImage(image, source, toRect(rect), m_state.alpha);
}

void Canvas2D::drawBitmap(const RetainedBitmap&, const RectF&, bool)
{
    // The retained pixels live in the toolkit's private handle. The renderer
    // keeps a one-frame copy for the host's bitmap-backed canvases instead.
}

bool Canvas2D::drawDmaBufImage(const DmaBufImage&, const RectF&, bool)
{
    return false;
}

void Canvas2D::blurBackdrop(const Path&, double, double)
{
    // No backdrop source behind the offscreen buffer; leave the pixels as is.
}

void Canvas2D::blurBackdrop(const Path& path, double radius)
{
    blurBackdrop(path, radius, 1);
}

void Canvas2D::beginGroup()
{
    m_state.groups++;
    if (m_owned && m_owned->canvas)
        m_owned->canvas->save();
}

void Canvas2D::endGroup()
{
    if (m_state.groups <= 0)
        return;
    m_state.groups--;
    if (m_owned && m_owned->canvas)
        m_owned->canvas->restore();
}

void Canvas2D::drawText(TextLayout& layout, PointF origin)
{
    trace("drawText lines=%d at %g %g\n", layout.lineCount(), origin.x, origin.y);
    if (!m_owned || !m_owned->canvas)
        return;
    const LayoutInfo info = infoFor(&layout);
    const std::string text = layout.text();
    applyState(m_owned.get(), m_state.transform, m_state.alpha);

    for (int index = 0; index < layout.lineCount(); index++) {
        const TextLayout::Line& line = layout.lineAt(index);
        const std::size_t end = std::min(text.size(), line.textStart + line.textLength);
        std::size_t at = std::min(text.size(), line.textStart);
        while (at < end) {
            const TextFormatRange* range = info.formatAt(at);
            std::size_t next = end;
            for (const TextFormatRange& candidate : info.formats) {
                if (candidate.start > at && candidate.start < next)
                    next = candidate.start;
            }
            const double fromX = layout.cursorToX(index, at);
            const double toX = layout.cursorToX(index, next);
            const double baseline = origin.y + line.position.y + line.ascent;

            mayo::TextFormat format;
            format.family = info.font.family;
            format.size = info.font.pointSize;
            format.bold = info.font.bold || (range && range->bold);
            format.italic = info.font.italic || (range && range->italic);
            const cutefish::ui::Color color = range && range->color ? *range->color : info.defaultColor;
            format.color = toColor(color);
            format.color.a = std::uint8_t(std::lround(format.color.a * m_state.alpha));

            m_owned->canvas->drawText(expandTabs(text.substr(at, next - at), info.tabStop),
                                      {origin.x + fromX, baseline}, format);
            if (range && range->underline && toX > fromX) {
                Path underline;
                underline.moveTo({origin.x + fromX, baseline + 2});
                underline.lineTo({origin.x + toX, baseline + 2});
                mayo::Color lineColor = toColor(color);
                lineColor.a = format.color.a;
                m_owned->canvas->strokePath(toPath(underline), lineColor, 1, mayo::LineCap::Butt,
                                            mayo::LineJoin::Miter);
            }
            at = next;
        }
    }
}

}  // namespace cutefish::ui
