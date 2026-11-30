// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "mayo_renderer/canvas.hpp"

namespace reef::mayo_renderer {

// Draws the renderer-core scene (paths, gradients, text, image, clipping).
// Used by both the Mayonnaise window and the headless test.
void drawScene(Canvas& canvas, int width, int height);

}  // namespace reef::mayo_renderer
