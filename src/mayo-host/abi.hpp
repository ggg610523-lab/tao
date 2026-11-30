// SPDX-License-Identifier: GPL-3.0-only
// Plain-data definitions shared with the Mach-O program. Kept free of toolkit types.

#pragma once

#include "interface.h"

#include <cstddef>
#include <cstdint>

struct reef_ui_menu_item
{
    const char* title;
    void* item;
    int depth;
    unsigned flags;
    const char* key;
    unsigned modifiers;
};

struct reef_ui_callbacks
{
    void (*draw)(void* window, reef_ui_gc* gc, double x, double y, double width, double height);
    void (*pointer)(void* window, double x, double y, int type, int button, int clicks, unsigned modifiers);
    void (*scroll)(void* window, double deltaX, double deltaY, int precise, int stop, unsigned modifiers, int value120X,
                   int value120Y, unsigned time);
    int (*key)(void* window, int pressed, uint32_t key, uint32_t keycode, const char* text, unsigned modifiers, int repeat);
    void (*text)(void* window, const char* commit, const char* preedit, int cursor);
    void (*window)(void* window, int event, double first, double second);
    void (*menuItem)(void* item);
    void (*menuOpens)(void* menu);
    unsigned (*drag)(void* window, int event, double x, double y, void* offer, unsigned actions, unsigned modifiers);
    void (*statusItem)(void* item, int action, double x, double y);
    void (*terminate)();
    void (*screensChanged)();
    void (*drawRects)(void* window, reef_ui_gc* gc, const double* rects, unsigned count);
    void (*launched)(int count, const char* const* items, const char* token);
    void (*quit)();
    void (*themeChanged)();
    void (*languageChanged)();
    void (*drawPlane)(void* window, void* plane, reef_ui_gc* gc, const double* rects, unsigned count);
    void (*frame)(void* window);
    void (*dockMenu)();
    void (*gesture)(void* window, int type, unsigned fingers, double x, double y, double scale, double rotation,
                    int cancelled, unsigned modifiers, unsigned time);
};

struct reef_ui_path_element
{
    int type;
    double points[6];
};

struct reef_ui_mime_data
{
    const char* type;
    const void* bytes;
    size_t size;
    const void* (*provide)(void* context, size_t* size);
    void (*release)(void* context);
    void* context;
};

struct reef_ui_file_chooser_filter
{
    const char* name;
    const char* patterns;
    const char* mimeTypes;
};

struct reef_ui_file_chooser_choice
{
    const char* id;
    const char* label;
    const char* const* optionIds;
    const char* const* optionLabels;
    unsigned optionCount;
    const char* selected;
};

struct reef_ui_file_chooser_request
{
    int mode;
    int modal;
    const char* title;
    const char* acceptLabel;
    const char* folder;
    const char* file;
    const reef_ui_file_chooser_filter* filters;
    unsigned filterCount;
    const reef_ui_file_chooser_choice* choices;
    unsigned choiceCount;
};

struct reef_ui_scroll_axis
{
    double minimum;
    double maximum;
    double viewport;
    int enabled;
};

struct reef_ui_scroller_callbacks
{
    void* context;
    void (*axes)(void* context, reef_ui_scroll_axis* horizontal, reef_ui_scroll_axis* vertical);
    void (*position)(void* context, double* x, double* y);
    void (*applyPosition)(void* context, double x, double y);
    void (*movingChanged)(void* context, int moving);
};

struct reef_ui_text_run
{
    size_t start;
    size_t length;
    const char* family;
    double size;
    int bold;
    int italic;
    double red;
    double green;
    double blue;
    double alpha;
    int underline;
    int kerned;
    const char* features;
};

struct reef_ui_paragraph_style
{
    double width;
    double firstLineIndent;
    double indent;
    double tailIndent;
    const double* tabs;
    unsigned tabCount;
    int alignment;
    double tabInterval;
    int wraps;
    double lineSpacing;
    double minimumLineHeight;
    double maximumLineHeight;
    double lineHeightMultiple;
    double scale;
};

struct reef_ui_paragraph_line
{
    size_t start;
    size_t length;
    double x;
    double y;
    double height;
    double baseline;
    double width;
};

struct reef_ui_face_query
{
    const char* name;
    const char* family;
    const char* style;
    double weight;
    double width;
    int italic;
    int fixedPitch;
    const char* language;
};

struct reef_ui_face_metrics
{
    double unitsPerEm;
    double ascent;
    double descent;
    double leading;
    double capHeight;
    double xHeight;
    double italicAngle;
    double underlinePosition;
    double underlineThickness;
    double bounds[4];
    double weight;
    double width;
    uint32_t glyphCount;
    uint32_t flags;
};

struct reef_ui_face_axis
{
    uint32_t tag;
    int hidden;
    double minimum;
    double standard;
    double maximum;
    const char* name;
};

struct reef_ui_feature
{
    uint32_t tag;
    uint32_t value;
    uint32_t start;
    uint32_t end;
};

struct reef_ui_glyph
{
    uint32_t glyph;
    uint32_t cluster;
    double xAdvance;
    double yAdvance;
    double xOffset;
    double yOffset;
};

struct reef_ui_camera_format
{
    uint32_t pixelFormat;
    int width;
    int height;
    double minimumRate;
    double maximumRate;
};

struct reef_ui_camera_info
{
    char path[64];
    char name[128];
    char bus[96];
    int formatCount;
    reef_ui_camera_format formats[96];
};

struct reef_ui_glass
{
    uint64_t key;
    double rect[4];
    double radius;
    double opacity;
    double tint[4];
    const double* light;
    unsigned lightCount;
    double over[4];
    double edge[4];
    double sideEdge[4];
    double edgeDevicePixels;
    double blur;
    double saturation;
    double bezel;
    double bend;
    double profile;
    double dispersion;
    double zoom;
    double glow[4];
    double glowRadius;
    double glowEdge;
    double glowLag;
    double fadeTop;
    double fadeBottom;
    double shadow[4];
    double shadowBlur;
    double shadowOffset;
    double duration;
    double curve[4];
    double shapeDuration;
    double shapeCurve[4];
    double exponent;
    double sideBezel;
    double bottomEdge[4];
    double multiply[4];
    int blurAtHalfResolution;
    int edgeOnPixels;
    double bendPeak;
    double dispersionSides;
    double shadowGap;
    double bendAlongAxes;
    double edgeSplit;
    double sideBendPeak;
    double exponentSlopes[2];
    double blurPower;
    double fadeBlur;
    const double* fadeProfile;
    unsigned fadeProfileCount;
};

struct reef_ui_pdf_document
{
    void (*write)(void* context, const void* bytes, size_t size);
    void* context;
    const char* title;
    const char* author;
    const char* subject;
    const char* keywords;
    const char* creator;
    double date;
    const char* identifier;
    const char* encryption;
    char* (*encrypt)(void* context, int object, int generation, const char* bytes, size_t size, size_t* encryptedSize);
    int archival;
    const char* outputIntents;
    const char* profile;
    size_t profileSize;
    int profileComponents;
};

struct reef_ui_pdf_outline_item
{
    const char* title;
    int level;
    int page;
    double x;
    double y;
    const char* url;
};

struct reef_ui_now_playing
{
    const char* application;
    const char* title;
    const char* artist;
    const char* album;
    const char* artwork;
    double duration;
    double position;
    double rate;
    int status;
    uint32_t commands;
    uint64_t track;
};
