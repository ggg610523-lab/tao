// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "native_menu.hpp"
#include "types.hpp"

#include <mayonnaise/widget.hpp>

namespace mayo {
class BooleanControlView;
class SliderView;
}

namespace mayo_host {

/// The content of a reef window. The application paints the document area; a
/// real Mayo menu bar built from the app's menu items sits above it.
class HostView final : public mayo::Widget {
public:
    explicit HostView(reef_ui_window* window, bool showMenuBar = false) : m_window(window) {
        setCursor(mayo::CursorShape::Arrow);
        if (showMenuBar) {
            m_menuBar = std::make_shared<HostMenuBarView>(window);
            addChild(m_menuBar);
            if (reef_ui_menu* menu = state().mainMenu)
                m_menuBar->setEntries(menu->entries);
            state().menuBars.push_back(m_menuBar);
        }
    }

    ~HostView() override { closeMenus(); }

    [[nodiscard]] reef_ui_window* reefWindow() const { return m_window; }
    static reef_ui_window* reefWindowOf(const mayo::Window& window);
    /// CotEditor keeps its menu bar in fullscreen too; the app's document area
    /// starts below this strip in every top-level window.
    [[nodiscard]] float menuBarHeight() const { return m_menuBar ? kMenuBarHeight : 0.0f; }
    void detach() {
        closeMenus();
        m_window = nullptr;
    }
    void closeMenus() {
        if (m_menuBar)
            m_menuBar->closeAll();
    }
    void setMenuEntries(const std::vector<MenuEntry>& entries) {
        if (m_menuBar)
            m_menuBar->setEntries(entries);
    }
    /// Converts a window-point position to the app canvas coordinates it sees.
    mayo::Point toAppPoint(mayo::Point windowPoint) const { return toLocal(windowPoint); }
    /// Replaces app-drawn check boxes, switches and sliders with real Mayo controls.
    void syncNativeControls(const std::vector<NativeControlObservation>& observations);
    void collectNativeControlRects(std::vector<mayo::Rect>& out) const;

    mayo::Size measureContent(mayo::Size available) override { return available; }
    [[nodiscard]] bool expandsContent(mayo::Axis) const override { return true; }
    // Reef applications draw their own window chrome. Mayo's title strip is
    // faded out, so its content must occupy the entire window.
    [[nodiscard]] bool extendsIntoTitleBar() const override { return true; }
    [[nodiscard]] bool acceptsFocus() const override { return true; }
    [[nodiscard]] bool isInteractive() const override { return true; }
    [[nodiscard]] bool focusOnClick() const override { return true; }

    void draw(mayo::Painter& painter) override;
    void arrangeContent(const mayo::Rect& content) override;

    bool onPointerDown(const mayo::PointerEvent& event) override;
    void onPointerMove(const mayo::PointerEvent& event) override;
    void onPointerUp(const mayo::PointerEvent& event) override;
    void onPointerEnter() override;
    void onPointerLeave() override;
    bool onScroll(const mayo::ScrollEvent& event) override;
    bool onKeyDown(const mayo::KeyEvent& event) override;
    bool onTextInput(const mayo::TextInputEvent& event) override;
    void onFocusChanged(bool focused) override;

private:
    void syncGeometry();
    mayo::Point toLocal(mayo::Point p) const;

    struct NativeControlSlot {
        NativeControlKind kind = NativeControlKind::Checkbox;
        mayo::Rect rect;       // geometry the app paints
        mayo::Rect frame;      // geometry the Mayo control occupies
        bool on = false;
        float value = 0;
        bool updating = false;
        std::shared_ptr<mayo::Rect> clickRect;
        std::shared_ptr<mayo::Widget> widget;
        std::shared_ptr<mayo::BooleanControlView> view;
        std::shared_ptr<mayo::SliderView> slider;
    };

    reef_ui_window* m_window = nullptr;
    std::shared_ptr<HostMenuBarView> m_menuBar;
    std::vector<NativeControlSlot> m_nativeControls;
    mayo::Rect m_contentRect{};
    bool m_hasContentRect = false;
};

}  // namespace mayo_host
