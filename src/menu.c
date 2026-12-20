/* SPDX-License-Identifier: MIT */
#include "recorder.h"

#include "system.h"

const char title_rear[] = "EXT MIC";
const char title_phantom[] = "Phantom power";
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
    {"Inputs", OPEN_INPUTS, 0},
    {"Record + playback", OPEN_RECORD_PLAY, 0},
    {"Display", OPEN_DISPLAY, 0}
};
static const MenuItem input_items[] = {
    {"Link 1+2", TOGGLE_LINK, &link_inputs},
    {"Input types", OPEN_JACK_TYPES, 0},
    {"Clipping Flash", EDIT_CLIP, &clip_leds},
    {title_phantom, OPEN_PHANTOM, 0}
};
static const MenuItem jack_items[] = {
    {"Input 1", EDIT_JACK, &jack_type[0]},
    {"Input 2", EDIT_JACK, &jack_type[1]},
    {title_rear, OPEN_PLUG, 0}
};
static const MenuItem record_play_items[] = {
    {"Include checksums", SAVE_TOGGLE, &checksums},
    {"Time alert", EDIT_ALERT, 0},
    {"Auto cleanup", SAVE_TOGGLE, &auto_cleanup},
    {"Keep pitch", SAVE_TOGGLE, &keep_pitch},
    {"Split at 4 GB", SAVE_TOGGLE, &force_split_4gb}
};
static const MenuItem display_items[] = {
    {"Backlight", EDIT_LIGHT, 0},
    {"Contrast", EDIT_CONTRAST, 0},
    {"Low battery dim", SAVE_TOGGLE, &battery_saver},
    {"Debug info", SAVE_TOGGLE, &debug_info}
};

/* Menu labels also serve as page titles. Remember the selection at
 * each level so Back always lands on the row that opened this page. */
static void select_menu(Word screen, const MenuItem *items, Word length, Word index)
{
    nav.screen = screen;
    nav.title = screen == MAIN_MENU ? "Menu" :
                screen == SETTINGS_MENU || screen == HELP_MENU ? root_items[nav.root_index].label :
                screen == JACK_TYPES_MENU ? input_items[nav.input_index].label :
                settings_items[nav.group_index].label;
    nav.items = items;
    nav.length = length;
    nav.index = index;
    nav.edit_value = 0;
}

void menu_root(void)
{
    select_menu(MAIN_MENU, root_items, LEN(root_items), 0);
}

Action finish_setting_edit(void)
{
    Word changed;
    const MenuItem *item = &nav.items[nav.index];
    if (item->action == EDIT_LIGHT || item->action == EDIT_JACK || item->action == EDIT_CLIP) {
        volatile Word *setting = item->action == EDIT_LIGHT ? &backlight : item->setting;
        changed = *setting != nav.edit_value - 1;
        *setting = nav.edit_value - 1;
    } else {
        Word *setting = item->action == EDIT_CONTRAST ? &contrast : &alert_minutes;
        changed = *setting != nav.edit_value;
        *setting = nav.edit_value;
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
    if (nav.screen == SETTINGS_MENU || nav.screen == HELP_MENU)
        select_menu(MAIN_MENU, root_items, LEN(root_items), nav.root_index);
    else if (nav.screen == JACK_TYPES_MENU)
        select_menu(INPUTS_MENU, input_items, LEN(input_items), nav.input_index);
    else
        select_menu(SETTINGS_MENU, settings_items, LEN(settings_items), nav.group_index);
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
    if (stamina && item->setting == &checksums)
        return SHOW_STAMINA_LIMIT;
    if (item->action == EDIT_LIGHT)
        nav.edit_value = backlight + 1;
    else if (item->action == EDIT_JACK || item->action == EDIT_CLIP)
        nav.edit_value = *item->setting + 1;
    else if (item->action == EDIT_CONTRAST)
        nav.edit_value = contrast;
    else if (item->action == EDIT_ALERT)
        nav.edit_value = alert_minutes;
    /* TOGGLE_LINK commits only after the codec accepts the new levels. */
    if (item->setting && item->action == SAVE_TOGGLE)
        *item->setting ^= 1;
    switch (item->action) {
    case OPEN_HELP:
        nav.root_index = nav.index;
        select_menu(HELP_MENU, 0, 0, 0);
        break;
    case OPEN_SETTINGS:
        nav.root_index = nav.index;
        select_menu(SETTINGS_MENU, settings_items, LEN(settings_items), 0);
        break;
    case OPEN_INPUTS:
        nav.group_index = nav.index;
        select_menu(INPUTS_MENU, input_items, LEN(input_items), 0);
        break;
    case OPEN_JACK_TYPES:
        nav.input_index = nav.index;
        select_menu(JACK_TYPES_MENU, jack_items, LEN(jack_items), 0);
        break;
    case OPEN_RECORD_PLAY:
        nav.group_index = nav.index;
        select_menu(RECORD_PLAY_MENU, record_play_items, LEN(record_play_items), 0);
        break;
    case OPEN_DISPLAY:
        nav.group_index = nav.index;
        select_menu(DISPLAY_MENU, display_items, LEN(display_items), 0);
        break;
    default:
        return item->action;
    }
    return REDRAW_MENU;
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
        Action action = nav.items[nav.index].action;
        Word limit = action == EDIT_LIGHT ? LIGHT_COUNT : action == EDIT_JACK ? JACK_COUNT :
                     action == EDIT_CLIP ? CLIP_COUNT : action == EDIT_CONTRAST ? CONTRAST_MAX : ALERT_MAX;
        if (nav.edit_value < limit)
            ++nav.edit_value;
        return REDRAW_MENU;
    }
    if (!nav.length)
        return MENU_POLL;
    if (++nav.index == nav.length)
        nav.index = 0;
    return MENU_MOVED;
}
