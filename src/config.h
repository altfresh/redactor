#ifndef RED_CONFIG_H
#define RED_CONFIG_H
#include <stdint.h>

typedef uint32_t rgba_t;

struct config_colorscheme {
    rgba_t background_primary;
    rgba_t highlight_primary;
    rgba_t background_secondary;
    rgba_t highlight_secondary;
    rgba_t tint_secondary;
    rgba_t foreground_inactive;
    rgba_t foreground_active;
    rgba_t cursor_unfocused;
    rgba_t cursor_focused;
    rgba_t selection;
    rgba_t line_number;
    rgba_t line;
};

struct config_resources {
    const char *font_ui;
    const char *font_mono;
    const char *icons;
};

struct config {
    struct config_colorscheme colorscheme;
    struct config_resources resources;
};

struct config get_default_config();

#endif

