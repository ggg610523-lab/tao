// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "abi.hpp"
#include "app.hpp"

#include <mayonnaise/color.hpp>
#include <mayonnaise/font.hpp>
#include <mayonnaise/geometry.hpp>
#include <mayonnaise/widgets/image.hpp>
#include <mayonnaise/widgets/menu.hpp>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mayo {
class Painter;
}

namespace mayo_host {

struct HostView;
class HostPopupView;
class HostMenuBarView;

/// Owned copy of one app-supplied menu row. The ABI's `const char*` pointers are
/// only valid for the duration of hostMenuSetItems, so the native menu bridge
/// must copy them.
struct MenuEntry {
    std::string title;
    void* item = nullptr;
    int depth = 0;
    unsigned flags = 0;
    std::string key;
    unsigned modifiers = 0;
    // Index in the app's flat table. Titles/items can repeat, and menuOpens()
    // replaces the table while a menu is open, so identity must be positional.
    size_t source = 0;

    bool separator() const { return (flags & 1) != 0; }
    bool disabled() const { return (flags & 2) != 0; }
    bool hidden() const { return (flags & 4) != 0; }
    bool checked() const { return (flags & 8) != 0; }
    bool mixed() const { return (flags & 16) != 0; }
};

struct Matrix {
    double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;

    static Matrix from(const double* m) { return {m[0], m[1], m[2], m[3], m[4], m[5]}; }
    void store(double* m) const { m[0] = a; m[1] = b; m[2] = c; m[3] = d; m[4] = e; m[5] = f; }

    mayo::Point apply(double x, double y) const {
        return {float(a * x + c * y + e), float(b * x + d * y + f)};
    }

    Matrix concat(const Matrix& other) const {
        return {a * other.a + c * other.b,
                b * other.a + d * other.b,
                a * other.c + c * other.d,
                b * other.c + d * other.d,
                a * other.e + c * other.f + e,
                b * other.e + d * other.f + f};
    }
};

struct GcState {
    Matrix transform;
    mayo::Color fill;
    mayo::Color stroke;
    double alpha = 1;
    double lineWidth = 1;
    int lineCap = 0;
    int lineJoin = 0;
    double miterLimit = 10;
    double dashOffset = 0;
    bool shadow = false;
    mayo::Point shadowOffset;
    float shadowBlur = 0;
    mayo::Color shadowColor;
    std::vector<double> dashes;
    std::vector<mayo::Rect> excluded;
    int clips = 0;
};

enum class NativeControlKind : std::uint8_t { Checkbox, Toggle, Slider };

struct PathObservation {
    mayo::Rect rect;
    mayo::Color color;
    bool fill = false;
};

struct NativeControlObservation {
    NativeControlKind kind = NativeControlKind::Checkbox;
    mayo::Rect rect;
    bool on = false;
    float value = 0;  // Slider fraction, 0..1.
};

}  // namespace mayo_host

struct reef_ui_window {
    void* context = nullptr;
    mayo::Window* window = nullptr;
    std::shared_ptr<mayo_host::HostView> view;
    std::shared_ptr<mayo_host::HostPopupView> popupView;
    mayo::Size size;
    double scale = 1;
    double originX = 0;
    double originY = 0;
    int cursor = 0;
    int cursorChanges = 0;
    bool acceptsText = false;
    mayo::Rect textCursor;
    bool active = false;
    bool positioned = false;
    mayo::Point position;
    int flags = 0;
    reef_ui_window* parent = nullptr;
    mayo::Point anchor;
    int placement = 0;
    bool transparent = false;
    // Only one document window carries the app-wide Mayonnaise menu strip.
    bool hasMenuBar = false;
    bool opaque = false;
    bool cleared = false;
    bool blurred = false;
    bool held = false;
    bool visible = false;
    bool fullscreen = false;
    bool destroyed = false;
    double opacity = 1;
    char tooltip[512] = {};
};

struct reef_ui_gc {
    mayo::Painter* painter = nullptr;
    reef_ui_window* window = nullptr;
    mayo_host::Matrix origin;
    mayo::Rect bounds;
    mayo_host::GcState state;
    std::vector<mayo_host::GcState> saved;
    // Paths seen while the app paints one frame. They let the host replace
    // app-drawn controls with real Mayo controls at the same coordinates.
    std::vector<mayo_host::PathObservation> paths;
    // Rects owned by Mayo controls from the previous frame; app paint inside
    // them is skipped so the two controls never stack.
    std::vector<mayo::Rect> nativeRects;
    void* pixels = nullptr;
    int width = 0;
    int height = 0;
    size_t stride = 0;
    int format = 0;
};

struct reef_ui_text {
    std::string text;
    std::string family;
    double size = 12;
    bool bold = false;
    bool italic = false;
    mayo::Font font;
    mayo::Color color;
    double width = 0;
    double ascent = 0;
    double descent = 0;
};

struct reef_ui_paragraph {
    std::string text;
    std::vector<reef_ui_text_run> runs;
    reef_ui_paragraph_style style{};
    std::vector<reef_ui_paragraph_line> lines;
};

struct reef_ui_image {
    std::shared_ptr<mayo::ImageData> data;
};

struct reef_ui_menu {
    void* context = nullptr;
    std::vector<reef_ui_menu_item> items;
    std::vector<mayo_host::MenuEntry> entries;
    std::shared_ptr<mayo::Menu> menu;
    bool main = false;
    bool dock = false;
    uint64_t revision = 0;
};

struct reef_ui_scroller {
    reef_ui_scroller_callbacks callbacks{};
};

// App::after() timers cannot be cancelled, so the clock's state must outlive a
// pending callback. A generation number also makes Stop/Destroy invalidate any
// timer already queued for the old run.
struct FrameClockState {
    std::atomic<bool> running{false};
    uint64_t generation = 0;
    void (*callback)(void*) = nullptr;
    void* context = nullptr;
    double interval = 1.0 / 60;
};

struct reef_ui_frame_clock {
    std::shared_ptr<FrameClockState> state = std::make_shared<FrameClockState>();
};

struct reef_ui_plane {};
struct reef_ui_overlay {};
struct reef_ui_status_item {};
struct reef_ui_drop_offer {};
struct reef_ui_face {
    std::string family;
    mayo::FontFamily fontFamily = 0;
    unsigned references = 1;
    double size = 12;
};
struct reef_ui_sound {};
struct reef_ui_dma_buf {};
struct reef_ui_video_decoder {};
struct reef_ui_video_frame {};
struct reef_ui_audio_output {};
struct reef_ui_audio_input {};
struct reef_ui_camera {};
struct reef_ui_gl_context {};
struct reef_ui_gl_surface {};
