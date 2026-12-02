#include "menu_rows.h"

bool MenuRows_isPlayItem(MenuSelection selection) {
    return selection == MENU_RESUME || selection == MENU_NOW_PLAYING;
}

static MenuRows build(MenuSelection playing_item, bool catalog) {
    MenuRows rows;
    rows.playing_item = MenuRows_isPlayItem(playing_item) ? playing_item : MENU_NONE;
    rows.count = 0;

    if (rows.playing_item == MENU_RESUME)
        rows.selection[rows.count++] = MENU_RESUME;
    if (catalog) {
        rows.selection[rows.count++] = MENU_SONGS;
        rows.selection[rows.count++] = MENU_ALBUMS;
        rows.selection[rows.count++] = MENU_ARTISTS;
    }
    if (rows.playing_item == MENU_NOW_PLAYING)
        rows.selection[rows.count++] = MENU_NOW_PLAYING;
    rows.selection[rows.count++] = MENU_LIBRARY;
    rows.selection[rows.count++] = MENU_RADIO;
    rows.selection[rows.count++] = MENU_PODCAST;
    rows.selection[rows.count++] = MENU_SETTINGS;

    return rows;
}

MenuRows MenuRows_build(MenuSelection playing_item) {
    return build(playing_item, false);
}

MenuRows MenuRows_buildCatalog(MenuSelection playing_item) {
    return build(playing_item, true);
}

MenuSelection MenuRows_selectionAt(const MenuRows* rows, int row) {
    if (row < 0 || row >= rows->count) return MENU_NONE;
    return rows->selection[row];
}

int MenuRows_rowOf(const MenuRows* rows, MenuSelection selection) {
    for (int i = 0; i < rows->count; i++) {
        if (rows->selection[i] == selection) return i;
    }
    return -1;
}

int MenuRows_getPlayingItemRow(const MenuRows* rows) {
    if (rows->playing_item == MENU_NONE) return -1;
    return MenuRows_rowOf(rows, rows->playing_item);
}

// When present, the playback item is already in selection.
bool MenuRows_equal(const MenuRows* a, const MenuRows* b) {
    if (a->count != b->count) return false;
    for (int i = 0; i < a->count; i++) {
        if (a->selection[i] != b->selection[i]) return false;
    }
    return true;
}
