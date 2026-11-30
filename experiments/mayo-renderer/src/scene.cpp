// SPDX-License-Identifier: GPL-3.0-only

#include "mayo_renderer/scene.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace reef::mayo_renderer {
namespace {

using namespace reef::mayo_renderer;

Color accent() { return Color::hex(0xF0A030); }

void drawEditorChrome(Canvas& canvas, const Rect& card, bool dark)
{
    // Window body.
    canvas.fillPath([&] {
        Path path;
        path.addRoundedRect(card, 14);
        return path;
    }(), dark ? Color::hex(0x1E1E1E) : Color::hex(0xF7F7F7));

    // Title bar.
    Path bar;
    bar.addRoundedRect({card.x, card.y, card.width, 42}, 14);
    canvas.fillPath(bar, dark ? Color::hex(0x2B2B2B) : Color::hex(0xECECEC));

    // Traffic lights.
    const double cy = card.y + 21;
    canvas.fillPath([&] {
        Path p;
        p.moveTo({card.x + 20, cy - 7});
        p.cubicTo({card.x + 27, cy - 7}, {card.x + 31, cy - 3}, {card.x + 31, cy});
        p.cubicTo({card.x + 31, cy + 4}, {card.x + 27, cy + 7}, {card.x + 20, cy + 7});
        p.cubicTo({card.x + 13, cy + 7}, {card.x + 9, cy + 4}, {card.x + 9, cy});
        p.cubicTo({card.x + 9, cy - 3}, {card.x + 13, cy - 7}, {card.x + 20, cy - 7});
        p.close();
        return p;
    }(), Color::hex(0xFF5F57));
    canvas.fillPath([&] {
        Path p;
        p.addRoundedRect({card.x + 36, cy - 7, 22, 14}, 7);
        return p;
    }(), Color::hex(0xFEBC2E));
    canvas.fillPath([&] {
        Path p;
        p.addRoundedRect({card.x + 64, cy - 7, 22, 14}, 7);
        return p;
    }(), Color::hex(0x28C840));

    TextFormat title;
    title.family = "sans-serif";
    title.size = 13;
    title.bold = true;
    title.color = dark ? Color::hex(0xE8E8E8) : Color::hex(0x333333);
    canvas.drawText("reef renderer core", {card.x + card.width / 2 - 58, card.y + 26}, title);
}

void drawCode(Canvas& canvas, double x, double y, bool dark)
{
    TextFormat code;
    code.family = "monospace";
    code.size = 12;
    code.color = dark ? Color::hex(0xD4D4D4) : Color::hex(0x2B2B2B);

    TextFormat comment = code;
    comment.color = dark ? Color::hex(0x6A9955) : Color::hex(0x008000);
    TextFormat keyword = code;
    keyword.color = dark ? Color::hex(0x569CD6) : Color::hex(0x0000FF);
    TextFormat string = code;
    string.color = dark ? Color::hex(0xCE9178) : Color::hex(0xA31515);

    canvas.drawText("// mayo_renderer: real paths, text and images", {x, y}, comment);
    canvas.drawText("Canvas canvas(width, height);", {x, y + 18}, code);
    canvas.drawText("Path path;", {x, y + 36}, code);
    canvas.drawText("path.moveTo({40, 80});", {x, y + 54}, code);
    canvas.drawText("path.cubicTo(...);", {x, y + 72}, keyword);
    canvas.drawText("path.close();", {x, y + 90}, code);
    canvas.drawText("canvas.fillPath(path, accent);", {x, y + 108}, string);
}

void drawPathCard(Canvas& canvas, const Rect& area, bool dark)
{
    // A filled cubic path.
    Path blob;
    const Point c = area.center();
    const double r = std::min(area.width, area.height) * 0.36;
    blob.moveTo({c.x, c.y - r});
    blob.cubicTo({c.x + r * 1.3, c.y - r}, {c.x + r, c.y + r * 0.2}, {c.x + r, c.y + r * 0.1});
    blob.cubicTo({c.x + r, c.y + r * 1.1}, {c.x + r * 0.2, c.y + r}, {c.x, c.y + r});
    blob.cubicTo({c.x - r * 0.8, c.y + r}, {c.x - r, c.y + r * 0.4}, {c.x - r * 0.6, c.y});
    blob.cubicTo({c.x - r * 0.2, c.y - r * 0.4}, {c.x - r * 0.3, c.y - r}, {c.x, c.y - r});
    blob.close();
    canvas.fillPath(blob, accent());
    canvas.strokePath(blob, dark ? Color::hex(0xFFD27A) : Color::hex(0xC07000), 2);

    // A stroked spiral.
    Path spiral;
    for (int i = 0; i <= 180; i++) {
        const double t = i / 180.0;
        const double angle = t * 3.141592653589793 * 6;
        const double radius = 4 + t * r * 0.7;
        const Point p = {c.x + std::cos(angle) * radius, c.y + std::sin(angle) * radius};
        if (i == 0)
            spiral.moveTo(p);
        else
            spiral.lineTo(p);
    }
    canvas.strokePath(spiral, dark ? Color::hex(0x4FC3F7) : Color::hex(0x0078D4), 1.5);
}

void drawClipCard(Canvas& canvas, const Rect& area, bool dark)
{
    Path circle;
    circle.addRoundedRect(area, area.width / 2);
    canvas.save();
    canvas.clipPath(circle, FillRule::NonZero);
    LinearGradient rainbow;
    rainbow.from = {area.x, area.y};
    rainbow.to = {area.right(), area.bottom()};
    rainbow.stops = {{0, Color::hex(0xFF5F57)}, {0.25, Color::hex(0xFEBC2E)},
                     {0.5, Color::hex(0x28C840)}, {0.75, Color::hex(0x0078D4)},
                     {1, Color::hex(0xAF52DE)}};
    canvas.fillRect(area, rainbow);
    // Overlay a checkerboard clipped by the same circle.
    Image checker = Image::checkerboard(std::max(1, int(area.width)), std::max(1, int(area.height)), 12);
    canvas.drawImage(checker, {0, 0, double(checker.width), double(checker.height)}, area, 0.25);
    canvas.restore();
    canvas.strokePath(circle, dark ? Color::hex(0x555555) : Color::hex(0xD0D0D0), 1);
}

}  // namespace

void drawScene(Canvas& canvas, int width, int height)
{
    const bool dark = true;
    canvas.clear(dark ? Color::hex(0x111317) : Color::hex(0xE9EDF2));

    LinearGradient backdrop;
    backdrop.from = {0, 0};
    backdrop.to = {double(width), double(height)};
    backdrop.stops = {{0, dark ? Color::hex(0x14171C) : Color::hex(0xEEF3F8)},
                      {1, dark ? Color::hex(0x242A33) : Color::hex(0xDCE5EF)}};
    canvas.fillRect({0, 0, double(width), double(height)}, backdrop);

    const double margin = std::max(18.0, width * 0.04);
    const Rect card = {margin, margin, width - margin * 2, height - margin * 2};

    // Soft drop shadow: a few translucent rounded rects.
    for (int i = 6; i >= 0; i--) {
        const double spread = 3 + i * 2;
        Path shadow;
        shadow.addRoundedRect({card.x - spread, card.y - spread + 6, card.width + spread * 2,
                               card.height + spread * 2},
                              18 + spread);
        canvas.fillPath(shadow, Color::hex(0x000000, std::uint8_t(7)));
    }

    drawEditorChrome(canvas, card, dark);

    const double contentTop = card.y + 58;
    const double contentBottom = card.bottom() - 18;
    const double left = card.x + 22;
    const double right = card.right() - 22;

    drawCode(canvas, left, contentTop + 12, dark);

    const double gap = 18;
    const double columnWidth = (right - left - gap * 2) / 3;
    const double cardHeight = std::min(150.0, contentBottom - (contentTop + 150));
    const double y = contentTop + 142;

    drawPathCard(canvas, {left, y, columnWidth, cardHeight}, dark);
    drawClipCard(canvas, {left + columnWidth + gap, y, cardHeight, cardHeight}, dark);

    // A small image card.
    const Rect imageArea = {left + columnWidth * 2 + gap * 2, y, columnWidth, cardHeight};
    Path imageCard;
    imageCard.addRoundedRect(imageArea, 10);
    canvas.fillPath(imageCard, dark ? Color::hex(0x2A2F36) : Color::hex(0xFFFFFF));
    Image gradient = Image::checkerboard(96, 96, 8);
    canvas.save();
    canvas.clipPath(imageCard);
    canvas.drawImage(gradient, {0, 0, 96, 96},
                     {imageArea.x + 12, imageArea.y + 12, imageArea.width - 24, imageArea.height - 24});
    canvas.restore();

    TextFormat caption;
    caption.family = "sans-serif";
    caption.size = 11;
    caption.color = dark ? Color::hex(0x9AA4B2) : Color::hex(0x607080);
    canvas.drawText("rasterized by mayo_renderer, presented by Mayonnaise", {left, card.bottom() - 5},
                    caption);
}

}  // namespace reef::mayo_renderer
