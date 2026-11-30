// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "types.hpp"

#include <mayonnaise/color.hpp>
#include <mayonnaise/painter.hpp>

#include <string>
#include <vector>

namespace mayo_host {

void prepareGc(reef_ui_gc& gc, reef_ui_window* window, mayo::Painter* painter);
void cleanupGc(reef_ui_gc& gc);
mayo::Color withAlpha(mayo::Color color, double alpha);
mayo::Font fontFor(const char* family, double size, bool bold, bool italic);
std::vector<char32_t> decodeUtf8(std::string_view text);
double textWidth(std::string_view text, const mayo::Font& font);
uint32_t argb(const mayo::Color& color);
mayo::Rect mappedRect(const reef_ui_gc& gc, double x, double y, double width, double height);
mayo::Point mappedPoint(const reef_ui_gc& gc, double x, double y);
std::vector<NativeControlObservation> nativeControlsFromPaths(const std::vector<PathObservation>& paths);

}  // namespace mayo_host
