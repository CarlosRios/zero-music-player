#include <stdio.h>
#include <string.h>

#include "defines.h"
#include "api.h"
#include "ui_settings.h"
#include "ui_fonts.h"
#include "ui_utils.h"
#include "ui_theme.h"
#include "settings.h"
#include "module_settings.h"
#include "album_art.h"
#include "selfupdate.h"
#include "downloader.h"

// Format cache size as human-readable string
static void format_cache_size(long bytes, char* buf, int buf_size) {
    if (bytes >= 1024 * 1024) {
        snprintf(buf, buf_size, "%.1f MB", bytes / (1024.0 * 1024.0));
    } else if (bytes >= 1024) {
        snprintf(buf, buf_size, "%.1f KB", bytes / 1024.0);
    } else {
        snprintf(buf, buf_size, "%ld B", bytes);
    }
}

ListLayout calc_settings_layout(SDL_Surface* screen) {
    ListLayout layout = calc_list_layout(screen);
    if (menu_uses_stock_zero_layout()) {
        layout.list_y = GFX_menuScale(5 + PILL_SIZE);
        layout.item_h = GFX_menuScale(BUTTON_SIZE);
        layout.items_per_page = (screen->h - 2 * layout.list_y - layout.item_h) / layout.item_h;
    }
    return layout;
}

typedef struct {
    const char* label;
    const char* value;
    char storage[96];
} SettingsRow;

static void get_settings_row(int item, SettingsRow* row) {
    *row = (SettingsRow){.label = ""};
    const char* label = "";
    const char* value_str = NULL;
    switch (item) {
        case SETTINGS_ITEM_SCREEN_OFF:
            label = "Auto Screen Off";
            value_str = SettingsModule_getScreenOffDisplayStr();
            break;
        case SETTINGS_ITEM_BASS_FILTER:
            label = "Bass Filter";
            value_str = SettingsModule_getBassFilterDisplayStr();
            break;
        case SETTINGS_ITEM_SOFT_LIMITER:
            label = "Soft Limiter";
            value_str = SettingsModule_getSoftLimiterDisplayStr();
            break;
        case SETTINGS_ITEM_UPDATE_CHANNEL:
            label = "Updates";
            value_str = SettingsModule_getUpdateChannelDisplayStr();
            break;
        case SETTINGS_ITEM_CLEAR_CACHE: {
            long cache_size = album_art_get_cache_size();
            char size_str[32];
            format_cache_size(cache_size, size_str, sizeof(size_str));
            snprintf(row->storage, sizeof(row->storage), "Clear Album Art (%s)", size_str);
            label = row->storage;
            break;
        }
        case SETTINGS_ITEM_UPDATE_YTDLP:
            label = Downloader_isAvailable()
                        ? "Update Youtube download helpers"
                        : "Install Youtube download helpers";
            break;
        case SETTINGS_ITEM_ABOUT: {
            const SelfUpdateStatus status = SelfUpdate_getStatus();
            if (status.update_available) {
                label = "About (Update available)";
            } else {
                label = "About";
            }
            break;
        }
#ifdef DEBUG
        case SETTINGS_ITEM_INPUT_TEST:
            label = "Input test";
            break;
#endif
    }

    row->label = label;
    row->value = value_str;
}

void render_settings_menu(SDL_Surface* screen, int show_setting,
                          int menu_selected, int menu_scroll) {
    GFX_clear(screen);
    render_screen_header(screen, "Settings", show_setting);
    ListLayout layout = calc_settings_layout(screen);
    if (menu_scroll < 0) menu_scroll = 0;

    bool zero = menu_uses_stock_zero_layout();
    TTF_Font* label_font = zero ? font.small : Fonts_getMedium();
    TTF_Font* value_font = zero ? font.tiny : label_font;
    int padding = GFX_menuScale(zero ? 8 : BUTTON_PADDING);
    SettingsRow settings_rows[SETTINGS_ITEM_COUNT];
    int column_width = zero ? 0 : layout.max_width;
    int left = menu_inset();
    for (int i = 0; i < SETTINGS_ITEM_COUNT; ++i) {
        SettingsRow* row = &settings_rows[i];
        get_settings_row(i, row);
        if (!zero) continue;
        int label_width = 0, value_width = 0;
        TTF_SizeUTF8(label_font, row->label, &label_width, NULL);
        if (row->value) TTF_SizeUTF8(value_font, row->value, &value_width, NULL);
        int width = label_width + padding * 2;
        if (row->value) width += value_width + padding * 2 + GFX_menuScale(24);
        if (column_width < width) column_width = width;
    }
    if (zero) {
        column_width = MIN(column_width, layout.max_width);
        left = (screen->w - column_width) / 2;
    }

    for (int row = 0; row < layout.items_per_page && menu_scroll + row < SETTINGS_ITEM_COUNT; ++row) {
        int i = menu_scroll + row;
        bool selected = i == menu_selected;
        int logical_row = row * BUTTON_SIZE;
        int item_y = layout.list_y + (zero ? GFX_menuScale(logical_row) : row * layout.item_h);
        const char* label = settings_rows[i].label;
        const char* value_str = settings_rows[i].value;

        // Measure label text
        int text_w, text_h;
        TTF_SizeUTF8(label_font, label, &text_w, &text_h);
        int label_pill_width = MIN(column_width, text_w + 2 * padding);

        int text_x = left + padding;
        int text_y = zero ? layout.list_y + GFX_menuScale(logical_row + 1)
                          : item_y + (layout.item_h - TTF_FontHeight(label_font)) / 2;

        // draw band
        if (selected && value_str) {
            SDL_Rect row_rect = {left, item_y, column_width, layout.item_h};
            if (zero) GFX_blitPill(ASSET_OPTION, screen, &row_rect);
            else draw_list_item_band(screen, &row_rect);
        }

        // draw value
        if (value_str) {
            char value_to_print[64];
            if (selected && !zero) {
                snprintf(value_to_print, sizeof(value_to_print), "< %s >", value_str);
            } else {
                snprintf(value_to_print, sizeof(value_to_print), "%s", value_str);
            }

            // value is always drawn on the non-selected part of the line
            SDL_Color value_color = Theme_getColor(THEME_ROLE_PRIMARY, false);
            SDL_Surface* val_surf = TTF_RenderUTF8_Blended(value_font, value_to_print, value_color);
            if (val_surf) {
                int value_x = left + column_width - padding - val_surf->w;
                SDL_Rect val_at = {
                    .x = value_x,
                    .y = zero ? layout.list_y + GFX_menuScale(logical_row + 3) : text_y,
                    .w = 0,
                    .h = 0,
                };
                SDL_BlitSurface(val_surf, NULL, screen, &val_at);
                SDL_FreeSurface(val_surf);
            }
        }

        // draw label bg
        SDL_Rect label_pill_rect = {left, item_y, label_pill_width, layout.item_h};
        if (zero && selected) GFX_blitPill(ASSET_BUTTON, screen, &label_pill_rect);
        else draw_list_item_bg(screen, &label_pill_rect, selected);

        // draw label
        SDL_Color label_color = Theme_getColor(THEME_ROLE_PRIMARY, selected);
        SDL_Surface* label_surf = TTF_RenderUTF8_Blended(label_font, label, label_color);
        if (label_surf) {
            SDL_Rect label_at = {
                .x = text_x,
                .y = text_y,
                .w = 0,
                .h = 0,
            };
            SDL_BlitSurface(label_surf, NULL, screen, &label_at);
            SDL_FreeSurface(label_surf);
        }
    }

    // Scroll indicators when the list overflows the visible window
    render_scroll_indicators(screen, &layout, menu_scroll, SETTINGS_ITEM_COUNT);

    // Button hints
    const char* left_hints[] = {zero ? "B" : "START", zero ? "BACK" : "CONTROLS", NULL};
    blit_button_group(left_hints, 0, screen, 0);

    // Different hints based on selected item
    if (menu_selected == SETTINGS_ITEM_SCREEN_OFF ||
        menu_selected == SETTINGS_ITEM_BASS_FILTER ||
        menu_selected == SETTINGS_ITEM_SOFT_LIMITER ||
        menu_selected == SETTINGS_ITEM_UPDATE_CHANNEL) {
        const char* stock_value_hints[] = {"< >", "CHANGE", NULL};
        const char* right_hints[] = {"B", "BACK", "LEFT/RIGHT", "CHANGE", NULL};
        blit_button_group(zero ? stock_value_hints : right_hints, 1, screen, 1);
    } else {
        const char* right_hints2[] = {"B", "BACK", "A", "OPEN", NULL};
        blit_button_group(zero ? right_hints2 + 2 : right_hints2, 1, screen, 1);
    }
}
