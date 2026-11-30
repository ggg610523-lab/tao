// SPDX-License-Identifier: GPL-3.0-only
//
// The drawing core reef's host needs and mayo::Painter does not provide:
// arbitrary paths, stroke, transforms, path clipping, gradients, text and
// images. It rasterizes into an RGBA8 buffer which Mayonnaise presents as an
// ImageData. Mayonnaise owns the window, input and GPU upload.

#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace reef::mayo_renderer {

struct Color {
    std::uint8_t r = 0, g = 0, b = 0, a = 255;

    static constexpr Color rgb(std::uint8_t red, std::uint8_t green, std::uint8_t blue,
                               std::uint8_t alpha = 255) {
        return {red, green, blue, alpha};
    }
    static constexpr Color hex(std::uint32_t value, std::uint8_t alpha = 255) {
        return {std::uint8_t((value >> 16) & 0xff), std::uint8_t((value >> 8) & 0xff),
                std::uint8_t(value & 0xff), alpha};
    }
    static constexpr Color white(std::uint8_t alpha = 255) { return {255, 255, 255, alpha}; }
    static constexpr Color black(std::uint8_t alpha = 255) { return {0, 0, 0, alpha}; }
    static constexpr Color transparent() { return {0, 0, 0, 0}; }
};

struct Point {
    double x = 0;
    double y = 0;
};

struct Rect {
    double x = 0, y = 0, width = 0, height = 0;

    [[nodiscard]] double left() const { return x; }
    [[nodiscard]] double top() const { return y; }
    [[nodiscard]] double right() const { return x + width; }
    [[nodiscard]] double bottom() const { return y + height; }
    [[nodiscard]] Point center() const { return {x + width / 2, y + height / 2}; }
    [[nodiscard]] bool empty() const { return width <= 0 || height <= 0; }
};

// A 2x3 affine transform: x' = a*x + c*y + e, y' = b*x + d*y + f.
struct Matrix {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;

    static Matrix translation(double x, double y) { return {1, 0, 0, 1, x, y}; }
    static Matrix scaling(double x, double y) { return {x, 0, 0, y, 0, 0}; }
    static Matrix rotation(double degrees);

    [[nodiscard]] Point apply(Point p) const { return {a * p.x + c * p.y + e, b * p.x + d * p.y + f}; }
    [[nodiscard]] double determinant() const { return a * d - b * c; }

    // this * other: other is applied first.
    [[nodiscard]] Matrix operator*(const Matrix& other) const {
        return {a * other.a + c * other.b,       b * other.a + d * other.b,
                a * other.c + c * other.d,       b * other.c + d * other.d,
                a * other.e + c * other.f + e,   b * other.e + d * other.f + f};
    }
};

enum class FillRule { NonZero, EvenOdd };
enum class LineCap { Butt, Round, Square };
enum class LineJoin { Miter, Round, Bevel };

struct GradientStop {
    double offset = 0;
    Color color;
};

struct LinearGradient {
    Point from, to;
    std::vector<GradientStop> stops;

    [[nodiscard]] Color at(double t) const;
};

struct RadialGradient {
    Point center;
    double radius = 1;
    std::vector<GradientStop> stops;

    [[nodiscard]] Color at(double t) const;
};

struct TextFormat {
    std::string family = "sans-serif";
    double size = 16;
    bool bold = false;
    bool italic = false;
    Color color = Color::black();
};

// A flattened-at-draw-time path: move/line/quadratic/cubic/close.
class Path {
public:
    enum class Type { Move, Line, Quad, Cubic, Close };

    struct Command {
        Type type = Type::Move;
        Point p[3];
    };

    void moveTo(Point p) { m_commands.push_back({Type::Move, {p, {}, {}}}); }
    void lineTo(Point p) { m_commands.push_back({Type::Line, {p, {}, {}}}); }
    void quadTo(Point control, Point end) { m_commands.push_back({Type::Quad, {control, end, {}}}); }
    void cubicTo(Point c1, Point c2, Point end) { m_commands.push_back({Type::Cubic, {c1, c2, end}}); }
    void close() { m_commands.push_back({Type::Close, {{}, {}, {}}}); }

    void addRect(const Rect& rect);
    void addRoundedRect(const Rect& rect, double radius);

    [[nodiscard]] const std::vector<Command>& commands() const { return m_commands; }

private:
    std::vector<Command> m_commands;
};

// Straight-alpha RGBA8, top row first.
struct Image {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgba;

    [[nodiscard]] bool empty() const { return width <= 0 || height <= 0 || rgba.empty(); }
    static Image checkerboard(int width, int height, int cell = 16);
};

class Canvas {
public:
    Canvas(int width, int height, double deviceScale = 1, int supersample = 4);
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    [[nodiscard]] int width() const { return m_width; }
    [[nodiscard]] int height() const { return m_height; }
    [[nodiscard]] double deviceScale() const { return m_scale; }

    void clear(Color color);
    // Makes the rect transparent, whatever composite mode or alpha is set.
    void clearRect(const Rect& rect);

    void save();
    void restore();
    void translate(double x, double y);
    void scale(double x, double y);
    void rotate(double degrees);
    void concat(const Matrix& matrix);
    void setTransform(const Matrix& matrix) { m_ctm = matrix; }
    [[nodiscard]] Matrix transform() const { return m_ctm; }
    void setGlobalAlpha(double alpha);
    [[nodiscard]] double globalAlpha() const { return m_alpha; }

    void clipRect(const Rect& rect);
    void clipPath(const Path& path, FillRule rule = FillRule::NonZero);

    void fillRect(const Rect& rect, Color color);
    void fillRect(const Rect& rect, const LinearGradient& gradient);
    void fillPath(const Path& path, Color color, FillRule rule = FillRule::NonZero);
    void fillPath(const Path& path, const LinearGradient& gradient, FillRule rule = FillRule::NonZero);
    void fillPath(const Path& path, const RadialGradient& gradient, FillRule rule = FillRule::NonZero);
    void strokePath(const Path& path, Color color, double width, LineCap cap = LineCap::Round,
                    LineJoin join = LineJoin::Round);

    // Single-line text with FreeType; no shaping (the same limitation as
    // mayo::Painter's text). `baseline` is in user coordinates.
    void drawText(std::string_view utf8, Point baseline, const TextFormat& format);

    // Stretches `source` (pixels) into `destination` (user coordinates).
    void drawImage(const Image& image, Rect source, Rect destination, double opacity = 1);

    // The final image, downsampled from the supersampled buffer.
    [[nodiscard]] std::vector<std::uint8_t> rgba() const;
    [[nodiscard]] std::uint64_t hash() const;
    bool writePpm(const std::string& path) const;

private:
    struct Mask;
    struct State {
        Matrix ctm;
        double alpha;
        std::shared_ptr<Mask> clip;
    };
    struct Contour {
        std::vector<Point> points;
        bool closed = false;
    };

    [[nodiscard]] std::vector<Contour> flatten(const Path& path) const;
    [[nodiscard]] std::shared_ptr<Mask> makeMask() const;
    [[nodiscard]] std::shared_ptr<Mask> rasterizeMask(const Path& path, FillRule rule) const;
    void intersectClip(const std::shared_ptr<Mask>& mask);
    void blendPixel(int x, int y, Color source, double coverage);
    void fillContours(const std::vector<Contour>& contours, FillRule rule, Color color,
                      const LinearGradient* linear, const RadialGradient* radial);
    void fillSpan(int y, int x0, int x1, Color color, const LinearGradient* linear,
                  const RadialGradient* radial);
    [[nodiscard]] double deviceUnits() const { return m_scale * m_supersample; }

    int m_width = 0;
    int m_height = 0;
    double m_scale = 1;
    int m_supersample = 4;
    int m_bufferWidth = 0;
    int m_bufferHeight = 0;
    std::vector<std::uint8_t> m_pixels;
    Matrix m_ctm;
    double m_alpha = 1;
    std::shared_ptr<Mask> m_clip;
    std::vector<State> m_stack;
};

}  // namespace reef::mayo_renderer
