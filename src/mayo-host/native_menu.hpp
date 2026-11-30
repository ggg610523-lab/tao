// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "app.hpp"
#include "input.hpp"
#include "types.hpp"

#include <mayonnaise/app.hpp>
#include <mayonnaise/icon.hpp>
#include <mayonnaise/painter.hpp>
#include <mayonnaise/popup.hpp>
#include <mayonnaise/theme.hpp>
#include <mayonnaise/widget.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace mayo_host {

constexpr float kMenuBarHeight = 24.0f;

// The embedded app paints its own menu palette. These are the sampled CotEditor
// light menu colors; in dark mode the Mayo theme already matches the app.
inline mayo::Color menuBarBackground() {
    return ::cutefish::reef::hostIsDark() ? mayo::theme().colors.windowBackground
                                          : mayo::Color{246.0f / 255.0f, 247.0f / 255.0f, 248.0f / 255.0f, 1.0f};
}
inline mayo::Color menuBarLabel() {
    return ::cutefish::reef::hostIsDark() ? mayo::theme().colors.label
                                          : mayo::Color{40.0f / 255.0f, 46.0f / 255.0f, 51.0f / 255.0f, 1.0f};
}
inline mayo::Color menuBarHover() {
    return ::cutefish::reef::hostIsDark() ? mayo::theme().colors.hover
                                          : mayo::Color{226.0f / 255.0f, 227.0f / 255.0f, 228.0f / 255.0f, 1.0f};
}
inline mayo::Color menuSeparator() {
    return ::cutefish::reef::hostIsDark() ? mayo::theme().colors.separator
                                          : mayo::Color{218.0f / 255.0f, 220.0f / 255.0f, 222.0f / 255.0f, 1.0f};
}

class HostMenuView;

/// The application's main menu, rendered as a real Mayo widget strip at the top
/// of every window. Rows are copied from hostMenuSetItems; no menu is invented
/// by the host.
class HostMenuBarView final : public mayo::Widget {
public:
    explicit HostMenuBarView(reef_ui_window* window) : m_window(window) {}

    void setEntries(std::vector<MenuEntry> entries);
    const std::vector<MenuEntry>& entries() const { return m_entries; }
    reef_ui_window* window() const { return m_window; }

    [[nodiscard]] mayo::Size measureContent(mayo::Size) override { return {0, kMenuBarHeight}; }
    [[nodiscard]] bool acceptsFocus() const override { return true; }
    [[nodiscard]] bool isInteractive() const override { return true; }

    void draw(mayo::Painter& painter) override;
    mayo::Rect rootRect(size_t index) const;
    float rootWidth(size_t index) const;

    bool onPointerDown(const mayo::PointerEvent& e) override;
    void onPointerMove(const mayo::PointerEvent& e) override;
    void onPointerUp(const mayo::PointerEvent&) override { m_pressed = -1; }
    void onPointerLeave() override;
    bool onKeyDown(const mayo::KeyEvent& e) override;

    void selfTest();
    /// Diagnostic only: drive a real menu row by title through the same activate()
    /// path a click uses. Used to reproduce app-created panels (Print, Save…).
    bool activateCommand(const char* rootTitle, const char* itemTitle);
    void closeAll();
    void closeFrom(size_t level);
    void menuDismissed(HostMenuView* menu);
    void hoverFromChild(HostMenuView* child, mayo::Point at);
    void openSubmenu(HostMenuView& parent, int rowIndex);
    void activate(MenuEntry entry);

private:
    friend class HostMenuView;

    void rebuildRoots();
    void updateOpenMenus();
    size_t entryIndex(const MenuEntry& entry) const;
    size_t currentSource(const MenuEntry& entry) const;
    std::vector<MenuEntry> descendants(size_t source) const;
    std::shared_ptr<HostMenuView> makeMenu(std::vector<MenuEntry> rows, size_t level, int parentRow, size_t source);
    void openRoot(int index);
    size_t levelOf(HostMenuView* menu) const;
    int rootOfOpenMenu() const;
    int rootAt(mayo::Point p) const;

    reef_ui_window* m_window = nullptr;
    std::vector<MenuEntry> m_entries;
    std::vector<size_t> m_roots;
    std::vector<std::shared_ptr<HostMenuView>> m_levels;
    int m_hover = -1;
    int m_pressed = -1;
};

/// A native Mayo overlay for one level of the application's menu tree. It
/// understands the ABI flags (separator, disabled, hidden, checked, mixed and
/// WithoutSubmenu) and routes activation/open events back to the app.
class HostMenuView final : public mayo::PopupView {
public:
    HostMenuView(std::vector<MenuEntry> rows, HostMenuBarView& owner, size_t level, int parentRow, size_t source)
        : PopupView(mayo::Material::Menu), m_rows(std::move(rows)), m_owner(owner), m_level(level),
          m_parentRow(parentRow), m_source(source) {
        setGap(0);
        rebuildVisible();
    }

    void setDismissHandler(std::function<void(HostMenuView*)> fn) { m_onDismissed = std::move(fn); }
    const std::vector<MenuEntry>& rows() const { return m_rows; }
    size_t sourceIndex() const { return m_source; }
    int parentRow() const { return m_parentRow; }

    /// menuOpens() updates the app's menu table while this overlay is open. The
    /// original toolkit kept the same menu widget and only changed item text and
    /// state; rebuilding it here dismissed the menu the user was interacting with.
    void updateRows(std::vector<MenuEntry> rows) {
        const std::vector<size_t> oldVisible = m_visible;
        m_rows = std::move(rows);
        rebuildVisible();
        if (m_visible == oldVisible) {
            invalidate();
            return;
        }
        // A structural change (a row appeared/disappeared) cannot keep the old
        // selection meaningful. Close this level and everything below it.
        m_owner.closeFrom(m_level);
    }
    void clearSubmenuState() { m_childRow = -1; }
    bool rowHasSubmenu(size_t index) const {
        return index < m_rows.size() && !m_rows[index].disabled() && hasSubmenu(index);
    }
    size_t level() const { return m_level; }
    bool isSubmenu() const { return m_level > 0; }

    void showFromRow(mayo::Widget& anchor, mayo::Rect row) {
        showFrom(anchor);
        m_anchor = row;
        invalidateLayout();
        if (debugEnabled())
            std::fprintf(stderr, "mayo-host: menu show level=%zu anchor=%.0f,%.0f %.0fx%.0f\n", m_level, row.x,
                         row.y, row.width, row.height);
        if (auto* host = this->host())
            host->setFocus(this, false);
    }

    void showAsSubmenu(mayo::Widget& parent, mayo::Rect row) {
        showFrom(parent);
        m_anchor = row;
        invalidateLayout();
        if (debugEnabled())
            std::fprintf(stderr, "mayo-host: submenu show level=%zu anchor=%.0f,%.0f %.0fx%.0f\n", m_level, row.x,
                         row.y, row.width, row.height);
        if (auto* host = this->host())
            host->setFocus(this, false);
    }

    [[nodiscard]] mayo::Size measureContent(mayo::Size available) override {
        const auto& metrics = mayo::theme().metrics;
        float width = 120;
        float height = 8;
        for (size_t index : m_visible) {
            const MenuEntry& row = m_rows[index];
            if (row.separator()) {
                height += 9;
                continue;
            }
            height += metrics.menuItemHeight;
            const std::string shortcut = shortcutOf(row);
            width = std::max(width, 34.0f + measureWidth(row.title) +
                                        (shortcut.empty() ? 0.0f : 20.0f + measureWidth(shortcut)));
        }
        const float limit = 1e6f;
        if (available.height < limit)
            height = std::min(height, available.height);
        width = std::min(width, available.width < limit ? available.width : width);
        return {width, height};
    }

    mayo::Rect placePopup(mayo::Size window, mayo::Size measured) override {
        if (!isSubmenu())
            return PopupView::placePopup(window, measured);
        const float w = std::min(measured.width, window.width - 16.0f);
        const float h = std::min(measured.height, window.height - 16.0f);
        mayo::Rect r{0, 0, w, h};
        r.y = std::clamp(m_anchor.center().y - h * 0.5f, 8.0f, std::max(8.0f, window.height - h - 8.0f));
        r.x = m_anchor.right() + 2.0f;
        if (r.right() > window.width - 8.0f)
            r.x = m_anchor.x - w - 2.0f;
        r.x = std::clamp(r.x, 8.0f, std::max(8.0f, window.width - w - 8.0f));
        return r;
    }

    [[nodiscard]] bool acceptsFocus() const override { return true; }
    [[nodiscard]] bool isInteractive() const override { return true; }

    void drawPanel(mayo::Painter& painter) override {
        const auto& c = mayo::theme().colors;
        const mayo::Color label = menuBarLabel();
        const mayo::Color separator = menuSeparator();
        const auto& metrics = mayo::theme().metrics;
        const mayo::Font font = mayo::theme().font(mayo::TextStyle::Body);
        const mayo::Rect f = frame();
        for (size_t visible = 0; visible < m_visible.size(); ++visible) {
            const size_t index = m_visible[visible];
            const MenuEntry& row = m_rows[index];
            const mayo::Rect r = rowRectForVisible(visible);
            if (row.separator()) {
                painter.fillRect({r.x, painter.snap(r.center().y), r.width, 1.0f / painter.scale()}, separator);
                continue;
            }
            const bool enabled = !row.disabled();
            const bool highlighted = enabled && static_cast<int>(visible) == m_highlight;
            if (highlighted)
                painter.fillRoundedRect(r, mayo::CornerRadii(metrics.smallRadius), c.accent);
            const mayo::Color text = !enabled ? c.tertiaryLabel : highlighted ? c.onAccent : label;
            float x = r.x + 10;
            if (row.checked() || row.mixed()) {
                painter.drawIcon(row.mixed() ? mayo::Icon::Minus : mayo::Icon::Checkmark,
                                 {x, r.center().y - 6, 12, 12}, text, 1.1f);
                x += 18;
            }
            const std::string title = row.title.empty() ? std::string(" ") : row.title;
            painter.drawText(title, {x, r.y, std::max(1.0f, r.right() - x - 14), r.height}, font, text,
                             mayo::TextAlign::Leading);
            const std::string shortcut = shortcutOf(row);
            if (!shortcut.empty())
                painter.drawText(shortcut, {r.x, r.y, r.width - 14, r.height}, font, text,
                                 mayo::TextAlign::Trailing);
            if (hasSubmenu(index))
                painter.drawIcon(mayo::Icon::ChevronRight, {r.right() - 12, r.center().y - 5, 10, 10}, text);
        }
        (void)f;
    }

    int rowAt(mayo::Point p) const {
        for (size_t visible = 0; visible < m_visible.size(); ++visible) {
            const size_t index = m_visible[visible];
            if (!m_rows[index].separator() && !m_rows[index].disabled() && rowRectForVisible(visible).contains(p))
                return static_cast<int>(index);
        }
        return -1;
    }

    mayo::Rect rowRect(int index) const {
        for (size_t visible = 0; visible < m_visible.size(); ++visible)
            if (m_visible[visible] == static_cast<size_t>(index))
                return rowRectForVisible(visible);
        return {};
    }

    bool onPointerDown(const mayo::PointerEvent& e) override {
        if (host())
            host()->setFocus(this, false);
        m_pressed = rowAt(e.position);
        return true;
    }

    void onPointerMove(const mayo::PointerEvent& e) override {
        // menuOpens may replace the menu table and close every overlay, including
        // this one. Keep it alive until the handler returns.
        auto keep = shared_from_this();
        const int row = rowAt(e.position);
        if (row != m_highlight) {
            m_highlight = row;
            invalidate();
        }
        if (isSubmenu())
            m_owner.hoverFromChild(this, e.position);
        if (m_owner.m_window && m_owner.m_window->destroyed)
            return;
        if (row >= 0 && hasSubmenu(static_cast<size_t>(row))) {
            // Open on hover, like the toolkit's submenu rows.
            if (m_childRow != row) {
                m_childRow = row;
                m_owner.openSubmenu(*this, row);
            }
        } else if (row >= 0 && !hasSubmenu(static_cast<size_t>(row))) {
            m_owner.closeFrom(m_level + 1);
        }
    }

    void onPointerUp(const mayo::PointerEvent& e) override {
        const int row = rowAt(e.position);
        if (row >= 0 && row == m_pressed)
            activate(static_cast<size_t>(row));
        m_pressed = -1;
    }

    void onPointerLeave() override {
        if (!isSubmenu()) {
            m_highlight = -1;
            invalidate();
        }
    }

    bool onKeyDown(const mayo::KeyEvent& e) override {
        auto keep = shared_from_this();
        if (m_owner.m_window && m_owner.m_window->destroyed)
            return false;
        if (e.key == mayo::Key::Escape) {
            m_owner.closeAll();
            return true;
        }
        if (e.key == mayo::Key::Left) {
            m_owner.closeFrom(m_level > 0 ? m_level : 0);
            return true;
        }
        if (e.key == mayo::Key::Up || e.key == mayo::Key::Down) {
            moveHighlight(e.key == mayo::Key::Down ? 1 : -1);
            return true;
        }
        if (e.key == mayo::Key::Right && m_highlight >= 0 &&
            hasSubmenu(static_cast<size_t>(m_highlight))) {
            m_childRow = m_highlight;
            m_owner.openSubmenu(*this, m_highlight);
            return true;
        }
        if (e.key == mayo::Key::Enter || e.key == mayo::Key::Space) {
            if (m_highlight >= 0)
                activate(static_cast<size_t>(m_highlight));
            return true;
        }
        return PopupView::onKeyDown(e);
    }

    void popupDismissed() override {
        PopupView::popupDismissed();
        if (m_onDismissed)
            m_onDismissed(this);
    }

private:
    friend class HostMenuBarView;

    void rebuildVisible() {
        m_visible.clear();
        for (size_t i = 0; i < m_rows.size(); ++i)
            if (!m_rows[i].hidden())
                m_visible.push_back(i);
    }

    bool hasSubmenu(size_t index) const {
        const MenuEntry& row = m_rows[index];
        if (row.hidden() || row.separator())
            return false;
        // CotEditor marks every menu row that opens a submenu with flag 64;
        // treating it as "without submenu" was why File/Edit never opened.
        // The flat table is the authoritative structure: children follow the
        // parent at depth + 1.
        return !m_owner.descendants(row.source).empty();
    }

    float measureWidth(const std::string& text) const {
        const float pointSize = mayo::theme().font(mayo::TextStyle::Body).size;
        return pointSize * 0.55f * static_cast<float>(text.size());
    }

    mayo::Rect rowRectForVisible(size_t visible) const {
        const auto& metrics = mayo::theme().metrics;
        const mayo::Rect f = frame();
        float y = f.y + 5;
        for (size_t i = 0; i < visible; ++i) {
            const MenuEntry& row = m_rows[m_visible[i]];
            y += row.separator() ? 9 : metrics.menuItemHeight;
        }
        const MenuEntry& row = m_rows[m_visible[visible]];
        return {f.x + 5, y, f.width - 10, row.separator() ? 9 : metrics.menuItemHeight};
    }

    void moveHighlight(int delta) {
        if (m_visible.empty())
            return;
        int visible = m_highlight;
        for (size_t i = 0; i < m_visible.size(); ++i)
            if (m_visible[i] == static_cast<size_t>(m_highlight))
                visible = static_cast<int>(i);
        for (size_t guard = 0; guard < m_visible.size(); ++guard) {
            visible = (visible + delta + static_cast<int>(m_visible.size())) % static_cast<int>(m_visible.size());
            const MenuEntry& row = m_rows[m_visible[static_cast<size_t>(visible)]];
            if (!row.separator() && !row.disabled()) {
                m_highlight = static_cast<int>(m_visible[static_cast<size_t>(visible)]);
                invalidate();
                return;
            }
        }
    }

    void activate(size_t index) {
        auto keep = shared_from_this();
        const MenuEntry entry = m_rows[index];
        if (hasSubmenu(index)) {
            m_childRow = static_cast<int>(index);
            m_owner.openSubmenu(*this, static_cast<int>(index));
            return;
        }
        m_owner.activate(entry);
    }

    static std::string keyName(const std::string& key) {
        static const std::pair<std::string, std::string> names[] = {
            {"\t", "Tab"}, {"\r", "Return"}, {"\x03", "KP_Enter"}, {"\x1b", "Escape"}, {"\b", "BackSpace"},
            {"\x7f", "BackSpace"}, {" ", "space"}, {"\xef\x80\x80", "Up"}, {"\xef\x80\x81", "Down"},
            {"\xef\x80\x82", "Left"}, {"\xef\x80\x83", "Right"}, {"\xef\x80\xa8", "Delete"},
            {"\xef\x80\xa9", "Home"}, {"\xef\x80\xab", "End"}, {"\xef\x80\xac", "Page_Up"},
            {"\xef\x80\xad", "Page_Down"},
        };
        for (const auto& pair : names)
            if (pair.first == key)
                return pair.second;
        if (key.size() == 3 && static_cast<unsigned char>(key[0]) == 0xef &&
            static_cast<unsigned char>(key[1]) == 0x9c) {
            const int code = static_cast<unsigned char>(key[2]);
            if (code >= 0x84 && code <= 0xa6)
                return "F" + std::to_string(code - 0x83);
        }
        return key;
    }

    static std::string shortcutOf(const MenuEntry& row) {
        if (row.key.empty())
            return {};
        std::string out;
        if (row.modifiers & 1)
            out += "Shift+";
        if (row.modifiers & 2)
            out += "Ctrl+";
        if (row.modifiers & 4)
            out += "Alt+";
        if (row.modifiers & 8)
            out += "Super+";
        out += keyName(row.key);
        return out;
    }

    std::vector<MenuEntry> m_rows;
    std::vector<size_t> m_visible;
    HostMenuBarView& m_owner;
    size_t m_level = 0;
    int m_parentRow = -1;
    size_t m_source = 0;
    int m_highlight = -1;
    int m_pressed = -1;
    int m_childRow = -1;
    std::function<void(HostMenuView*)> m_onDismissed;
};


// Defined after HostMenuView is complete: the bar owns the overlay objects and
// calls their concrete methods.
inline void HostMenuBarView::setEntries(std::vector<MenuEntry> entries) {
    m_entries = std::move(entries);
    rebuildRoots();
    updateOpenMenus();
    invalidate();
}

inline void HostMenuBarView::updateOpenMenus() {
    for (size_t level = 0; level < m_levels.size(); ++level) {
        auto& menu = m_levels[level];
        if (!menu)
            continue;
        const size_t source = menu->sourceIndex();
        if (source >= m_entries.size()) {
            closeFrom(level);
            return;
        }
        auto rows = descendants(source);
        if (rows.empty()) {
            closeFrom(level);
            return;
        }
        menu->updateRows(std::move(rows));
        if (level >= m_levels.size() || m_levels[level].get() != menu.get())
            return;  // updateRows closed this level after a structural change
    }
}

inline void HostMenuBarView::draw(mayo::Painter& painter) {
    const mayo::Rect r = frame();
    const auto& c = mayo::theme().colors;
    painter.fillRect(r, menuBarBackground());
    painter.fillRect({r.x, r.bottom() - 1.0f / painter.scale(), r.width, 1.0f / painter.scale()}, menuSeparator());
    const mayo::Font font = mayo::theme().font(mayo::TextStyle::Body);
    for (size_t i = 0; i < m_roots.size(); ++i) {
        const MenuEntry& entry = m_entries[m_roots[i]];
        const mayo::Rect cell = rootRect(i);
        const bool highlighted = m_hover == static_cast<int>(i) ||
                                 (!m_levels.empty() && m_levels.front() &&
                                  m_levels.front()->parentRow() == static_cast<int>(i));
        if (highlighted && !entry.disabled())
            painter.fillRoundedRect(cell, mayo::CornerRadii(mayo::theme().metrics.smallRadius), menuBarHover());
        painter.drawText(entry.title, cell, font, entry.disabled() ? c.tertiaryLabel : menuBarLabel(),
                         mayo::TextAlign::Center);
    }
}

inline mayo::Rect HostMenuBarView::rootRect(size_t index) const {
    const mayo::Rect r = frame();
    float x = r.x + 6;
    for (size_t i = 0; i < index; ++i)
        x += rootWidth(i);
    return {x, r.y + 2, rootWidth(index), r.height - 4};
}

inline float HostMenuBarView::rootWidth(size_t index) const {
    const MenuEntry& entry = m_entries[m_roots[index]];
    return std::max(28.0f, 16.0f + static_cast<float>(entry.title.size()) * 7.0f);
}

inline bool HostMenuBarView::onPointerDown(const mayo::PointerEvent& e) {
    const int index = rootAt(e.position);
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: menu bar down at %.0f,%.0f frame=%.0f,%.0f %.0fx%.0f root=%d\n",
                     e.position.x, e.position.y, frame().x, frame().y, frame().width, frame().height, index);
    if (index < 0 || !host())
        return false;
    m_pressed = index;
    host()->setFocus(this, false);
    openRoot(index);
    return true;
}

inline void HostMenuBarView::onPointerMove(const mayo::PointerEvent& e) {
    const int index = rootAt(e.position);
    if (index != m_hover) {
        m_hover = index;
        invalidate();
    }
    // Finder-style hover switching: moving onto another top-level entry while
    // a menu is open closes it and opens its sibling.
    if (!m_levels.empty() && index >= 0 && index != rootOfOpenMenu()) {
        closeAll();
        openRoot(index);
    }
}

inline void HostMenuBarView::onPointerLeave() {
    m_hover = -1;
    invalidate();
}

inline bool HostMenuBarView::onKeyDown(const mayo::KeyEvent& e) {
    if (e.key == mayo::Key::Escape) {
        closeAll();
        return true;
    }
    if (e.key == mayo::Key::Left && !m_levels.empty()) {
        closeFrom(m_levels.size() > 1 ? m_levels.size() - 1 : 0);
        return true;
    }
    if (e.key == mayo::Key::Down && m_levels.empty() && !m_roots.empty()) {
        openRoot(0);
        return true;
    }
    return false;
}

inline void HostMenuBarView::selfTest() {
    int file = -1;
    for (size_t i = 0; i < m_roots.size(); ++i)
        if (m_entries[m_roots[i]].title == "File")
            file = static_cast<int>(i);
    if (file < 0 && !m_roots.empty())
        file = 0;
    if (file < 0)
        return;
    std::fprintf(stderr, "mayo-host: menu self-test root=%d\n", file);
    openRoot(file);
    if (m_levels.empty() || !m_levels.front()) {
        std::fprintf(stderr, "mayo-host: menu self-test FAILED to open root\n");
        return;
    }
    const auto& rows = m_levels.front()->rows();
    int submenu = -1;
    for (size_t i = 0; i < rows.size(); ++i) {
        if (!rows[i].disabled() && !descendants(rows[i].source).empty()) {
            submenu = static_cast<int>(i);
            break;
        }
    }
    std::fprintf(stderr, "mayo-host: menu self-test rows=%zu submenu=%d\n", rows.size(), submenu);
    if (submenu >= 0)
        openSubmenu(*m_levels.front(), submenu);
    std::fprintf(stderr, "mayo-host: menu self-test levels=%zu\n", m_levels.size());
    closeAll();
}

inline bool HostMenuBarView::activateCommand(const char* rootTitle, const char* itemTitle) {
    if (!rootTitle || !itemTitle)
        return false;
    rebuildRoots();
    int root = -1;
    for (size_t i = 0; i < m_roots.size(); ++i) {
        if (m_entries[m_roots[i]].title == rootTitle) {
            root = static_cast<int>(i);
            break;
        }
    }
    if (root < 0)
        return false;
    openRoot(root);
    if (m_levels.empty() || !m_levels.front())
        return false;
    auto menu = m_levels.front();
    const auto rows = menu->rows();
    for (size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].separator() || rows[i].disabled() || rows[i].title.find(itemTitle) == std::string::npos)
            continue;
        std::fprintf(stderr, "mayo-host: command test root=%s row=%zu title=%s\n", rootTitle, i,
                     rows[i].title.c_str());
        menu->activate(i);
        return true;
    }
    return false;
}

inline void HostMenuBarView::closeAll() {
    closeFrom(0);
    m_hover = -1;
    invalidate();
}

inline void HostMenuBarView::closeFrom(size_t level) {
    while (m_levels.size() > level) {
        auto menu = std::move(m_levels.back());
        m_levels.pop_back();
        if (menu) {
            menu->setDismissHandler({});
            if (menu->isShown())
                menu->dismiss();
        }
    }
    if (!m_levels.empty() && m_levels.back())
        m_levels.back()->clearSubmenuState();
}

inline void HostMenuBarView::menuDismissed(HostMenuView* menu) {
    for (size_t i = 0; i < m_levels.size(); ++i) {
        if (m_levels[i].get() == menu) {
            closeFrom(i);
            return;
        }
    }
}

inline void HostMenuBarView::hoverFromChild(HostMenuView* child, mayo::Point at) {
    if (m_levels.size() < 2 || m_levels.back().get() != child)
        return;
    auto parent = m_levels[m_levels.size() - 2];
    if (!parent)
        return;
    const int row = parent->rowAt(at);
    if (row < 0 || row != child->parentRow())
        closeFrom(m_levels.size() - 1);
}

inline void HostMenuBarView::openSubmenu(HostMenuView& parent, int rowIndex) {
    if (m_window && m_window->destroyed)
        return;
    const auto rows = parent.rows();
    if (rowIndex < 0 || static_cast<size_t>(rowIndex) >= rows.size())
        return;
    const MenuEntry entry = rows[static_cast<size_t>(rowIndex)];
    const size_t parentSource = entry.source;
    const size_t parentLevel = levelOf(&parent);
    if (parentLevel >= m_levels.size() || m_levels[parentLevel].get() != &parent)
        return;
    auto keep = parent.shared_from_this();

    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: menu opens submenu level=%zu row=%d title=%s\n", parentLevel, rowIndex,
                     entry.title.c_str());
    if (callbacks().menuOpens)
        callbacks().menuOpens(entry.item);

    // menuOpens updates the flat table through hostMenuSetItems(); that must not
    // dismiss the menu being used. Re-read the children by their table position.
    if (m_window && m_window->destroyed)
        return;
    if (parentLevel >= m_levels.size() || m_levels[parentLevel].get() != &parent)
        return;
    closeFrom(parentLevel + 1);
    const size_t source = currentSource(entry) != m_entries.size() ? currentSource(entry) : parentSource;
    std::vector<MenuEntry> children = descendants(source);
    if (children.empty())
        return;
    auto menu = makeMenu(std::move(children), parentLevel + 1, rowIndex, source);
    menu->showAsSubmenu(parent, parent.rowRect(rowIndex));
    m_levels.push_back(std::move(menu));
}

inline void HostMenuBarView::activate(MenuEntry entry) {
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: menu activate title=%s item=%p\n", entry.title.c_str(), entry.item);
    closeAll();
    if (!callbacks().menuItem)
        return;
    void* item = entry.item;
    mayo::App::current().post([item] {
        if (callbacks().menuItem)
            callbacks().menuItem(item);
    });
}

inline void HostMenuBarView::rebuildRoots() {
    m_roots.clear();
    for (size_t i = 0; i < m_entries.size(); ++i)
        if (m_entries[i].depth == 0 && !m_entries[i].hidden())
            m_roots.push_back(i);
}

inline size_t HostMenuBarView::entryIndex(const MenuEntry& entry) const {
    if (entry.source < m_entries.size()) {
        const MenuEntry& now = m_entries[entry.source];
        if (now.depth == entry.depth && now.item == entry.item && now.title == entry.title)
            return entry.source;
    }
    for (size_t i = 0; i < m_entries.size(); ++i)
        if (m_entries[i].depth == entry.depth && m_entries[i].item == entry.item)
            return i;
    for (size_t i = 0; i < m_entries.size(); ++i)
        if (m_entries[i].depth == entry.depth && m_entries[i].title == entry.title)
            return i;
    return m_entries.size();
}

inline size_t HostMenuBarView::currentSource(const MenuEntry& entry) const { return entryIndex(entry); }

inline std::vector<MenuEntry> HostMenuBarView::descendants(size_t source) const {
    std::vector<MenuEntry> out;
    if (source >= m_entries.size())
        return out;
    const int parentDepth = m_entries[source].depth;
    for (size_t i = source + 1; i < m_entries.size(); ++i) {
        const MenuEntry& child = m_entries[i];
        if (child.depth <= parentDepth)
            break;
        if (child.hidden()) {
            // A hidden row is unreachable; take its whole subtree with it.
            while (i + 1 < m_entries.size() && m_entries[i + 1].depth > child.depth)
                ++i;
            continue;
        }
        if (child.depth == parentDepth + 1)
            out.push_back(child);
    }
    return out;
}

inline std::shared_ptr<HostMenuView> HostMenuBarView::makeMenu(std::vector<MenuEntry> rows, size_t level, int parentRow,
                                                               size_t source) {
    auto menu = std::make_shared<HostMenuView>(std::move(rows), *this, level, parentRow, source);
    menu->setDismissHandler([this](HostMenuView* dismissed) { menuDismissed(dismissed); });
    return menu;
}

inline void HostMenuBarView::openRoot(int index) {
    if (m_window && m_window->destroyed)
        return;
    closeAll();
    if (index < 0 || static_cast<size_t>(index) >= m_roots.size() || !host())
        return;
    const size_t source = m_roots[static_cast<size_t>(index)];
    const MenuEntry root = m_entries[source];
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: menu opens root %s\n", root.title.c_str());
    if (callbacks().menuOpens)
        callbacks().menuOpens(nullptr);
    if (m_window && m_window->destroyed)
        return;

    // menuOpens rebuilds the table but should not change the root's position.
    // Match by table position first, then by identity as a safe fallback.
    rebuildRoots();
    size_t rootIndex = m_roots.size();
    for (size_t i = 0; i < m_roots.size(); ++i) {
        if (m_roots[i] == source) {
            rootIndex = i;
            break;
        }
    }
    if (rootIndex == m_roots.size()) {
        const size_t nowSource = currentSource(root);
        for (size_t i = 0; i < m_roots.size(); ++i) {
            if (m_roots[i] == nowSource) {
                rootIndex = i;
                break;
            }
        }
    }
    if (rootIndex == m_roots.size())
        return;
    const size_t menuSource = m_roots[rootIndex];
    std::vector<MenuEntry> rows = descendants(menuSource);
    if (rows.empty())
        return;
    auto menu = makeMenu(std::move(rows), 0, static_cast<int>(rootIndex), menuSource);
    menu->showFromRow(*this, rootRect(rootIndex));
    m_levels.push_back(std::move(menu));
}

inline size_t HostMenuBarView::levelOf(HostMenuView* menu) const {
    for (size_t i = 0; i < m_levels.size(); ++i)
        if (m_levels[i].get() == menu)
            return i;
    return 0;
}

inline int HostMenuBarView::rootOfOpenMenu() const {
    if (m_levels.empty() || !m_levels.front())
        return -1;
    const size_t source = m_levels.front()->sourceIndex();
    for (size_t i = 0; i < m_roots.size(); ++i)
        if (m_roots[i] == source)
            return static_cast<int>(i);
    return m_levels.front()->parentRow();
}

inline int HostMenuBarView::rootAt(mayo::Point p) const {
    const mayo::Rect r = frame();
    if (p.y < r.y || p.y > r.bottom())
        return -1;
    for (size_t i = 0; i < m_roots.size(); ++i)
        if (rootRect(i).contains(p))
            return static_cast<int>(i);
    return -1;
}

}  // namespace mayo_host
