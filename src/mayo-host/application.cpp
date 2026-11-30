// SPDX-License-Identifier: GPL-3.0-only
// Native Mayonnaise host: application startup and the bridge from the reef
// loop descriptor to Mayonnaise's event pump.

#include "app.hpp"
#include "host_view.hpp"
#include "popup_view.hpp"
#include "types.hpp"

#include <core/app_impl.hpp>
#include <core/window_impl.hpp>

#include <SDL3/SDL.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <thread>

namespace mayo_host {

namespace {

AppState g_state;
reef_ui_callbacks g_callbacks{};

std::string appName(const char* identifier) {
    if (!identifier || !*identifier)
        return "reef-appkit";
    std::string name(identifier);
    const size_t dot = name.rfind('.');
    if (dot != std::string::npos && dot + 1 < name.size())
        name = name.substr(dot + 1);
    for (char& c : name) {
        if (c == '/' || c == '\\')
            c = '-';
    }
    return name;
}

int displayCount() {
    int count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&count);
    std::free(displays);
    return count;
}

SDL_DisplayID displayId(int index) {
    int count = 0;
    SDL_DisplayID* displays = SDL_GetDisplays(&count);
    if (!displays || index < 0 || index >= count) {
        std::free(displays);
        return 0;
    }
    const SDL_DisplayID id = displays[index];
    std::free(displays);
    return id;
}

int displaySize(double* width, double* height) {
    SDL_Rect bounds{};
    if (SDL_GetDisplayBounds(displayId(0), &bounds)) {
        *width = bounds.w;
        *height = bounds.h;
    } else {
        *width = 1024;
        *height = 768;
    }
    return displayCount();
}

}  // namespace

AppState& state() { return g_state; }
reef_ui_callbacks& callbacks() { return g_callbacks; }

void wakeLoop() {
    if (g_state.eventFd < 0)
        return;
    const uint64_t one = 1;
    ssize_t ignored = ::write(g_state.eventFd, &one, sizeof one);
    (void)ignored;
}

void startWakeThread() {
    if (g_state.wakeThread.joinable())
        return;
    g_state.stop = false;
    g_state.wakeThread = std::thread([] {
        while (!g_state.stop.load(std::memory_order_relaxed)) {
            wakeLoop();
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
        }
    });
}

void stopWakeThread() {
    g_state.stop = true;
    wakeLoop();
    if (g_state.wakeThread.joinable())
        g_state.wakeThread.join();
}

}  // namespace mayo_host

namespace cutefish::reef {

using mayo_host::displayCount;
using mayo_host::displayId;

int hostInitialize(int, const char* const*, const char* identifier, const reef_ui_callbacks* given) {
    using namespace mayo_host;
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: hostInitialize\n");
    if (!given)
        return 1;
    g_callbacks = *given;

    g_state.eventFd = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (g_state.eventFd < 0)
        return 1;

    const std::string name = appName(identifier);
    g_state.identifier = identifier ? identifier : "";
    try {
        g_state.app = std::make_unique<mayo::App>(name, g_state.identifier);
    } catch (...) {
        return 1;
    }
    auto& impl = g_state.app->impl();
    impl.running = true;
    impl.startTime = mayo::platform::Platform::now();
    // Reef's appearance is decided by the application through hostSetDark().
    // Mayo's default follows the desktop, which made native overlays dark while
    // the app painted itself light (black text on a dark control). Start in the
    // app's light palette; hostSetDark() switches the whole widget tree later.
    g_state.app->setAppearanceMode(mayo::AppearanceMode::Light);
    impl.refreshAppearance(true);
    if (mayo_host::debugEnabled())
        std::fprintf(stderr, "mayo-host: appearance=%s\n", mayo::theme().isDark() ? "dark" : "light");
    startWakeThread();
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: initialized\n");
    return 0;
}

int hostLoopDescriptor() { return mayo_host::g_state.eventFd; }

namespace {

/// Drive the real widget tree with synthetic pointer events. This is only a
/// diagnostic hook: it uses the same EventDispatcher as SDL events, so a menu
/// that opens here is a menu a click can open.
void runUiTest() {
    using namespace mayo_host;
    auto& app = mayo::App::current().impl();
    mayo::Window* target = nullptr;
    reef_ui_window* reef = nullptr;
    for (auto& candidate : app.windows) {
        if (auto* found = HostView::reefWindowOf(*candidate)) {
            if (!found->destroyed && found->window == candidate.get() && found->view) {
                target = candidate.get();
                reef = found;
                break;
            }
        }
    }
    std::shared_ptr<HostMenuBarView> bar;
    for (auto& weak : state().menuBars)
        if (bar = weak.lock())
            break;
    if (!target || !reef || !bar || bar->window() != reef || !target->impl().dispatcher.root()) {
        static int tries = 0;
        if (++tries < 20)
            mayo::App::current().after(0.25, runUiTest);
        else
            std::fprintf(stderr, "mayo-host: UI test could not find a live menu bar\n");
        return;
    }

    auto& dispatcher = target->impl().dispatcher;
    const mayo::Rect root = bar->rootRect(1);
    const mayo::Point at{root.center().x, root.center().y};
    std::fprintf(stderr, "mayo-host: UI test bar frame=%.0f,%.0f %.0fx%.0f root=%.0f,%.0f %.0fx%.0f\n",
                 bar->frame().x, bar->frame().y, bar->frame().width, bar->frame().height, root.x, root.y, root.width,
                 root.height);
    std::fprintf(stderr, "mayo-host: UI test hit=%p overlays=%zu\n", static_cast<void*>(dispatcher.hitTest(at)),
                 dispatcher.overlays().size());
    dispatcher.pointerMove(mayo::PointerEvent{at, mayo::MouseButton::None, 0, mayo::Modifiers::None});
    dispatcher.pointerDown(mayo::PointerEvent{at, mayo::MouseButton::Left, 1, mayo::Modifiers::None});
    dispatcher.pointerUp(mayo::PointerEvent{at, mayo::MouseButton::Left, 1, mayo::Modifiers::None});
    target->impl().layout();
    std::fprintf(stderr, "mayo-host: UI test after root click overlays=%zu\n", dispatcher.overlays().size());
    if (dispatcher.overlays().empty())
        return;

    auto* menu = dynamic_cast<HostMenuView*>(dispatcher.overlays().back().get());
    if (menu) {
        int submenu = -1;
        const auto& rows = menu->rows();
        for (size_t i = 0; i < rows.size(); ++i)
            if (menu->rowHasSubmenu(i)) {
                submenu = static_cast<int>(i);
                break;
            }
        if (submenu >= 0) {
            const mayo::Rect parentRow = menu->rowRect(submenu);
            const mayo::Point hover{parentRow.center().x, parentRow.center().y};
            dispatcher.pointerMove(mayo::PointerEvent{hover, mayo::MouseButton::None, 0, mayo::Modifiers::None});
            target->impl().layout();
            std::fprintf(stderr, "mayo-host: UI test after submenu hover overlays=%zu\n", dispatcher.overlays().size());
            dispatcher.keyDown(mayo::KeyEvent{mayo::Key::Escape, mayo::Modifiers::None, false});
            if (dispatcher.overlays().empty()) {
                dispatcher.pointerDown(mayo::PointerEvent{at, mayo::MouseButton::Left, 1, mayo::Modifiers::None});
                dispatcher.pointerUp(mayo::PointerEvent{at, mayo::MouseButton::Left, 1, mayo::Modifiers::None});
                target->impl().layout();
            }
        }
    }

    if (dispatcher.overlays().empty()) {
        std::fprintf(stderr, "mayo-host: UI test menu vanished before item click\n");
        return;
    }
    menu = dynamic_cast<HostMenuView*>(dispatcher.overlays().back().get());
    const mayo::Rect row = menu ? menu->rowRect(0) : dispatcher.overlays().back()->frame();
    const mayo::Point item{row.center().x, row.center().y};
    std::fprintf(stderr, "mayo-host: UI test menu=%p row=%.0f,%.0f %.0fx%.0f hit=%p\n",
                 static_cast<void*>(menu), row.x, row.y, row.width, row.height,
                 static_cast<void*>(dispatcher.hitTest(item)));
    dispatcher.pointerMove(mayo::PointerEvent{item, mayo::MouseButton::None, 0, mayo::Modifiers::None});
    dispatcher.pointerDown(mayo::PointerEvent{item, mayo::MouseButton::Left, 1, mayo::Modifiers::None});
    dispatcher.pointerUp(mayo::PointerEvent{item, mayo::MouseButton::Left, 1, mayo::Modifiers::None});
    std::fprintf(stderr, "mayo-host: UI test after item click overlays=%zu\n", dispatcher.overlays().size());

    // Right-click in the document must reach the app and let it create its own popup.
    const mayo::Point right{400, 300};
    dispatcher.pointerMove(mayo::PointerEvent{right, mayo::MouseButton::None, 0, mayo::Modifiers::None});
    dispatcher.pointerDown(mayo::PointerEvent{right, mayo::MouseButton::Right, 1, mayo::Modifiers::None});
    dispatcher.pointerUp(mayo::PointerEvent{right, mayo::MouseButton::Right, 1, mayo::Modifiers::None});
    target->impl().layout();
    std::fprintf(stderr, "mayo-host: UI test after right click overlays=%zu\n", dispatcher.overlays().size());
    // CotEditor creates its context menu through a posted callback, so let the
    // event loop run before clicking the overlay it created.
    mayo::App::current().after(0.4, [win = target] {
        auto& d = win->impl().dispatcher;
        std::fprintf(stderr, "mayo-host: UI test popup phase overlays=%zu\n", d.overlays().size());
        if (d.overlays().empty())
            return;
        auto* popup = dynamic_cast<HostPopupView*>(d.overlays().back().get());
        const mayo::Rect f = d.overlays().back()->frame();
        std::fprintf(stderr, "mayo-host: UI test popup=%p frame=%.0f,%.0f %.0fx%.0f\n", static_cast<void*>(popup), f.x,
                     f.y, f.width, f.height);
        const mayo::Point click{f.x + std::min(20.0f, f.width * 0.5f), f.y + std::min(12.0f, f.height * 0.5f)};
        d.pointerMove(mayo::PointerEvent{click, mayo::MouseButton::None, 0, mayo::Modifiers::None});
        d.pointerDown(mayo::PointerEvent{click, mayo::MouseButton::Left, 1, mayo::Modifiers::None});
        d.pointerUp(mayo::PointerEvent{click, mayo::MouseButton::Left, 1, mayo::Modifiers::None});
    });
}

/// Open an app-created panel through the real native menu activation callback.
/// These are diagnostic hooks for panels such as Print and Settings, not fake UI.
void runCommandTest(const char* root, const char* item, const char* label) {
    using namespace mayo_host;
    static int tries = 0;
    for (auto& weak : state().menuBars) {
        if (auto bar = weak.lock()) {
            if (bar->window() && !bar->window()->destroyed && bar->activateCommand(root, item)) {
                std::fprintf(stderr, "mayo-host: %s test activated real menu command\n", label);
                return;
            }
        }
    }
    if (++tries < 20)
        mayo::App::current().after(0.25, [=] { runCommandTest(root, item, label); });
    else
        std::fprintf(stderr, "mayo-host: %s test could not find %s > %s\n", label, root, item);
}

void runPrintTest() { runCommandTest("File", "Print", "print"); }

void runSettingsTest() { runCommandTest("CotEditor", "Settings", "settings"); }

/// Click a tab in the real Settings window through the same dispatcher as a
/// pointer event. The app's pointer callback and subsequent redraw tell us
/// whether the tab is hit, not just rendered.
void clickSettingsTab(int index) {
    using namespace mayo_host;
    mayo::Window* target = nullptr;
    reef_ui_window* reef = nullptr;
    for (auto& candidate : mayo::App::current().impl().windows) {
        if (auto* found = HostView::reefWindowOf(*candidate)) {
            if (found->destroyed || found->window != candidate.get() || !found->view)
                continue;
            if (found->size.width >= 500 && found->size.width <= 800 && found->size.height >= 400) {
                target = candidate.get();
                reef = found;
                break;
            }
        }
    }
    if (!target || !reef || !target->impl().dispatcher.root()) {
        static int tries = 0;
        if (++tries < 20)
            mayo::App::current().after(0.25, [index] { clickSettingsTab(index); });
        else
            std::fprintf(stderr, "mayo-host: settings tab test could not find settings window\n");
        return;
    }
    // Tab label origins captured from the app's own draw callbacks.
    static const struct {
        const char* name;
        float x;
    } kTabs[] = {{"General", 40},      {"Appearance", 105}, {"Window", 180},      {"Edit", 245},
                 {"Mode", 300},        {"Format", 355},     {"Snippets", 410},    {"Shortcuts", 475},
                 {"Integration", 550}};
    if (index < 0 || index >= static_cast<int>(std::size(kTabs)))
        return;
    const mayo::Point at{kTabs[index].x, 72.0f};
    auto& dispatcher = target->impl().dispatcher;
    std::fprintf(stderr, "mayo-host: settings tab test %s at %.0f,%.0f hit=%p\n", kTabs[index].name, at.x, at.y,
                 static_cast<void*>(dispatcher.hitTest(at)));
    dispatcher.pointerMove(mayo::PointerEvent{at, mayo::MouseButton::None, 0, mayo::Modifiers::None});
    dispatcher.pointerDown(mayo::PointerEvent{at, mayo::MouseButton::Left, 1, mayo::Modifiers::None});
    dispatcher.pointerUp(mayo::PointerEvent{at, mayo::MouseButton::Left, 1, mayo::Modifiers::None});
    if (index + 1 < static_cast<int>(std::size(kTabs)))
        mayo::App::current().after(0.4, [index] { clickSettingsTab(index + 1); });
}

}  // namespace

void hostLoopDispatch() {
    using namespace mayo_host;
    static bool selfTested = false;
    static bool uiTested = false;
    static bool printTested = false;
    static bool settingsTested = false;
    if (!uiTested && std::getenv("MAYO_HOST_UI_TEST")) {
        uiTested = true;
        mayo::App::current().after(1.0, runUiTest);
    }
    if (!printTested && std::getenv("MAYO_HOST_PRINT_TEST")) {
        printTested = true;
        mayo::App::current().after(1.0, runPrintTest);
    }
    if (!settingsTested && (std::getenv("MAYO_HOST_SETTINGS_TEST") || std::getenv("MAYO_HOST_SETTINGS_TAB_TEST"))) {
        settingsTested = true;
        mayo::App::current().after(1.0, runSettingsTest);
        if (std::getenv("MAYO_HOST_SETTINGS_TAB_TEST"))
            mayo::App::current().after(2.0, [] { clickSettingsTab(0); });
    }
    if (!selfTested && std::getenv("MAYO_HOST_MENU_SELFTEST")) {
        selfTested = true;
        std::fprintf(stderr, "mayo-host: menu self-test queued\n");
        std::function<void()> attempt = [&attempt] {
            static int tries = 0;
            bool ran = false;
            for (auto& weak : state().menuBars) {
                if (auto bar = weak.lock()) {
                    bar->selfTest();
                    ran = true;
                    break;
                }
            }
            if (!ran && ++tries < 10)
                mayo::App::current().after(0.5, attempt);
        };
        mayo::App::current().after(1.0, attempt);
    }
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: hostLoopDispatch\n");
    if (!g_state.app)
        return;
    uint64_t drained = 0;
    while (::read(g_state.eventFd, &drained, sizeof drained) == sizeof drained) {
    }

    auto& impl = g_state.app->impl();
    mayo::platform::PlatformEvent event;
    if (mayo::platform::Platform::pollEvent(event)) {
        impl.dispatch(event);
        while (mayo::platform::Platform::pollEvent(event))
            impl.dispatch(event);
    }
    impl.runDueTimers();
    impl.renderDueWindows();
    impl.reapClosedWindows();

    if (impl.quitRequested && !g_state.stop.exchange(true)) {
        if (debugEnabled())
            std::fprintf(stderr, "mayo-host: quit requested\n");
        wakeLoop();
        if (g_callbacks.terminate)
            g_callbacks.terminate();
    }
    if (debugEnabled())
        std::fprintf(stderr, "mayo-host: dispatch done, windows=%zu quit=%d\n", impl.windows.size(),
                     impl.quitRequested ? 1 : 0);
}

bool hostIsHeadless() { return false; }

void hostMainScreenSize(double* width, double* height) { mayo_host::displaySize(width, height); }

double hostMainScale() {
    const float scale = SDL_GetDisplayContentScale(displayId(0));
    return scale > 0 ? scale : 1.0f;
}

const char* systemFontFamily() {
    auto& family = mayo_host::g_state.fontFamily;
    const auto families = mayo::systemFontFamilies(false);
    family = families.empty() ? "sans-serif" : families.front();
    return family.c_str();
}

bool hostIsDark() { return mayo::theme().isDark(); }

static uint32_t argbOf(mayo::Color color) {
    const uint32_t rgba = color.toRGBA8();
    return ((rgba & 0xffu) << 24) | (rgba >> 8);
}

uint32_t hostHighlightColor() { return argbOf(mayo::theme().colors.accent); }

uint32_t hostTextColor() { return argbOf(mayo::theme().colors.label); }

void hostSetDark(int dark) {
    mayo::App::current().setAppearance(dark ? mayo::Appearance::Dark : mayo::Appearance::Light);
    if (mayo_host::g_callbacks.themeChanged)
        mayo_host::g_callbacks.themeChanged();
}

void hostLanguageChanged() {
    if (mayo_host::g_callbacks.languageChanged)
        mayo_host::g_callbacks.languageChanged();
}

void hostMainVisibleFrame(double* frame) {
    double width = 1024, height = 768;
    mayo_host::displaySize(&width, &height);
    frame[0] = frame[1] = 0;
    frame[2] = width;
    frame[3] = height;
}

int hostScreenCount() { return displayCount(); }

int hostScreenGeometry(uint32_t index, double* frame, double* visible, double* scale) {
    const SDL_DisplayID id = displayId(static_cast<int>(index));
    if (!id)
        return 0;
    SDL_Rect bounds{};
    if (!SDL_GetDisplayBounds(id, &bounds))
        return 0;
    frame[0] = visible[0] = bounds.x;
    frame[1] = visible[1] = bounds.y;
    frame[2] = visible[2] = bounds.w;
    frame[3] = visible[3] = bounds.h;
    *scale = SDL_GetDisplayContentScale(id);
    if (*scale <= 0)
        *scale = 1;
    return 1;
}

int hostScreenName(uint32_t number, char* buffer, size_t size) {
    const SDL_DisplayID id = displayId(static_cast<int>(number));
    if (!id || !buffer || !size)
        return 0;
    const char* name = SDL_GetDisplayName(id);
    if (!name)
        return 0;
    const size_t length = std::strlen(name);
    const size_t copied = std::min(length, size - 1);
    std::memcpy(buffer, name, copied);
    buffer[copied] = 0;
    return static_cast<int>(copied);
}

int hostCanSendKeys() { return 1; }

int hostSendKey(unsigned key, int pressed) {
    reef_ui_window* target = nullptr;
    if (!mayo_host::g_state.app)
        return 0;
    for (auto& window : mayo_host::g_state.app->impl().windows) {
        reef_ui_window* reef = mayo_host::HostView::reefWindowOf(*window);
        if (reef && reef->active) {
            target = reef;
            break;
        }
    }
    if (!target || !mayo_host::g_callbacks.key)
        return 0;
    mayo_host::g_callbacks.key(target->context, pressed, key, key, "", 0, 0);
    return 1;
}

int hostThreadId() { return static_cast<int>(std::hash<std::thread::id>{}(std::this_thread::get_id())); }

}  // namespace cutefish::reef
