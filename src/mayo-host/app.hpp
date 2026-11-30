// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "abi.hpp"

#include <mayonnaise/app.hpp>
#include <mayonnaise/theme.hpp>
#include <mayonnaise/window.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

#include "platform/platform.hpp"

namespace mayo_host {

class HostMenuBarView;

struct AppState {
    std::unique_ptr<mayo::App> app;
    int eventFd = -1;
    std::atomic<bool> stop{false};
    std::thread wakeThread;
    std::mutex mutex;
    std::string identifier;
    std::string fontFamily = "sans-serif";
    std::string fixedFamily = "monospace";
    // The macOS menu bar is app-wide. In this embedded host it is drawn inside
    // the document window only; dialogs must never reserve space for it.
    void* menuWindow = nullptr;
    uint64_t clipboardGeneration = 1;
    std::string clipboardText;
    reef_ui_menu* mainMenu = nullptr;
    std::vector<std::weak_ptr<HostMenuBarView>> menuBars;
};

inline bool debugEnabled() {
    const char* value = std::getenv("MAYO_HOST_DEBUG");
    return value && *value;
}

// Template symbols follow the label colour of the active Mayo appearance.
// The host window and its native controls use that same palette, so this keeps
// glyphs visible in both light and dark mode without guessing from text runs.
inline uint32_t symbolTint() {
    const uint32_t rgba = mayo::theme().colors.label.toRGBA8();
    return rgba >> 8;
}

AppState& state();
reef_ui_callbacks& callbacks();
void wakeLoop();
void startWakeThread();
void stopWakeThread();

}  // namespace mayo_host
