// SPDX-License-Identifier: GPL-3.0-only
// Native Mayonnaise host: windows, input, and the HostView that calls the
// Mach-O application's drawing callback.

#include "host_view.hpp"

#include "app.hpp"
#include "graphics.hpp"
#include "input.hpp"
#include "popup_view.hpp"
#include "types.hpp"

#include <core/app_impl.hpp>
#include <core/window_impl.hpp>
#include <core/window_root.hpp>
#include <render/image_io.hpp>

#include <mayonnaise/theme.hpp>
#include <mayonnaise/widgets/checkbox.hpp>
#include <mayonnaise/widgets/slider.hpp>
#include <mayonnaise/widgets/toggle.hpp>

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

namespace mayo_host {

namespace {

std::unordered_map<mayo::Window*, reef_ui_window*> g_windows;
// AppKit keeps NSWindow pointers after -orderOut. Never free a reef_ui_window
// while a translated frame may still be executing; retain destroyed shells.
std::vector<reef_ui_window*> g_destroyedWindows;

mayo::CursorShape cursorShape(int cursor) {
    switch (cursor) {
    case 1: return mayo::CursorShape::PointingHand;
    case 2: return mayo::CursorShape::IBeam;
    case 6: return mayo::CursorShape::NotAllowed;
    case 7: return mayo::CursorShape::ResizeHorizontal;
    case 8: return mayo::CursorShape::ResizeVertical;
    default: return mayo::CursorShape::Arrow;
    }
}

}  // namespace

reef_ui_window* HostView::reefWindowOf(const mayo::Window& window) {
    const auto it = g_windows.find(const_cast<mayo::Window*>(&window));
    return it == g_windows.end() ? nullptr : it->second;
}

namespace {

SDL_Window* sdlWindowOf(reef_ui_window* window) {
    if (!window || !window->window)
        return nullptr;
    auto* platform = window->window->impl().platformWindow.get();
    return platform ? SDL_GetWindowFromID(platform->id()) : nullptr;
}

void moveToScreenPosition(reef_ui_window* window, double x, double y) {
    if (!window || !window->window)
        return;
    auto* platform = window->window->impl().platformWindow.get();
    if (!platform)
        return;
    SDL_Window* sdl = SDL_GetWindowFromID(platform->id());
    if (!sdl)
        return;
    const float factor = platform->pointsPerWindowUnit();
    SDL_SetWindowPosition(sdl, static_cast<int>(x / (factor > 0 ? factor : 1)),
                          static_cast<int>(y / (factor > 0 ? factor : 1)));
}

void movePopup(reef_ui_window* window) {
    if (!window || !window->window || !(window->flags & 1) || !window->parent)
        return;
    auto* parentPlatform = window->parent->window ? window->parent->window->impl().platformWindow.get() : nullptr;
    double x = window->anchor.x;
    double y = window->anchor.y;
    if (parentPlatform) {
        const float factor = parentPlatform->pointsPerWindowUnit();
        const double scale = factor > 0 ? factor : 1;
        if (SDL_Window* sdl = SDL_GetWindowFromID(parentPlatform->id())) {
            int px = 0, py = 0;
            SDL_GetWindowPosition(sdl, &px, &py);
            x = px + x / scale;
            y = py + y / scale;
        }
    }
    moveToScreenPosition(window, x, y);
}

}  // namespace

namespace {

mayo::Rect mayoControlFrame(NativeControlKind kind, const mayo::Rect& appRect) {
    const auto& metrics = mayo::theme().metrics;
    if (kind == NativeControlKind::Checkbox) {
        const float size = metrics.checkboxSize;
        return {appRect.x + (appRect.width - size) * 0.5f, appRect.y + (appRect.height - size) * 0.5f, size, size};
    }
    if (kind == NativeControlKind::Toggle) {
        // The app paints a 36x16 switch; Mayo's switch is larger. Centre the
        // native control on the same track so labels and rows keep their layout.
        return {appRect.x + (appRect.width - metrics.toggleWidth) * 0.5f,
                appRect.y + (appRect.height - metrics.toggleHeight) * 0.5f, metrics.toggleWidth,
                metrics.toggleHeight};
    }
    const float height = std::max(appRect.height, metrics.sliderKnobHeight);
    return {appRect.x, appRect.y + (appRect.height - height) * 0.5f, appRect.width, height};
}

bool sameControlRect(const mayo::Rect& a, const mayo::Rect& b) {
    return std::abs(a.x - b.x) < 2.5f && std::abs(a.y - b.y) < 2.5f && std::abs(a.width - b.width) < 2.5f &&
           std::abs(a.height - b.height) < 2.5f;
}

/// A Mayo control owns its own pointer event. Forward the click position to the
/// app's real pointer callback so its setting and redraw stay the source of truth.
void forwardPointerClick(reef_ui_window* window, mayo::Point windowPoint) {
    if (!window || window->destroyed || !window->view || !callbacks().pointer)
        return;
    const mayo::Point at = window->view->toAppPoint(windowPoint);
    callbacks().pointer(window->context, at.x, at.y, 0, 0, 1, 0);
    callbacks().pointer(window->context, at.x, at.y, 1, 0, 1, 0);
}

void forwardNativeControlClick(reef_ui_window* window, const mayo::Rect& rect) {
    forwardPointerClick(window, {rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f});
}

const char* nativeControlName(NativeControlKind kind) {
    switch (kind) {
    case NativeControlKind::Checkbox: return "checkbox";
    case NativeControlKind::Toggle: return "toggle";
    case NativeControlKind::Slider: return "slider";
    }
    return "control";
}

}  // namespace

void HostView::syncGeometry() {
    if (!m_window || !m_window->window)
        return;
    auto& impl = m_window->window->impl();
    // Fullscreen is applied asynchronously by the compositor; keep the state
    // the application requested instead of flickering back on the next frame.
    const bool platformFullscreen = impl.platformWindow->isFullscreen();
    if (platformFullscreen || !m_window->fullscreen)
        m_window->fullscreen = platformFullscreen;
    const mayo::Rect area = m_hasContentRect ? m_contentRect : frame();
    m_window->size = area.size();
    m_window->scale = impl.platformWindow->scale();
    m_window->originX = area.x;
    m_window->originY = m_window->fullscreen ? 0 : area.y;
}

mayo::Point HostView::toLocal(mayo::Point p) const {
    if (!m_window)
        return p;
    return {p.x - static_cast<float>(m_window->originX),
            p.y - static_cast<float>(m_window->originY) - menuBarHeight()};
}

void HostView::arrangeContent(const mayo::Rect& content) {
    if (m_window && m_window->window && m_window->window->impl().platformWindow->isFullscreen())
        m_window->fullscreen = true;
    // macOS keeps the menu bar in fullscreen. CotEditor's menu belongs to the
    // document window, so never collapse the strip just because the platform
    // window is fullscreen: that made File/Edit/View draw but never hit-test.
    const float barHeight = m_menuBar ? kMenuBarHeight : 0.0f;
    const mayo::Rect appArea{content.x, content.y + barHeight, content.width,
                             std::max(0.0f, content.height - barHeight)};
    Widget::arrangeContent(appArea);
    m_contentRect = appArea;
    m_hasContentRect = true;
    if (m_menuBar)
        m_menuBar->arrange({content.x, content.y, content.width, barHeight});
    for (auto& control : m_nativeControls)
        if (control.widget)
            control.widget->arrange(control.frame);
    syncGeometry();
    if (m_window && callbacks().window)
        callbacks().window(m_window->context, 0, m_window->size.width, m_window->size.height);
}

void HostView::draw(mayo::Painter& painter) {
    syncGeometry();
    if (!m_window || !m_window->window || !callbacks().draw)
        return;
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: draw win=%p ctx=%p %.0fx%.0f origin=%.0f,%.0f fullscreen=%d\n",
                     static_cast<void*>(m_window->window), m_window->context, m_window->size.width,
                     m_window->size.height, m_window->originX, m_window->originY, m_window->fullscreen ? 1 : 0);
    reef_ui_gc gc;
    prepareGc(gc, m_window, &painter);
    // prepareGc uses the window origin; the app's canvas starts below the
    // native menu strip. Keep the origin in one place for paints, pointer
    // coordinates and text input.
    gc.origin.f += menuBarHeight();
    collectNativeControlRects(gc.nativeRects);
    const mayo::Size appSize = m_hasContentRect ? m_contentRect.size() : frame().size();
    callbacks().draw(m_window->context, &gc, 0, 0, static_cast<double>(appSize.width),
                     static_cast<double>(appSize.height));
    syncNativeControls(nativeControlsFromPaths(gc.paths));
    cleanupGc(gc);
    // The menu bar and the observed check boxes/switches are real Mayo widgets.
    paintChildren(painter);
}

void HostView::collectNativeControlRects(std::vector<mayo::Rect>& out) const {
    out.clear();
    out.reserve(m_nativeControls.size());
    for (const auto& control : m_nativeControls)
        out.push_back(control.rect);
}

void HostView::syncNativeControls(const std::vector<NativeControlObservation>& observations) {
    std::vector<bool> used(observations.size(), false);
    for (auto slot = m_nativeControls.begin(); slot != m_nativeControls.end();) {
        bool matched = false;
        for (size_t i = 0; i < observations.size(); ++i) {
            const auto& observation = observations[i];
            if (used[i] || observation.kind != slot->kind || !sameControlRect(observation.rect, slot->rect))
                continue;
            slot->rect = observation.rect;
            slot->frame = mayoControlFrame(slot->kind, slot->rect);
            if (slot->widget)
                slot->widget->arrange(slot->frame);
            if (slot->clickRect)
                *slot->clickRect = slot->rect;
            if (slot->view && slot->on != observation.on) {
                slot->updating = true;
                slot->view->setOn(observation.on, false);
                slot->updating = false;
                slot->on = observation.on;
            }
            if (slot->slider && std::abs(slot->value - observation.value) > 0.001f) {
                slot->updating = true;
                slot->slider->setValue(observation.value);
                slot->updating = false;
                slot->value = observation.value;
            }
            used[i] = true;
            matched = true;
            break;
        }
        if (!matched) {
            if (slot->widget)
                removeChild(slot->widget.get());
            slot = m_nativeControls.erase(slot);
        } else {
            ++slot;
        }
    }

    for (size_t i = 0; i < observations.size(); ++i) {
        if (used[i])
            continue;
        const auto& observation = observations[i];
        NativeControlSlot slot;
        slot.kind = observation.kind;
        slot.rect = observation.rect;
        slot.frame = mayoControlFrame(slot.kind, slot.rect);
        slot.on = observation.on;
        slot.value = observation.value;
        slot.clickRect = std::make_shared<mayo::Rect>(slot.rect);
        auto clickRect = slot.clickRect;
        auto onChange = [window = m_window, clickRect](bool) { forwardNativeControlClick(window, *clickRect); };
        if (slot.kind == NativeControlKind::Slider) {
            auto slider = mayo::Slider(observation.value, 0.0f, 1.0f);
            slider.onChange([window = m_window, clickRect](float value) {
                forwardPointerClick(window, {clickRect->x + value * clickRect->width,
                                             clickRect->y + clickRect->height * 0.5f});
            });
            slot.widget = slider.node();
            slot.slider = slider.node();
        } else if (slot.kind == NativeControlKind::Checkbox) {
            auto checkbox = mayo::Checkbox({}, observation.on);
            checkbox.onChange(onChange);
            slot.widget = checkbox.node();
            slot.view = checkbox.node();
        } else {
            auto toggle = mayo::Toggle({}, observation.on);
            toggle.onChange(onChange);
            slot.widget = toggle.node();
            slot.view = toggle.node();
        }
        slot.widget->arrange(slot.frame);
        addChild(slot.widget);
        m_nativeControls.push_back(std::move(slot));
        if (debugEnabled())
            std::fprintf(stderr, "mayo-host: native %s at %.1f,%.1f %.1fx%.1f on=%d value=%.2f\n",
                         nativeControlName(observation.kind), observation.rect.x, observation.rect.y,
                         observation.rect.width, observation.rect.height, observation.on ? 1 : 0, observation.value);
    }
}

bool HostView::onPointerDown(const mayo::PointerEvent& event) {
    if (!m_window || m_window->destroyed)
        return false;
    if (host())
        host()->setFocus(this, true);
    const mayo::Point p = toLocal(event.position);
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: pointer down win=%p ctx=%p at %.0f,%.0f button=%d clicks=%d\n",
                     static_cast<void*>(m_window->window), m_window->context, p.x, p.y,
                     static_cast<int>(event.button), event.clickCount);
    if (callbacks().pointer)
        callbacks().pointer(m_window->context, p.x, p.y, 0, reefButton(event.button), event.clickCount,
                            static_cast<unsigned>(event.modifiers));
    return true;
}

void HostView::onPointerMove(const mayo::PointerEvent& event) {
    if (!m_window || m_window->destroyed || !callbacks().pointer)
        return;
    const mayo::Point p = toLocal(event.position);
    callbacks().pointer(m_window->context, p.x, p.y, 2, reefButton(event.button), 0,
                        static_cast<unsigned>(event.modifiers));
}

void HostView::onPointerUp(const mayo::PointerEvent& event) {
    if (!m_window || m_window->destroyed || !callbacks().pointer)
        return;
    const mayo::Point p = toLocal(event.position);
    callbacks().pointer(m_window->context, p.x, p.y, 1, reefButton(event.button), event.clickCount,
                        static_cast<unsigned>(event.modifiers));
}

void HostView::onPointerEnter() {
    if (m_window && !m_window->destroyed && callbacks().pointer)
        callbacks().pointer(m_window->context, 0, 0, 3, 0, 0, 0);
}

void HostView::onPointerLeave() {
    if (m_window && !m_window->destroyed && callbacks().pointer)
        callbacks().pointer(m_window->context, 0, 0, 4, 0, 0, 0);
}

bool HostView::onScroll(const mayo::ScrollEvent& event) {
    if (!m_window || m_window->destroyed || !callbacks().scroll)
        return false;
    const mayo::Point p = toLocal(event.position);
    const int value120 = event.precise ? 0 : static_cast<int>(event.delta.y * 120);
    const int stop = event.phase == mayo::ScrollPhase::Ended ? 1 : 0;
    callbacks().scroll(m_window->context, p.x, p.y, event.precise ? 1 : 0, stop,
                       static_cast<unsigned>(event.modifiers), 0, value120, 0);
    return true;
}

bool HostView::onKeyDown(const mayo::KeyEvent& event) {
    if (!m_window || m_window->destroyed || !callbacks().key)
        return false;
    const KeyInfo info = keyInfo(event.key, event.modifiers);
    return callbacks().key(m_window->context, 1, info.keysym, info.keycode, info.text,
                           static_cast<unsigned>(event.modifiers), event.repeat ? 1 : 0) != 0;
}

bool HostView::onTextInput(const mayo::TextInputEvent& event) {
    if (!m_window || m_window->destroyed || !callbacks().text)
        return false;
    callbacks().text(m_window->context, event.text.c_str(), "", 0);
    return true;
}

void HostView::onFocusChanged(bool focused) {
    if (!m_window || m_window->destroyed)
        return;
    m_window->active = focused;
    if (callbacks().window)
        callbacks().window(m_window->context, 5, focused ? 1 : 0, 0);
    if (!m_window || !host())
        return;
    if (focused && m_window->acceptsText) {
        mayo::Rect caret = m_window->textCursor;
        caret.y += menuBarHeight();
        host()->setTextInput(true, caret);
    } else {
        host()->setTextInput(false, {});
    }
}

}  // namespace mayo_host

namespace cutefish::reef {

using namespace mayo_host;

void hostWindowShow(reef_ui_window* window);

reef_ui_window* hostWindowCreate(void* context, double width, double height, int flags, reef_ui_window* parent,
                                 double x, double y) {
    using namespace mayo_host;
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: hostWindowCreate %.0fx%.0f flags=%d ctx=%p\n", width, height, flags, context);
    if (!state().app)
        return nullptr;
    if ((flags & 8) && !hostStatusItemsSupported())
        return nullptr;

    // A popup of another reef window is a Mayonnaise overlay, not a second
    // top-level SDL window. This is the same path Finder uses for its context
    // menus: the popup lives inside the parent Mayo window and receives real
    // pointer/key events through the parent's WidgetHost. CotEditor still draws
    // the pixels through its own draw callback.
    if ((flags & 1) && parent) {
        auto* window = new reef_ui_window;
        window->context = context;
        window->size = {static_cast<float>(width), static_cast<float>(height)};
        window->flags = flags;
        window->parent = parent;
        window->anchor = {static_cast<float>(x), static_cast<float>(y)};
        window->transparent = (flags & 2) != 0;
        window->popupView = std::make_shared<HostPopupView>(window);
        window->popupView->setSize(window->size);
        if (debugEnabled())
            std::fprintf(stderr, "mayo-host: hostWindowCreate overlay %.0fx%.0f flags=%d ctx=%p parent=%p anchor=%.0f,%.0f\n",
                         width, height, flags, context, static_cast<void*>(parent), x, y);
        // Reef's popup windows are shown by the toolkit immediately at their
        // placement anchor. Auto-show here too so a host that skipped the
        // separate show call still gets a real, interactive Mayo overlay.
        hostWindowShow(window);
        return window;
    }

    // Dialogs and other top-level windows stay real Mayonnaise windows, with
    // the application painting their whole content.
    // Popups, transparent panels and status items must not get the macOS
    // title strip (the reported "traffic light" window).
    // flags: 1 popup of parent, 2 transparent, 4 without a grab, 8 status item.
    // Transparent document windows still have the application menu.
    const bool popup = parent && (flags & 1);
    const bool statusItem = (flags & 8) != 0;
    mayo::WindowOptions options;
    options.title = popup || statusItem ? "" : "CotEditor";
    options.width = std::max(1, static_cast<int>(width));
    options.height = std::max(1, static_cast<int>(height));
    options.minWidth = 1;
    options.minHeight = 1;
    options.resizable = !popup && !statusItem;

    auto* window = new reef_ui_window;
    window->context = context;
    window->size = {static_cast<float>(width), static_cast<float>(height)};
    window->flags = flags;
    window->parent = parent;
    window->anchor = {static_cast<float>(x), static_cast<float>(y)};
    window->transparent = (flags & 2) != 0;
    // Dialogs, sheets, status items, popups and secondary windows have no
    // application menu in AppKit. Draw the menu strip only in the first
    // ordinary document window; every other window paints its full content.
    const bool wantsMenuBar = !popup && !statusItem && !parent && !state().menuWindow;
    window->hasMenuBar = wantsMenuBar;
    if (wantsMenuBar)
        state().menuWindow = window;
    window->window = &state().app->createWindow(options);
    // Reef apps paint their own title bar and menu backgrounds. Mayo's client
    // chrome would otherwise add traffic lights and a themed strip on top.
    window->window->setChromeHidden(true);
    window->window->setTitleVisible(false);
    window->window->impl().root->setBackground(mayo::Color::transparent());
    window->view = std::make_shared<HostView>(window, wantsMenuBar);
    window->window->setContent(window->view);
    if (popup && (flags & 1))
        movePopup(window);
    g_windows[window->window] = window;

    window->window->onCloseRequested([window] {
        if (callbacks().window)
            callbacks().window(window->context, 1, 0, 0);
        return true;
    });
    mayo::Window* mayoWindow = window->window;
    window->window->onClosed([mayoWindow, window] {
        g_windows.erase(mayoWindow);
        if (state().menuWindow == window)
            state().menuWindow = nullptr;
    });
    return window;
}

void hostWindowDestroy(reef_ui_window* window) {
    if (!window || window->destroyed)
        return;
    window->destroyed = true;
    if (state().menuWindow == window)
        state().menuWindow = nullptr;
    if (window->popupView) {
        if (window->popupView->isShown())
            window->popupView->dismiss();
        window->popupView.reset();
    }
    mayo::Window* mayoWindow = window->window;
    window->window = nullptr;
    mayo_host::g_windows.erase(mayoWindow);
    mayo_host::g_destroyedWindows.push_back(window);
    if (window->view) {
        window->view->detach();
        window->view->setHidden(true);
    }
    if (mayoWindow)
        mayoWindow->close();
}

void hostWindowSetTitle(reef_ui_window* window, const char* title) {
    if (window && window->window && title)
        window->window->setTitle(title);
}

void hostWindowResize(reef_ui_window* window, double width, double height) {
    if (!window)
        return;
    if (window->popupView) {
        window->size = {static_cast<float>(width), static_cast<float>(height)};
        window->popupView->setSize(window->size);
        mayo_host::wakeLoop();
        return;
    }
    if (!window->window)
        return;
    window->window->setSize({static_cast<float>(width), static_cast<float>(height)});
    window->size = {static_cast<float>(width), static_cast<float>(height)};
    if (window->view)
        window->view->invalidateLayout();
}

void hostWindowSetMinimumSize(reef_ui_window* window, double width, double height) {
    if (window && window->window)
        window->window->setMinimumSize({static_cast<float>(width), static_cast<float>(height)});
}

void hostWindowSetMaximumSize(reef_ui_window*, double, double) {}

void hostWindowShow(reef_ui_window* window) {
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: hostWindowShow %p popup=%d shown=%d\n", static_cast<void*>(window),
                     window ? (window->popupView ? 1 : 0) : -1,
                     window && window->popupView ? (window->popupView->isShown() ? 1 : 0) : -1);
    if (!window)
        return;
    window->visible = true;
    if (window->popupView) {
        mayo::Widget* anchor = nullptr;
        if (window->parent && window->parent->popupView && window->parent->popupView->isShown())
            anchor = window->parent->popupView.get();
        else if (window->parent && window->parent->view)
            anchor = window->parent->view.get();
        if (anchor && !window->popupView->isShown()) {
            // The app gives anchors in its own coordinate space. A top-level
            // HostView reserves the menu bar, so add its origin; a nested popup
            // is already positioned in window points, so add its frame origin.
            float anchorX = window->anchor.x;
            float anchorY = window->anchor.y;
            if (window->parent && window->parent->popupView && window->parent->popupView->isShown()) {
                const mayo::Rect frame = window->parent->popupView->frame();
                anchorX += frame.x;
                anchorY += frame.y;
            } else if (window->parent) {
                anchorX += static_cast<float>(window->parent->originX);
                anchorY += static_cast<float>(window->parent->originY);
                if (auto* view = dynamic_cast<HostView*>(window->parent->view.get()))
                    anchorY += view->menuBarHeight();
            }
            if (debugEnabled())
                std::fprintf(stderr, "mayo-host: show popup ctx=%p anchor=%.0f,%.0f size=%.0fx%.0f\n",
                             window->context, anchorX, anchorY, window->size.width, window->size.height);
            window->popupView->showAt(*anchor, {anchorX, anchorY, 1, 1}, window->size);
            if (mayo::WidgetHost* host = anchor->host())
                host->setFocus(window->popupView.get(), true);
        }
        if (callbacks().window) {
            callbacks().window(window->context, 2, 1, 0);
            callbacks().window(window->context, 0, window->size.width, window->size.height);
        }
        mayo_host::wakeLoop();
        return;
    }
    if (!window->window)
        return;
    if (SDL_Window* sdl = mayo_host::sdlWindowOf(window))
        SDL_ShowWindow(sdl);
    window->window->raise();
    if (window->view && window->view->host())
        window->view->host()->setFocus(window->view.get(), true);
    if (callbacks().window) {
        callbacks().window(window->context, 2, 1, 0);
        callbacks().window(window->context, 0, window->size.width, window->size.height);
    }
    mayo_host::wakeLoop();
}

void hostWindowRequestPaint(reef_ui_window* window) {
    if (!window)
        return;
    if (window->popupView) {
        window->popupView->invalidate();
    } else if (window->view) {
        window->view->invalidate();
    }
    mayo_host::wakeLoop();
}

void hostWindowRequestPaintRect(reef_ui_window* window, double, double, double, double) {
    hostWindowRequestPaint(window);
}

void hostWindowRequestLayout(reef_ui_window* window) {
    if (window) {
        if (window->popupView)
            window->popupView->invalidateLayout();
        else if (window->view)
            window->view->invalidateLayout();
    }
    mayo_host::wakeLoop();
}

void hostWindowSize(reef_ui_window* window, double* width, double* height) {
    if (!window) {
        *width = *height = 0;
        return;
    }
    *width = window->size.width;
    *height = window->size.height;
}

double hostWindowScale(reef_ui_window* window) { return window ? window->scale : 1; }

int hostWindowIsActive(reef_ui_window* window) { return window && window->active ? 1 : 0; }

void hostWindowActivate(reef_ui_window* window) {
    if (window && window->window)
        window->window->raise();
}

void hostWindowStartMove(reef_ui_window*) {}

void hostWindowMinimize(reef_ui_window* window) {
    if (window && window->window)
        window->window->impl().platformWindow->minimize();
}

void hostWindowHideApplication(reef_ui_window* window) { hostWindowHide(window); }

void hostWindowHide(reef_ui_window* window) {
    if (!window)
        return;
    window->visible = false;
    if (window->popupView) {
        if (window->popupView->isShown())
            window->popupView->dismiss();
        return;
    }
    if (SDL_Window* sdl = mayo_host::sdlWindowOf(window))
        SDL_HideWindow(sdl);
}

void hostWindowSetMaximized(reef_ui_window* window, int maximized) {
    if (!window || !window->window)
        return;
    auto* platform = window->window->impl().platformWindow.get();
    if (platform->isMaximized() != (maximized != 0))
        platform->toggleMaximize();
    if (callbacks().window)
        callbacks().window(window->context, 4, maximized, 0);
}

void hostWindowSetFullScreen(reef_ui_window* window, int fullScreen) {
    if (!window || !window->window)
        return;
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: hostWindowSetFullScreen %p %d visible=%d\n",
                     static_cast<void*>(window->window), fullScreen, window->visible ? 1 : 0);
    // CotEditor restores a fullscreen document on launch. The windowed test
    // runner opts out of that first request only: an explicit later toggle
    // (View > Full Screen, Ctrl+Cmd+F) still reaches the real window.
    static const bool suppressLaunch = [] {
        const char* value = std::getenv("REEF_NO_FULLSCREEN");
        return value && *value && std::strcmp(value, "0") != 0;
    }();
    if (suppressLaunch && fullScreen && !window->visible) {
        window->fullscreen = false;
        if (callbacks().window)
            callbacks().window(window->context, 4, 0, 1);
        return;
    }
    window->window->setFullscreen(fullScreen != 0);
    window->fullscreen = fullScreen != 0;
    window->originY = 0;
    if (window->view)
        window->view->invalidateLayout();
    if (callbacks().window)
        callbacks().window(window->context, 4, fullScreen, 1);
    mayo_host::wakeLoop();
}

void hostWindowSetCursor(reef_ui_window* window, int cursor) {
    if (!window)
        return;
    if (window->cursor != cursor) {
        window->cursor = cursor;
        window->cursorChanges++;
    }
    if (window->popupView && window->popupView->host())
        window->popupView->host()->setCursor(mayo_host::cursorShape(cursor));
    else if (window->view && window->view->host())
        window->view->host()->setCursor(mayo_host::cursorShape(cursor));
}

int hostWindowCursor(reef_ui_window* window, int* changes) {
    if (changes)
        *changes = window ? window->cursorChanges : 0;
    return window ? window->cursor : 0;
}

void hostWindowSetTextInput(reef_ui_window* window, int accepts, double x, double y, double width, double height) {
    if (!window)
        return;
    window->acceptsText = accepts != 0;
    window->textCursor = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(width),
                          static_cast<float>(height)};
    mayo::WidgetHost* host = nullptr;
    if (window->popupView && window->popupView->host())
        host = window->popupView->host();
    else if (window->view && window->view->host())
        host = window->view->host();
    if (host) {
        mayo::Rect caret = window->textCursor;
        caret.x += static_cast<float>(window->originX);
        caret.y += static_cast<float>(window->originY);
        if (!window->popupView) {
            if (auto* view = dynamic_cast<HostView*>(window->view.get()))
                caret.y += view->menuBarHeight();
        }
        host->setTextInput(window->acceptsText, caret);
    }
}

int hostWindowAcceptsTextInput(reef_ui_window* window) { return window && window->acceptsText ? 1 : 0; }

int hostWindowSavePng(reef_ui_window* window, const char* path) {
    if (!window || !window->window || !path)
        return 0;
    window->window->impl().render();
    int width = 0, height = 0;
    auto pixels = state().app->impl().renderer->readPixels(width, height);
    return mayo::render::writePng(path, width, height, std::move(pixels)) ? 1 : 0;
}

void hostTestPointer(reef_ui_window* window, int type, double x, double y, int button) {
    if (window && callbacks().pointer)
        callbacks().pointer(window->context, x, y, type, button, 1, 0);
}

void hostTestKey(reef_ui_window* window, unsigned key, unsigned modifiers) {
    if (window && callbacks().key)
        callbacks().key(window->context, 1, key, key, "", modifiers, 0);
}

void hostTestText(reef_ui_window* window, const char* text) {
    if (window && callbacks().text)
        callbacks().text(window->context, text, "", 0);
}

void hostTestScale(reef_ui_window* window, double scale) {
    if (!window)
        return;
    window->scale = scale;
    if (callbacks().window)
        callbacks().window(window->context, 3, scale, 0);
}

namespace {

void armFrameClock(const std::shared_ptr<FrameClockState>& state, uint64_t generation) {
    mayo::App::current().after(state->interval, [state, generation] {
        if (!state->running.load() || generation != state->generation)
            return;
        if (state->callback)
            state->callback(state->context);
        mayo_host::wakeLoop();
        armFrameClock(state, generation);
    });
}

}  // namespace

reef_ui_frame_clock* hostFrameClockCreate(reef_ui_window* window, void (*callback)(void*), void* context) {
    auto* clock = new reef_ui_frame_clock;
    clock->state->callback = callback;
    clock->state->context = context;
    return clock;
}

void hostFrameClockStart(reef_ui_frame_clock* clock) {
    if (!clock || !clock->state)
        return;
    const auto state = clock->state;
    if (state->running.exchange(true))
        return;
    const uint64_t generation = ++state->generation;
    armFrameClock(state, generation);
}

void hostFrameClockStop(reef_ui_frame_clock* clock) {
    if (!clock || !clock->state)
        return;
    clock->state->running.store(false);
    ++clock->state->generation;
}

void hostFrameClockDestroy(reef_ui_frame_clock* clock) {
    if (!clock)
        return;
    if (clock->state) {
        clock->state->running.store(false);
        ++clock->state->generation;
    }
    delete clock;
}

void hostWindowSetPlacement(reef_ui_window* window, int placement) {
    if (window)
        window->placement = placement;
}

int hostWindowPlacement(reef_ui_window* window) { return window ? window->placement : 0; }

int hostStatusItemsSupported() { return 0; }

void hostWindowSetUserResizable(reef_ui_window* window, int) {
    if (window && window->window)
        window->window->impl().platformWindow->setMinimumSize(0, 0);
}

void hostWindowSetCastsShadow(reef_ui_window*, int) {}

void hostWindowSetAlwaysOnTop(reef_ui_window*, int) {}

void hostWindowSetOpacity(reef_ui_window* window, double opacity) {
    if (window)
        window->opacity = opacity;
}

void hostWindowSetBackgroundBlur(reef_ui_window* window, int blurred) {
    if (window)
        window->blurred = blurred != 0;
}

void hostWindowSetContext(reef_ui_window* window, void* context) {
    if (window)
        window->context = context;
}

void hostWindowScroll(reef_ui_window* window, double, double, double, double, double dx, double dy) {
    if (window && callbacks().scroll)
        callbacks().scroll(window->context, dx, dy, 1, 0, 0, 0, 0, 0);
}

void hostWindowSetPosition(reef_ui_window* window, double x, double y) {
    if (!window)
        return;
    window->position = {static_cast<float>(x), static_cast<float>(y)};
    window->positioned = true;
    if (window->popupView) {
        window->anchor = window->position;
        window->popupView->setAnchor(window->anchor);
        return;
    }
    mayo_host::moveToScreenPosition(window, x, y);
}

int hostWindowPosition(reef_ui_window* window, double* x, double* y) {
    if (!window)
        return 0;
    *x = window->position.x;
    *y = window->position.y;
    return window->positioned ? 1 : 0;
}

void hostWindowSetTransientParent(reef_ui_window* window, reef_ui_window* parent) {
    if (window)
        window->parent = parent;
}

void hostWindowSetLevel(reef_ui_window*, int) {}

void hostWindowHoldPresentation(reef_ui_window* window, int hold) {
    if (window)
        window->held = hold != 0;
}

int hostWindowIsTransparent(reef_ui_window* window) { return window && window->transparent ? 1 : 0; }

void hostWindowSetInputTransparent(reef_ui_window*, int) {}

void hostWindowFrameStatistics(reef_ui_window*, uint64_t* rendered, uint64_t* presented, uint64_t* discarded) {
    if (rendered)
        *rendered = 1;
    if (presented)
        *presented = 1;
    if (discarded)
        *discarded = 0;
}

double hostWindowCornerRadius() { return 12; }

void hostWindowSetCursorImage(reef_ui_window*, const void*, int, int, int, double, double) {}

void hostWindowActivateWithToken(reef_ui_window* window, const char*) { hostWindowActivate(window); }

// Return 1 to claim primary-instance ownership. Returning 0 makes the AppKit
// layer treat this process as a forwarded launch and terminate immediately.
int hostInstanceClaim(const char*, int, int, const char* const*) { return 1; }

void hostInstanceSetShownInDock(int) {}

void hostSetActivationToken(const char*) {}

void hostGpuWorkIssued(const char*, const char*) {}

void hostGpuWorkMeasured(const char*, const char*, int, int, double, double) {}

double hostWindowOutputScale(reef_ui_window* window) { return hostWindowScale(window); }

reef_ui_scroller* hostScrollerCreate(reef_ui_window*, const reef_ui_scroller_callbacks* callbacks) {
    auto* scroller = new reef_ui_scroller;
    if (callbacks)
        scroller->callbacks = *callbacks;
    return scroller;
}

void hostScrollerDestroy(reef_ui_scroller* scroller) { delete scroller; }

int hostScrollerScroll(reef_ui_scroller* scroller, double deltaX, double deltaY, int, int, int, int, unsigned, unsigned) {
    if (!scroller || !scroller->callbacks.axes || !scroller->callbacks.position || !scroller->callbacks.applyPosition)
        return 0;
    reef_ui_scroll_axis horizontal{}, vertical{};
    scroller->callbacks.axes(scroller->callbacks.context, &horizontal, &vertical);
    double x = 0, y = 0;
    scroller->callbacks.position(scroller->callbacks.context, &x, &y);
    if (horizontal.enabled)
        x = std::clamp(x + deltaX, horizontal.minimum, std::max(horizontal.minimum, horizontal.maximum - horizontal.viewport));
    if (vertical.enabled)
        y = std::clamp(y + deltaY, vertical.minimum, std::max(vertical.minimum, vertical.maximum - vertical.viewport));
    scroller->callbacks.applyPosition(scroller->callbacks.context, x, y);
    return 1;
}

void hostScrollerSetElastic(reef_ui_scroller*, int) {}

void hostScrollerViewMoved(reef_ui_scroller*) {}

int hostScrollerIsActive(reef_ui_scroller*) { return 0; }

}  // namespace cutefish::reef
