#include "config.hpp"

config_t get_default_config() {
    config_t config = {};
    
    config.colorscheme.background_primary = 0x333333FF;
    config.colorscheme.background_secondary = 0x222222FF;
    config.colorscheme.highlight_primary = 0x444444FF;
    config.colorscheme.highlight_secondary = 0x333333FF;
    config.colorscheme.tint_secondary = 0xFFFFFF05;
    config.colorscheme.foreground_inactive = 0xCCCCCCFF;
    config.colorscheme.foreground_active = 0xEEEEEEFF;
    config.colorscheme.cursor_unfocused = 0x666666FF;
    config.colorscheme.cursor_focused = 0x99EEFFFF;
    config.colorscheme.selection = 0x333333FF;
    config.colorscheme.line_number = 0xAAAAAAFF;
    config.colorscheme.highlight_heading = 0x4499FFFF;
    config.colorscheme.highlight_code = 0x666666FF;
    config.colorscheme.highlight_quote = 0x88FF88FF;

    config.resources.font_ui = "assets/uifont.ttf";
    config.resources.font_mono = "assets/codefont.ttf";
    config.resources.icons = "assets/icons.png";

    return config;
}

