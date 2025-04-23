#include "config.h"

config_t get_default_config() {
    config_t config = {
        .colorscheme = {
            .background_primary = 0x333333FF,
            .background_secondary = 0x222222FF,
            .highlight_primary = 0x444444FF,
            .highlight_secondary = 0x333333FF,
            .tint_secondary = 0xFFFFFF05,
            .foreground_inactive = 0xCCCCCCFF,
            .foreground_active = 0xEEEEEEFF,
            .cursor_unfocused = 0x666666FF,
            .cursor_focused = 0x99EEFFFF,
            .selection = 0x333333FF,
            .line_number = 0xAAAAAAFF,

            .highlight_heading = 0x4499FFFF,
            .highlight_code = 0x666666FF,
            .highlight_quote = 0x88FF88FF,
        },
        .resources = {
            .font_ui = "assets/uifont.ttf",
            .font_mono = "assets/codefont.ttf",
            .icons = "assets/icons.png",
        }
    };

    return config;
}

