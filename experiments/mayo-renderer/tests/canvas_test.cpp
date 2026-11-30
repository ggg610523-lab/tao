// SPDX-License-Identifier: GPL-3.0-only

#include "mayo_renderer/canvas.hpp"
#include "mayo_renderer/scene.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

int main()
{
    using namespace reef::mayo_renderer;

    Canvas canvas(420, 260, 1.0, 4);
    drawScene(canvas, 420, 260);

    const std::vector<std::uint8_t> pixels = canvas.rgba();
    if (pixels.size() != std::size_t(420 * 260 * 4)) {
        std::fprintf(stderr, "wrong pixel buffer size: %zu\n", pixels.size());
        return 1;
    }

    std::size_t opaque = 0;
    std::size_t colorful = 0;
    for (std::size_t i = 0; i < pixels.size(); i += 4) {
        if (pixels[i + 3] > 0)
            opaque++;
        const int maximum = std::max({pixels[i], pixels[i + 1], pixels[i + 2]});
        const int minimum = std::min({pixels[i], pixels[i + 1], pixels[i + 2]});
        if (maximum - minimum > 40)
            colorful++;
    }

    const std::uint64_t hash = canvas.hash();
    canvas.writePpm("/tmp/mayo-renderer-test.ppm");

    std::printf("pixels=%zu opaque=%zu colorful=%zu hash=%016llx\n", pixels.size(), opaque, colorful,
                static_cast<unsigned long long>(hash));

    if (opaque != std::size_t(420 * 260)) {
        std::fprintf(stderr, "canvas is not fully composited\n");
        return 1;
    }
    if (colorful < 500) {
        std::fprintf(stderr, "too little colored content: %zu\n", colorful);
        return 1;
    }
    if (hash == 0) {
        std::fprintf(stderr, "empty hash\n");
        return 1;
    }
    return 0;
}
