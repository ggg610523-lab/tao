// SPDX-License-Identifier: GPL-3.0-only

#include "mayo_renderer/canvas.hpp"
#include "mayo_renderer/scene.hpp"

#include <mayonnaise/mayonnaise.hpp>
#include <mayonnaise/widgets/image.hpp>

#include <algorithm>
#include <memory>

namespace {

struct Presenter {
    std::shared_ptr<mayo::ImageData> image;
    std::unique_ptr<reef::mayo_renderer::Canvas> canvas;
    int width = 0;
    int height = 0;

    void draw(mayo::Painter& painter, mayo::Rect bounds)
    {
        const int w = std::max(1, int(bounds.width));
        const int h = std::max(1, int(bounds.height));
        if (!image || w != width || h != height) {
            width = w;
            height = h;
            image = mayo::ImageData::create(w, h);
            canvas = std::make_unique<reef::mayo_renderer::Canvas>(w, h, 1.0, 4);
            reef::mayo_renderer::drawScene(*canvas, w, h);
            image->update(canvas->rgba());
        }
        painter.drawImage(bounds, *image);
    }
};

}  // namespace

int main()
{
    mayo::App app("mayo-renderer-demo");
    auto& window = app.createWindow(
        {.title = "reef renderer core on Mayonnaise", .width = 900, .height = 640});
    auto presenter = std::make_shared<Presenter>();
    auto view = mayo::Canvas(
        [presenter](mayo::Painter& painter, mayo::Rect bounds) { presenter->draw(painter, bounds); });
    window.setContent(view);
    return app.run();
}
