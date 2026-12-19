/* SPDX-License-Identifier: MIT */
#include "recorder.h"

#include "system.h"

const char title_settings[] = "Settings";
const char title_card[] = "Card";
const char title_verify[] = "Verify take";
const char title_folder[] = "Folder";
const char title_help[] = "Help";
const char title_quality[] = "Quality";

Navigation nav;
static const MenuItem root_items[] = {
    {title_settings, OPEN_SETTINGS, 0},
    {title_card, SD_INFO, 0},
    {title_verify, OPEN_VERIFY, 0},
    {title_folder, OPEN_FOLDERS, 0},
    {title_help, OPEN_HELP, 0}
};
static const MenuItem settings_items[] = {
    {title_quality, OPEN_FORMATS, 0},
    {"Backlight", EDIT_LIGHT, 0},
    {"Include checksums", SAVE_TOGGLE, &checksums},
    {"Time alert", EDIT_ALERT, 0},
    {"Debug info", SAVE_TOGGLE, &debug_info},
    {"Keep pitch", SAVE_TOGGLE, &keep_pitch},
    {"Auto cleanup", SAVE_TOGGLE, &auto_cleanup},
    {"Low battery dim", SAVE_TOGGLE, &battery_saver}
};

void menu_root(void)
{
    nav.edit_value = 0;
    nav.screen = MAIN_MENU;
    nav.items = root_items;
    nav.length = LEN(root_items);
    nav.index = 0;
}

Action finish_setting_edit(void)
{
    Word changed;
    if (nav.items[nav.index].action == EDIT_LIGHT) {
        changed = backlight != nav.edit_value - 1;
        backlight = nav.edit_value - 1;
    } else {
        changed = alert_minutes != nav.edit_value;
        alert_minutes = nav.edit_value;
    }
    nav.edit_value = 0;
    return changed ? SAVE_TOGGLE : REDRAW_MENU;
}

Action menu_back(void)
{
    if (nav.edit_value)
        return finish_setting_edit();
    if (nav.screen == MAIN_MENU)
        return MENU_RETURN_HOME;
    menu_root();
    nav.index = nav.parent_index;
    return REDRAW_MENU;
}

Action menu_open(void)
{
    const MenuItem *item;
    if (nav.edit_value)
        return finish_setting_edit();
    if (nav.index >= nav.length)
        return MENU_POLL;
    item = &nav.items[nav.index];
    if (item->action == EDIT_LIGHT)
        nav.edit_value = backlight + 1;
    else if (item->action == EDIT_ALERT)
        nav.edit_value = alert_minutes;
    if (item->toggle)
        *item->toggle ^= 1;
    if (item->action == OPEN_HELP || item->action == OPEN_SETTINGS) {
        nav.parent_index = nav.index;
        nav.index = 0;
        nav.screen = item->action == OPEN_HELP ? HELP_MENU : SETTINGS_MENU;
        nav.items = settings_items;
        nav.length = nav.screen == HELP_MENU ? 0 : LEN(settings_items);
        return REDRAW_MENU;
    }
    return item->action;
}

Action menu_previous(void)
{
    if (nav.edit_value) {
        if (nav.edit_value > 1)
            --nav.edit_value;
        return REDRAW_MENU;
    }
    if (!nav.length)
        return MENU_POLL;
    nav.index = nav.index ? nav.index - 1 : nav.length - 1;
    return MENU_MOVED;
}

Action menu_next(void)
{
    if (nav.edit_value) {
        if (nav.edit_value < (nav.items[nav.index].action == EDIT_LIGHT ? LIGHT_COUNT : ALERT_MAX))
            ++nav.edit_value;
        return REDRAW_MENU;
    }
    if (!nav.length)
        return MENU_POLL;
    if (++nav.index == nav.length)
        nav.index = 0;
    return MENU_MOVED;
}
