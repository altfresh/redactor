#ifndef RED_CONFIG_H
#define RED_CONFIG_H
#include <stdint.h>

typedef uint32_t rgba_t;

typedef struct {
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

    rgba_t highlight_heading;
    rgba_t highlight_code;
    rgba_t highlight_quote;
} config_colorscheme_t;

typedef struct {
    const char *font_ui;
    const char *font_mono;
    const char *icons;
} config_resources_t;

typedef struct {
    config_colorscheme_t colorscheme;
    config_resources_t resources;
} config_t;

config_t get_default_config();

#endif

