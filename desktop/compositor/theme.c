#include <ciel/theme.h>

const desktop_palette_t desktop_palettes[CIEL_THEME_COUNT] = {
    [CIEL_THEME_SKY] = {
        .ui = {
            .revision = 2, .background = 0xe4ebf4, .surface = 0xf2f6fc,
            .foreground = 0x141e30, .muted = 0x50627c, .border = 0x7c93b2,
            .accent = 0x375da2, .accent_text = 0xffffff, .accent_light = 0x527ac2,
            .selection = 0x4676cc, .danger = 0xd63a3a,
            .panel = 0xd8e2f0, .panel_light = 0xf2f6fc,
            .terminal_bg = 0x0d131f, .terminal_text = 0xdce8f6,
            .folder = 0x6098e4, .file = 0xe6edf7,
        },
        .frame = 0x2f4b82, .shadow = 0x182c50, .gloss = 0x88a8dc,
        .title = 0x587bb6, .title_base = 0x4667a4,
        .bevel = 0xbad2f4, .inactive = 0xb4c3d8, .recess = 0xa6b7cf,
        .bar_top = 0xbccfea, .bar_middle = 0xb3c7e6, .bar_bottom = 0x9cb4d8,
        .button = 0x98bae8, .prompt = 0x85e6aa, .cursor = 0x83deff, .tooltip = 0xfff8d8,
    },
    [CIEL_THEME_PINE] = {
        .ui = {
            .revision = 2, .background = 0xe6f2eb, .surface = 0xf3fbf6,
            .foreground = 0x142f29, .muted = 0x405f55, .border = 0x719c8d,
            .accent = 0x126250, .accent_text = 0xffffff, .accent_light = 0x328370,
            .selection = 0x196c5b, .danger = 0xbd3935,
            .panel = 0xcce3d9, .panel_light = 0xf3fbf6,
            .terminal_bg = 0x091e1b, .terminal_text = 0xd8f4e6,
            .folder = 0x40a690, .file = 0xe6f6ee,
        },
        .frame = 0x0b4b40, .shadow = 0x0b322c, .gloss = 0x74bca2,
        .title = 0x30816c, .title_base = 0x16614f,
        .bevel = 0xb2e3cd, .inactive = 0xa7c9bb, .recess = 0x93b9ac,
        .bar_top = 0xb3d8c6, .bar_middle = 0xa5cebc, .bar_bottom = 0x80b39f,
        .button = 0x73bca4, .prompt = 0xb2eb8a, .cursor = 0x71edd2, .tooltip = 0xe3f9db,
    },
    [CIEL_THEME_SAND] = {
        .ui = {
            .revision = 2, .background = 0xf6ecdc, .surface = 0xfffaf1,
            .foreground = 0x352718, .muted = 0x745936, .border = 0xad8f6d,
            .accent = 0x8a431c, .accent_text = 0xffffff, .accent_light = 0xb36b36,
            .selection = 0x984b22, .danger = 0xb72930,
            .panel = 0xeadbc5, .panel_light = 0xfffaf1,
            .terminal_bg = 0x251912, .terminal_text = 0xf6e4c7,
            .folder = 0xc5844d, .file = 0xf8eedb,
        },
        .frame = 0x713911, .shadow = 0x422409, .gloss = 0xe8ae75,
        .title = 0xac6435, .title_base = 0x8c441d,
        .bevel = 0xf8d7a8, .inactive = 0xd9c2a4, .recess = 0xc8ac8d,
        .bar_top = 0xe9cfae, .bar_middle = 0xdec09b, .bar_bottom = 0xc6a07d,
        .button = 0xe3a86b, .prompt = 0xc3e692, .cursor = 0xffca79, .tooltip = 0xffebbd,
    },
    [CIEL_THEME_LAVANDA] = {
        .ui = {
            .revision = 2, .background = 0xeee9fa, .surface = 0xfaf8ff,
            .foreground = 0x2e2045, .muted = 0x64547d, .border = 0x9581b7,
            .accent = 0x654099, .accent_text = 0xffffff, .accent_light = 0x926bc7,
            .selection = 0x7550ae, .danger = 0xb53256,
            .panel = 0xe0d7f2, .panel_light = 0xf9f5ff,
            .terminal_bg = 0x1c132e, .terminal_text = 0xefe4ff,
            .folder = 0xa083dc, .file = 0xf2eaff,
        },
        .frame = 0x51327f, .shadow = 0x302048, .gloss = 0xc7abf1,
        .title = 0x936cc6, .title_base = 0x69439a,
        .bevel = 0xdcc9ff, .inactive = 0xc7b9dd, .recess = 0xb5a2d2,
        .bar_top = 0xdfd0f9, .bar_middle = 0xd1bdf1, .bar_bottom = 0xb4a0db,
        .button = 0xbfa4ea, .prompt = 0xf2b7e8, .cursor = 0xcdbaff, .tooltip = 0xfbf1ff,
    },
};

const desktop_palette_t *desktop_colors = &desktop_palettes[CIEL_THEME_SKY];
