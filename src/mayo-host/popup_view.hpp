// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "graphics.hpp"
#include "host_view.hpp"
#include "input.hpp"

#include <mayonnaise/app.hpp>
#include <mayonnaise/popup.hpp>

#include <algorithm>
#include <cstdio>

namespace mayo_host {

/// A reef popup (context menu, drop-down) hosted as a Mayonnaise PopupView
/// overlay, like the Finder's context MenuView. The application still supplies
/// every pixel through its draw callback, so the menu is real runtime UI and
/// uses Mayonnaise's glyph atlas through Painter::drawText.
class HostPopupView final : public mayo::PopupView {
public:
    explicit HostPopupView(reef_ui_window* window) : PopupView(mayo::Material::Menu), m_window(window) {
        // CotEditor supplies the exact menu origin; do not add the popover gap.
        setGap(0);
    }

    void showAt(mayo::Widget& anchor, mayo::Rect anchorRect, mayo::Size size) {
        if (debugEnabled())
            std::fprintf(stderr, "mayo-host: HostPopupView show ctx=%p at %.0f,%.0f size=%.0fx%.0f\n",
                         m_window ? m_window->context : nullptr, anchorRect.x, anchorRect.y, size.width, size.height);
        if (mayo::WidgetHost* host = anchor.host()) {
            m_anchor = anchorRect;
            m_size = size;
            m_shown = true;
            m_shownHost = host;
            m_appear.set(0.0f);
            m_appear.animateTo(1.0f, host->time(), mayo::Transition{0.16f, mayo::Curve::EaseOut});
            host->showOverlay(shared_from_this());
        }
    }

    /// The ABI anchor is a point in window coordinates, not an anchor widget's
    /// frame. Place the drawn panel at that point, flipping above when needed.
    mayo::Rect placePopup(mayo::Size window, mayo::Size measured) override {
        const float w = std::min(measured.width, std::max(1.0f, window.width - 16.0f));
        const float h = std::min(measured.height, std::max(1.0f, window.height - 16.0f));
        float x = std::clamp(m_anchor.x, 8.0f, std::max(8.0f, window.width - w - 8.0f));
        float y = m_anchor.y;
        if (y + h > window.height - 8.0f)
            y = m_anchor.y - h;
        y = std::clamp(y, 8.0f, std::max(8.0f, window.height - h - 8.0f));
        return {x, y, w, h};
    }

    void setSize(mayo::Size size) {
        m_size = size;
        invalidateLayout();
    }

    void setAnchor(mayo::Point anchor) {
        m_anchor = {anchor.x, anchor.y, 1, 1};
        if (isShown())
            invalidateLayout();
    }

    mayo::Size measureContent(mayo::Size) override { return m_size; }

    [[nodiscard]] bool acceptsFocus() const override { return true; }
    [[nodiscard]] bool isInteractive() const override { return true; }
    [[nodiscard]] bool focusOnClick() const override { return true; }

    void drawPanel(mayo::Painter& painter) override {
        if (!m_window || m_window->destroyed)
            return;
        const mayo::Rect frame = this->frame();
        m_window->size = frame.size();
        m_window->originX = frame.x;
        m_window->originY = frame.y;
        m_window->scale = painter.scale();

        if (callbacks().draw) {
            reef_ui_gc gc;
            prepareGc(gc, m_window, &painter);
            gc.origin = {1, 0, 0, 1, frame.x, frame.y};
            gc.bounds = {0, 0, frame.width, frame.height};
            callbacks().draw(m_window->context, &gc, 0, 0, frame.width, frame.height);
            cleanupGc(gc);
        }
    }

    bool onPointerDown(const mayo::PointerEvent& event) override {
        if (!m_window || m_window->destroyed)
            return false;
        if (host())
            host()->setFocus(this, true);
        forwardPointer(event, 0);
        return true;
    }

    void onPointerMove(const mayo::PointerEvent& event) override { forwardPointer(event, 2); }
    void onPointerUp(const mayo::PointerEvent& event) override { forwardPointer(event, 1); }
    void onPointerLeave() override {
        if (m_window && !m_window->destroyed && callbacks().pointer)
            callbacks().pointer(m_window->context, 0, 0, 4, 0, 0, 0);
    }

    bool onScroll(const mayo::ScrollEvent& event) override {
        if (!m_window || !callbacks().scroll)
            return false;
        const int value120 = event.precise ? 0 : static_cast<int>(event.delta.y * 120);
        callbacks().scroll(m_window->context, event.position.x - frame().x, event.position.y - frame().y,
                           event.precise ? 1 : 0, event.phase == mayo::ScrollPhase::Ended ? 1 : 0,
                           static_cast<unsigned>(event.modifiers), 0, value120, 0);
        return true;
    }

    bool onKeyDown(const mayo::KeyEvent& event) override {
        if (PopupView::onKeyDown(event))
            return true;
        if (!m_window || m_window->destroyed || !callbacks().key)
            return false;
        const KeyInfo info = keyInfo(event.key, event.modifiers);
        return callbacks().key(m_window->context, 1, info.keysym, info.keycode, info.text,
                               static_cast<unsigned>(event.modifiers), event.repeat ? 1 : 0) != 0;
    }

    void popupDismissed() override {
        PopupView::popupDismissed();
        if (m_window && !m_window->destroyed && callbacks().window)
            callbacks().window(m_window->context, 1, 0, 0);
    }

private:
    void forwardPointer(const mayo::PointerEvent& event, int type) {
        if (!m_window || m_window->destroyed || !callbacks().pointer)
            return;
        const mayo::Rect frame = this->frame();
        const double x = event.position.x - frame.x;
        const double y = event.position.y - frame.y;
        if (debugEnabled())
            std::fprintf(stderr, "mayo-host: popup pointer type=%d button=%d at %.0f,%.0f local=%.0f,%.0f\n", type,
                         reefButton(event.button), event.position.x, event.position.y, x, y);
        callbacks().pointer(m_window->context, x, y, type, reefButton(event.button), event.clickCount,
                            static_cast<unsigned>(event.modifiers));
    }

    reef_ui_window* m_window = nullptr;
    mayo::Size m_size;
};

}  // namespace mayo_host
