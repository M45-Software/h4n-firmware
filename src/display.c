/* SPDX-License-Identifier: MIT */
#include <string.h>
#include "ui.h"
#include "exfat.h"
#include "wv.h"

#include "preferences.h"
#include "artwork.h"
#include "revision.h"
/* paint() clears the entire frame before use. Put it in spare internal
 * scratch RAM so the large font fits in DATA without moving the model. */
#pragma DATA_SECTION(lcd_frame, ".voice_fast")
Word lcd_frame[8][128];
Word screen_light;
static Word no_card_active, no_card_start;
static Word width[4], hold[4], hold_time[4], last_meter, last_four;
static const H4nGlyph *lookup_glyph(const H4nGlyph *font, Word count, char c)
{
    while (count--) {
        if (glyph_key(font) == c)
            return font;
        ++font;
    }
    return 0;
}
#define GLYPH(font, c) lookup_glyph(font, LEN(font), c)

static const H4nGlyph *original_glyph(char c, Word tiny)
{
    const H4nGlyph *g = tiny ? GLYPH(h4n_scale, c) : 0;
    if (!g)
        g = GLYPH(h4n_extra, c);
    if (!g)
        g = GLYPH(h4n_text, c);
    return g ? g : h4n_text;
}
static const H4nGlyph *regular_glyph(char c)
{
    const H4nGlyph *g = GLYPH(h4n_victoria, c);
    return g ? g : original_glyph(c, 0);
}
static Word pixels(Word y, Word x, const unsigned char *p, Word n)
{
    while (n-- && x < 128)
        lcd_frame[y][x++] = *p++;
    return x + 1;
}
/* Keep the live LCD frame in its native one-column-per-word format. */
static Word packed_pixels(Word y, Word x, const unsigned short *p, Word n)
{
    while (n && x < 128) {
        Word pair = *p++;
        lcd_frame[y][x++] = pair >> 8;
        if (--n && x < 128) {
            lcd_frame[y][x++] = pair & 255;
            --n;
        }
    }
    return x + 1;
}
#define ICON(y, x, name) pixels(y, x, h4n_##name, LEN(h4n_##name))
static Word letter(Word y, Word x, char c, Word tiny)
{
    const H4nGlyph *g;
    if (c == ' ')
        return x + 3;
    g = tiny ? original_glyph(c, 1) : regular_glyph(c);
    return packed_pixels(y, x, g->columns, glyph_width(g));
}
static Word text(Word row, Word x, const char *s)
{
    while (*s && x < 128)
        x = letter(row, x, *s++, 0);
    return x;
}
static Word number(Word y, Word x, U32 v, Word digits, Word tiny)
{
    char buf[10];
    Word n = decimal_reversed(buf, v, digits);
    while (n)
        x = letter(y, x, buf[--n], tiny);
    return x;
}
static void hex(Word y, Word x, U32 v, Word digits)
{
    while (digits--) {
        Word k = (v >> (digits * 4)) & 15;
        x = letter(y, x, k < 10 ? '0' + k : 'A' + k - 10, 0);
    }
}
static void sd_diagnostic(Word row, Word x)
{
    hex(row, x, sd_command, 4);
    hex(row, x + 30, sd_status, 4);
    hex(row, x + 60, sd_reply, 4);
}
enum { NORMAL, BOLD, SMALL, HELP, ALERT };
enum { LEFT = 4, RIGHT = 124, LIST_Y = 12, PITCH = 10 };

/* The 0.5 menus use pixel coordinates. A glyph may straddle two LCD pages. */
static void column(Word y, Word x, Word bits)
{
    Word row = y >> 3;
    if (x >= 128 || row >= 8)
        return;
    bits <<= y & 7;
    lcd_frame[row][x] |= bits & 255;
    if (row < 7)
        lcd_frame[row + 1][x] |= bits >> 8;
}

static const H4nGlyph *face_glyph(char c, Word face)
{
    const H4nGlyph *g = 0;
    if (face == NORMAL || (c >= 'a' && c <= 'z'))
        return regular_glyph(c == '<' ? '>' : c);
    if (face == ALERT)
        g = GLYPH(h4n_alert, c);
    else if (face == SMALL) {
        g = GLYPH(h4n_caption, c);
        if (!g)
            g = GLYPH(h4n_small_extra, c);
    } else if (face == HELP)
        g = GLYPH(h4n_help, c);
    return g ? g : original_glyph(c == '<' ? '>' : c, face == SMALL);
}

/* y = 64 measures a string. Trim side bearings before thickening each
 * glyph, then always advance past one clear column. */
static Word label(Word y, Word x, const char *s, Word face)
{
    while (*s) {
        char c = *s++;
        const H4nGlyph *g;
        Word a = 0, b, i, previous_col = 0;
        if (c == ' ' || c == '\n') {
            x += 3;
            continue;
        }
        /* Horizontal thickening closes the gaps in lowercase m and w. */
        if (face == BOLD && (c == 'm' || c == 'w')) {
            const unsigned char *shape = c == 'm' ? h4n_bold_m : h4n_bold_w;
            Word width = c == 'm' ? LEN(h4n_bold_m) : LEN(h4n_bold_w);
            for (i = 0; i < width; ++i)
                column(y, x++, shape[i]);
            ++x;
            continue;
        }
        g = face_glyph(c, face);
        b = glyph_width(g);
        while (a < b && !packed_column(g->columns, a))
            ++a;
        while (b > a && !packed_column(g->columns, b - 1))
            --b;
        for (i = a; i < b; i++) {
            Word bits = packed_column(g->columns, c == '<' ? b - 1 - (i - a) : i);
            if (y < 64)
                column(y, x, bits | previous_col);
            if (face == BOLD)
                previous_col = bits;
            ++x;
        }
        if (face == BOLD)
            column(y, x++, previous_col);
        ++x;
    }
    return x;
}
static Word span(const char *s, Word face)
{
    Word n = label(64, 0, s, face);
    return n ? n - 1 : 0;
}
static void right(Word y, Word end, const char *s, Word face)
{
    label(y, end - span(s, face), s, face);
}
static void center(Word y, const char *s, Word face)
{
    label(y, (128 - span(s, face)) / 2, s, face);
}
static void rule(Word y)
{
    Word x;
    for (x = LEFT; x < RIGHT; ++x)
        column(y, x, 1);
}
static void highlight(Word y, Word left, Word height)
{
    Word row = y >> 3, x;
    U32 mask = ((1UL << height) - 1) << (y & 7);
    for (x = left; x < RIGHT; ++x) {
        lcd_frame[row][x] ^= mask & 255;
        lcd_frame[row + 1][x] ^= (mask >> 8) & 255;
        if (mask >> 16)
            lcd_frame[row + 2][x] ^= mask >> 16;
    }
}
static void title(const char *s)
{
    label(2, LEFT, s, span(s, BOLD) <= RIGHT - LEFT ? BOLD : NORMAL);
    rule(12);
}
/* Draw each edge separately so an unaligned keycap can span three pages. */
static void box(Word y, Word x, Word w, Word h)
{
    Word i;
    for (i = 1; i < w - 1; ++i) {
        column(y, x + i, 1);
        column(y + h - 1, x + i, 1);
    }
    for (i = 1; i < h - 1; i += 8) {
        Word n = h - 1 - i;
        Word bits = n >= 8 ? 255 : (1u << n) - 1;
        column(y + i, x, bits);
        column(y + i, x + w - 1, bits);
    }
}
enum { FOOT_Y = 52, SYMBOL_WIDTH = 17 };
typedef enum { CAP_WHEEL, CAP_PLAY, CAP_STOP, CAP_REC, CAP_MENU } Keycap;

static Word key_width(Keycap key)
{
    return key == CAP_MENU ? span("MENU", HELP) + 4 : SYMBOL_WIDTH;
}
static void keycap(Word y, Word x, Keycap key)
{
    static const struct {
        const unsigned char *pixels;
        Word width;
    } symbols[] = {
        {h4n_wheel_key, LEN(h4n_wheel_key)},
        {h4n_play_key, LEN(h4n_play_key)},
        {h4n_stop_key, LEN(h4n_stop_key)},
        {h4n_record, LEN(h4n_record)}
    };
    Word i;
    box(y, x, key_width(key), 11);
    if (key == CAP_MENU) {
        label(y + 2, x + 2, "MENU", HELP);
        return;
    }
    x += (SYMBOL_WIDTH - symbols[key].width) / 2;
    y += key == CAP_STOP ? 3 : 2;
    for (i = 0; i < symbols[key].width; ++i)
        column(y, x + i, symbols[key].pixels[i]);
}
static Word hint_width(Keycap key, const char *action)
{
    return key_width(key) + 2 + span(action, BOLD);
}
static void hint_at(Word y, Word x, Keycap key, const char *action)
{
    keycap(y, x, key);
    label(y + 2, x + key_width(key) + 2, action, BOLD);
}
static void right_hint(Word y, Keycap key, const char *action)
{
    hint_at(y, RIGHT - hint_width(key, action), key, action);
}
static void single_hint(Keycap key, const char *action)
{
    hint_at(FOOT_Y, (128 - hint_width(key, action)) / 2, key, action);
}
static void actions(const char *action)
{
    if (action)
        hint_at(FOOT_Y, LEFT, CAP_WHEEL, action);
    right_hint(FOOT_Y, CAP_MENU, "BACK");
}
static void edit_actions(Word editing)
{
    if (editing)
        single_hint(CAP_WHEEL, "DONE");
    else
        actions("EDIT");
}
static const char *format_name(Word fmt)
{
    static const char *const names[] = {"44/16", "44/24", "48/16", "48/24", "96/16", "96/24"};
    return names[fmt];
}
static void fit_title(char *name, Word folder, Word width_limit)
{
    Word n;
    folder_title(name,folder);
    n=(Word)strlen(name);
    while (n && span(name,NORMAL)>width_limit) {
        name[--n]=0;
        if (n)
            name[n-1]='.';
    }
}
static void folder_label(Word y, Word end)
{
    char name[VOICE_WIDTH+1];
    fit_title(name,disk.folder,end-68);
    right(y, end, name, NORMAL);
}
static const char *voltage(Word level)
{
    return level == PH_OFF ? "Off" : level == PH_24 ? "24V" : level == PH_48 ? "48V" : "Check!";
}
static void phantom_page(void)
{
    Word i;
    title(title_phantom);
    if (page == PHANTOM_PAGE) {
        right(2, RIGHT, voltage(phantom), NORMAL);
        for (i = PH_OFF; i <= PH_48; ++i)
            label(17 + 12 * i, LEFT + 3, voltage(i), NORMAL);
        highlight(15 + 12 * phantom_choice, LEFT, 11);
        actions(phantom_choice ? "NEXT" : "OFF");
    } else if (page == PHANTOM_CONFIRM) {
        center(17, "Both XLR inputs", NORMAL);
        center(29, voltage(phantom_choice), BOLD);
        hint_at(FOOT_Y, LEFT, CAP_REC, "ON");
        right_hint(FOOT_Y, CAP_MENU, "CANCEL");
    } else {
        center(24, "Checking inputs", NORMAL);
        single_hint(CAP_MENU, "CANCEL");
    }
}
static void menu(void)
{
    Word i;
    if (nav.screen == HELP_MENU) {
        title(title_help);
        right(2, RIGHT, VERSION, NORMAL);
        label(14, LEFT, "1+2", HELP);
        right(14, RIGHT, "Pair inputs", NORMAL);
        label(23, LEFT, "Push wheel", NORMAL);
        right(23, RIGHT, "Reset meter", NORMAL);
        label(32, LEFT, "HOLD", HELP);
        right(32, RIGHT, "Lock buttons", NORMAL);
        if (debug_info) {
            label(41, LEFT, preferences_status(), NORMAL);
            hex(5, 72, nor_vendor, 4);
            hex(5, 100, nor_device, 4);
            label(FOOT_Y + 2, LEFT, BUILD_ID, NORMAL);
        } else {
            label(41, LEFT, title_settings, NORMAL);
            right(41, RIGHT, preferences_status(), NORMAL);
        }
        actions(0);
    } else {
        Word top = nav.index >= 4 ? nav.index - 3 : 0;
        label(1, LEFT, nav.title, BOLD);
        for (i = 0; i < 4 && i + top < nav.length; i++) {
            const MenuItem *item = &nav.items[i + top];
            Word y = LIST_Y + PITCH * i;
            label(y, 6, item->label, NORMAL);
            Word edit = i + top == nav.index ? nav.edit_value : 0;
            if (item->action == EDIT_LIGHT) {
                static const char names[LIGHT_COUNT][4] = {"Off", "On", "30s", "1m", "5m", "15m"};
                /* Show the effective limit, but edit the saved preference. */
                right(y, RIGHT - 2, edit ? names[edit - 1] :
                      stamina && backlight ? "10s" : names[backlight], NORMAL);
            } else if (item->action == EDIT_CLIP) {
                static const char names[CLIP_COUNT][9] = {"Off", "Channel", "All LEDs"};
                right(y, RIGHT - 2, names[edit ? edit - 1 : clip_leds], NORMAL);
            } else if (item->action == EDIT_JACK) {
                static const char names[JACK_COUNT][10] = {"Auto", "Balanced", "1/4 Phone"};
                right(y, RIGHT - 2, names[edit ? edit - 1 : *item->setting], NORMAL);
            } else if (item->action == EDIT_ALERT || item->action == EDIT_CONTRAST) {
                Word level = item->action == EDIT_CONTRAST;
                char value[] = "00 min";
                if (level)
                    value[2] = 0;
                right(y, RIGHT - 2, decimal_field(value, 2, edit ? edit : level ? contrast : alert_minutes), NORMAL);
            } else if (item->action == OPEN_PHANTOM)
                right(y, RIGHT - 2, voltage(phantom), NORMAL);
            else if (item->action == OPEN_PLUG)
                right(y, RIGHT - 2, plug_power == PLUG_UNKNOWN ? "Power ?" : plug_power ? "Power on" : "Power off", NORMAL);
            else if (item->setting)
                right(y, RIGHT - 2, *item->setting ? "On" : "Off", NORMAL);
            else {
                right(y, RIGHT - 2, ">", NORMAL);
                if (item->action == OPEN_FORMATS)
                    right(y, RIGHT - 10, format_name(recording_profile()), NORMAL);
                else if (item->action == OPEN_FOLDERS && mounted)
                    folder_label(y, RIGHT - 10);
            }
        }
        /* Eight rows including descenders and a clear pixel on each side. */
        Word edit_x = nav.items[nav.index].action == EDIT_JACK ? 70 :
                      nav.items[nav.index].action == EDIT_CLIP ? 80 : 82;
        highlight(LIST_Y - 1 + PITCH * (nav.index - top), nav.edit_value ? edit_x : LEFT, PITCH);
        if (nav.items[nav.index].action >= EDIT_ALERT && nav.items[nav.index].action <= EDIT_JACK)
            edit_actions(nav.edit_value);
        else if (nav.items[nav.index].action == OPEN_PLUG)
            actions(plug_power ? "OFF" : "NEXT");
        else
            actions(nav.items[nav.index].setting ? "SET" : "OPEN");
    }
}
static void speed_label(Word y, Word end, Word tenths, Word per_minute)
{
    char speed[] = "00.0 MB/min";
    if (!per_minute && tenths > 999) {
        right(y, end, ">99 MB/s", NORMAL);
        return;
    }
    speed[0] += tenths / 100;
    speed[1] += tenths / 10 % 10;
    speed[3] += tenths % 10;
    if (!per_minute) {
        speed[8] = 's';
        speed[9] = 0;
    }
    right(y, end, speed + (tenths < 100), NORMAL);
}

static void formats(void)
{
    Word edit = focus >= EDIT_RATE, row = edit ? focus - EDIT_RATE : focus;
    U32 bytes = recording_rate(choice, choice_four, choice_wv);
    /* Tenths of a decimal MB per minute, rounded once from bytes/s. */
    Word tenths = (Word)divide(bytes * 60 + 50000UL, 100000UL);
    label(1, LEFT, title_quality, BOLD);
    speed_label(1, RIGHT, tenths, 1);
    label(LIST_Y, 6, "Sample rate", NORMAL);
    right(LIST_Y, RIGHT - 2, choice < 2 ? "44 kHz" : choice < 4 ? "48 kHz" : "96 kHz", NORMAL);
    label(LIST_Y + PITCH, 6, "Bit depth", NORMAL);
    right(LIST_Y + PITCH, RIGHT - 2,
          choice_wv == WV_LOSSY ? "24 bit only" : choice & 1 ? "24 bit" : "16 bit", NORMAL);
    label(LIST_Y + 2 * PITCH, 6, "Tracks", NORMAL);
    right(LIST_Y + 2 * PITCH, RIGHT - 2, choice_four ? "4" : "2", NORMAL);
    if (choice_four) {
        /* Dither only the margins. Leave a clear pixel around the text. */
        const char *note = "4CH WAV only";
        Word x, start = (128 - span(note, NORMAL)) / 2;
        label(LIST_Y + 3 * PITCH, start, note, NORMAL);
        for (x = LEFT; x + 1 < start; x += 2) {
            Word dots = (x & 2) ? 0x44 : 0x11;
            column(LIST_Y + 3 * PITCH, x, dots);
            column(LIST_Y + 3 * PITCH, 127 - x, dots);
        }
    } else {
        label(LIST_Y + 3 * PITCH, 6, "File type", NORMAL);
        right(LIST_Y + 3 * PITCH, RIGHT - 2, choice_wv == WV_LOSSY ? "WV Lossy" : "WAV", NORMAL);
    }
    highlight(LIST_Y - 1 + row * PITCH, edit ? 70 : LEFT, PITCH);
    edit_actions(edit);
}
static void card_action(Word y, Keycap key, const char *action)
{
    keycap(y, 25 - key_width(key) / 2, key);
    label(y + 2, 58, action, BOLD);
}
#define SECTORS_PER_GB 1953125UL
static U32 capacity_gb(void)
{
    U32 whole = divide(last_lba, SECTORS_PER_GB);
    return whole + (last_lba - whole * SECTORS_PER_GB >= SECTORS_PER_GB / 2);
}
static void card_page(void)
{
    Word x;
    if (page == REVIEW_PAGE) {
        title("Erase card");
        label(17, 6, "FAT32", NORMAL);
        label(27, 6, "exFAT", NORMAL);
        label(recommend_exfat() ? 27 : 17, 54, "Suggested", SMALL);
        highlight(cursor ? 26 : 16, LEFT, 9);
        card_action(38, CAP_REC, "CONTINUE");
        card_action(51, CAP_MENU, "CANCEL");
        return;
    }
    if (page == CONFIRM_PAGE) {
        title("DELETE ALL?");
        label(16, LEFT, cursor ? "Format as exFAT" : "Format as FAT32", NORMAL);
        label(25, LEFT, "CANNOT BE UNDONE!", BOLD);
    } else {
        Word compact = page == SD_PAGE && !unsupported;
        Word row = compact ? 0 : 2;
        title(page == SD_PAGE ? title_card : "DELETE ALL FILES");
        if (compact)
            right(2, RIGHT, exfat_mounted ? "exFAT" : "FAT32", NORMAL);
        /* Round the physical size to decimal GB without overflowing at 2 TiB. */
        x = number(row, compact ? 43 : LEFT, capacity_gb(), 1, 0);
        text(row, x + 3, "GB");
        if (unsupported)
            text(3, LEFT, page == SD_PAGE ? "Back up all files first" : "Creates a FAT32 card");
        else {
            if (disk.available != MAX32 && disk.clusters) {
                /* Scale both operands before multiplying by 100. */
                U32 total = disk.clusters, taken = total - disk.available;
                Word used;
                while (total > MAX32 / 100) {
                    total = (total + 1) >> 1;
                    taken >>= 1;
                }
                used = disk.available ? (Word)divide(taken * 100, total) : 100;
                x = number(2, used == 100 ? 68 : used >= 10 ? 74 : 80, used, 1, 0);
                text(2, x, "% used");
                if (page == SD_PAGE) {
                    U32 space = disk.available * disk.spc;
                    if (space >= 100 * SECTORS_PER_GB)
                        text(2, number(2, LEFT, divide(space, SECTORS_PER_GB), 1, 0), " GB free");
                    else {
                        U32 free_mb = divide(space * 8, 15625);
                        if (free_mb < 1000)
                            text(2, number(2, LEFT, free_mb, 1, 0), " MB free");
                        else {
                            x = number(2, LEFT, divide(free_mb, 1000), 1, 0);
                            x = number(2, text(2, x, "."), divide(free_mb, 100) % 10, 1, 0);
                            text(2, x, " GB free");
                        }
                    }
                }
            }
            if (page != SD_PAGE)
                number(3, label(24, LEFT, "Folder files: ", NORMAL), disk.files, 1, 0);
            else if (exfat_mounted)
                text(3, LEFT, "Ready");
            else if (!auto_cleanup)
                text(3, LEFT, "Cleanup off");
            else if (scan_state == SCAN_DONE && !freed_clusters)
                text(3, LEFT, "Scan complete");
            else if (scan_state == SCAN_DONE) {
                x = number(3, label(24, LEFT, "Freed: ", NORMAL),
                           (freed_clusters * disk.spc + 1) >> 1, 1, 0);
                text(3, x, " KiB");
            } else if (scan_state == SCAN_RECLAIM) {
                text(3, LEFT, "Freeing space...");
            } else
                text(3, LEFT, scan_state == SCAN_FAILED ? "Scan incomplete" : "Checking files...");
        }
    }
    if (page == SD_PAGE) {
        if (mounted)
            label(33, 6, speed_test, NORMAL);
        label(43, 6, "Erase card", NORMAL);
        highlight(mounted && !cursor ? 32 : 42, LEFT, 9);
        actions(mounted && !cursor ? "START" : "OPEN");
    } else {
        card_action(35, CAP_REC, page == REVIEW_PAGE ? "DELETE" : "CONFIRM");
        card_action(50, CAP_MENU, "CANCEL");
    }
}
/* The original 96-pixel scale has two columns per dB, from -48 to 0. */
static void meter(Word i, Word update, Word four, Word offset)
{
    static const Word levels[] = {
        146, 164, 184, 207, 232, 260, 292, 328, 368, 413, 463, 519,
        583, 654, 734, 823, 923, 1036, 1163, 1304, 1464, 1642, 1843, 2067,
        2320, 2603, 2920, 3277, 3677, 4125, 4628, 5193, 5827, 6538, 7336, 8231,
        9235, 10362, 11626, 13045, 14636, 16422, 18426, 20675, 23197, 26028, 29204, 32767
    };
    static const char *const tracks[] = {"1", "2", "3", "4"};
    Word k = 0, x, y = 10 + i * (four ? 6 : 8);
    if (update) {
        while (k < LEN(levels) && peak[i] >= levels[k])
            ++k;
        peak[i] = 0;
        if (k >= width[i])
            width[i] = k;
        else
            --width[i];
        if (k >= hold[i]) {
            hold[i] = k;
            hold_time[i] = ticks;
        } else if (TICKS(hold_time[i]) >= 2000 && hold[i])
            --hold[i];
    }
    label(y, LEFT, four ? tracks[i] : (i ? "R" : "L"), SMALL);
    for (x = 0; x < 2 * width[i]; x++)
        column(y, 16 - offset + x, 31);
    if (hold[i])
        column(y, 15 - offset + 2 * hold[i], 31);
    column(y, 112 - offset, clipped[i] ? 31 : 17);
    column(y, 113 - offset, clipped[i] ? 31 : 17);
}
static void scale(Word four, Word offset)
{
    Word x, y = four ? 34 : 24;
    for (x = 16; x <= 112; x += 12) {
        if (!four)
            lcd_frame[2][x - offset] |= 1;
        column(y, x - offset, x == 16 || x >= 88 || x == 64 ? 3 : 1);
    }
    y += 3;
    label(y, 11 - offset, "-48", SMALL);
    label(y, 59 - offset, "-24", SMALL);
    label(y, 83 - offset, "-12", SMALL);
    label(y, 97 - offset, "-6", SMALL);
    label(y, 111 - offset, "0", SMALL);
}
/* Join the centers of a meter pair, leaving a clear column at each end.
 * The input labels shift the scale left, narrowing the label gutter. */
static void meter_bracket(Word x, Word y, Word four, Word width)
{
    Word i;
    for (i = 0; i < width; ++i) {
        column(y, x + i, 1);
        column(y + (four ? 6 : 8), x + i, 1);
    }
    column(y, x + width - 1, four ? 0x7f : 0x1ff);
}
static void voltage_mark(Word y, Word x)
{
    label(y, x, phantom == PH_24 ? "24" : "48", SMALL);
    column(y, x + 8, 15);
    column(y, x + 9, 16);
    column(y, x + 10, 15);
}

/* XLR identifies the default input path, including an empty socket.
 * Each jack has just one switch for the quarter-inch plug. */
static void input_marks(Word four, Word external, Word rear)
{
    static const Word quarter[] = {2,31,0,16,12,3,0,7,4,31,0,3,0,3};
    static const Word xlr[] = {27,4,27,0,31,16,16,0,31,5,13,18};
    Word i, x, routes = jack_routes();
    if (rear) {
        static const Word ext[] = {31,21,17,0,27,4,27,0,1,31,1};
        Word y = four ? 25 : phantom || phantom_problem ? 18 : 14;
        meter_bracket(111, four ? 24 : 12, four, 3);
        column(y + 2, 114, 1);
        for (x = 0; x < LEN(ext); ++x)
            column(y, 116 + x, ext[x]);
    }
    if (phantom == PH_UNKNOWN || phantom_problem) {
        label(four ? 13 : rear ? 10 : 14, 118, "P!", SMALL);
        return;
    }
    if (!external) {
        if (phantom)
            voltage_mark(four ? 19 : rear ? 10 : 14, 116);
        return;
    }
    if (phantom && !(jack_mask | routes)) {
        /* Both sockets share one supply. */
        meter_bracket(111, 12, four, 3);
        column(four ? 15 : 16, 114, 1);
        voltage_mark(four ? 13 : 14, 116);
        return;
    }
    for (i = 0; i < 2; ++i) {
        Word y = 10 + i * (four ? 6 : 8);
        if (jack_mask == ADC_INVALID && jack_type[i] == JACK_AUTO)
            continue;
        if (routes & (1u << i)) {
            for (x = 0; x < LEN(quarter); ++x)
                column(y, 112 + x, quarter[x]);
        } else if (phantom && !(jack_mask & (1u << i)))
            voltage_mark(y, 113);
        else
            for (x = 0; x < LEN(xlr); ++x)
                column(y, 113 + x, xlr[x]);
    }
}
static void clock_digit(Word x, Word digit)
{
    const H4nGlyph *g = digit ? original_glyph('0' + digit, 0) : h4n_clock;
    packed_pixels(7, x, g->columns, 5);
}
static void clock_pair(Word x, Word value)
{
    clock_digit(x, value / 10);
    clock_digit(x + 6, value % 10);
}
/* Both clocks use two digits below 100 and up to three above.
 * Keep the elapsed clock right aligned while remaining time grows right. */
static void clock_major(Word x, U32 hours)
{
    if (hours >= 100) {
        clock_digit(x, (Word)(hours / 100 % 10));
        x += 6;
    }
    clock_pair(x, (Word)(hours % 100));
}
static void timer(void)
{
    U32 position = scrubbing ? scrub_time : elapsed;
    U32 minutes = divide(position, 60), hours = divide(minutes, 60);
    if (hours) {
        clock_major(hours >= 100 ? 77 : 83, hours);
        lcd_frame[7][96] = 0x24;
    }
    clock_pair(98, (Word)(minutes - hours * 60));
    lcd_frame[7][111] = 0x24;
    clock_pair(113, (Word)(position - minutes * 60));
}
static void take_counter(void)
{
    Word active = mode == CAPTURE || mode == LISTEN || mode == PAUSED;
    Word id = active ? take : disk.next_take;
    Word digits, x;
    const char *caption = active ? "TAKE" : "NEXT";
    if (!mounted || absent || unsupported || mount_pending || !id)
        return;
    center(49, caption, SMALL);
    /* Center the significant digits at the clocks' six-pixel pitch. */
    digits = id >= 1000 ? 4 : id >= 100 ? 3 : id >= 10 ? 2 : 1;
    x = 64 - 3 * digits;
    while (digits) {
        --digits;
        clock_digit(x + 6 * digits, id % 10);
        id /= 10;
    }
}
static void remaining(void)
{
    Word idle_scan = page == HOME && mode == MONITOR && auto_cleanup && scan_state < SCAN_DONE;
    Word scanning = idle_scan || (page == HOME && mode == CAPTURE && auto_cleanup &&
                                 disk.clusters <= SCAN_CLUSTERS - 2 && scan_state < SCAN_RECLAIM);
    U32 space = page == RESULT_PAGE && message == NOTICE_CARD_FULL ? 0 : recording_sectors();
    U32 seconds = space && space != MAX32 ? remaining_seconds(space) : MAX32;
    Word visible = idle_scan || !(ticks & 512);
    Word urgent = !idle_scan && seconds < alert_minutes * 60;
    if (urgent && mode == CAPTURE && time_alert_armed && !level_overlay)
        screen_light = visible;
    if (!urgent || visible)
        label(49, LEFT, mode == LISTEN || mode == PAUSED ? "CARD LEFT" : "REMAINING", SMALL);
    if (space == MAX32 || (idle_scan && !space)) {
        const H4nGlyph *dash = original_glyph('-', 0);
        packed_pixels(7, LEFT, dash->columns, 5);
        packed_pixels(7, LEFT + 6, dash->columns, 5);
        lcd_frame[7][17] = 0x24;
        packed_pixels(7, 20, dash->columns, 5);
        packed_pixels(7, 26, dash->columns, 5);
    } else if (!space) {
        if (mode == CAPTURE)
            screen_light = FLASH_LIGHT;
        label(56, LEFT, "FULL", BOLD);
    } else if (seconds <= ALERT_MAX * 60) {
        if (visible) {
            Word mins = (Word)seconds / 60;
            clock_pair(4, mins);
            ICON(7, 16, minutes);
            clock_pair(27, (Word)seconds - mins * 60);
            letter(7, 39, 's', 0);
        }
    } else {
        U32 mins = divide(seconds, 60), h = divide(mins, 60);
        /* The left counter fits three leading digits. Switch to days
         * and hours before a long estimate would roll over to zero. */
        Word days = h >= 1000;
        U32 major = days ? divide(h, 24) : h;
        Word x = major < 100 ? 4 : scanning ? 3 : 1;
        Word unit = major < 100 ? 16 : x + 18;
        clock_major(x, major);
        if (days) {
            letter(7, unit, 'd', 0);
            clock_pair(27, (Word)(h - major * 24));
            ICON(7, 39, hours);
        } else {
            ICON(7, unit, hours);
            clock_pair(27, (Word)(mins - h * 60));
            ICON(7, 39, minutes);
        }
    }
    if (scanning) {
        /* Keep columns 49–51 clear before a four-digit take number. */
        Word i;
        for (i = 44; i; --i)
            lcd_frame[7][i + 4] = lcd_frame[7][i - 1];
        pixels(7, 1, h4n_scan[(ticks >> 8) & 7], LEN(h4n_scan[0]));
    }
}
static void counters(void)
{
    Word running = mode == CAPTURE || mode == LISTEN || mode == PAUSED;
    if (!mounted && !running)
        return;
    rule(46);
    remaining();
    take_counter();
    if (running) {
        right(49, RIGHT, scrubbing ? "SEEK" : "ELAPSED", SMALL);
        timer();
    }
}
/* Composite last, below the live meters or between the menu and footer. */
static Word overlay_box(void)
{
    Word meters = page == HOME && !debug_page;
    Word y = meters ? 35 : 17;
    Word x, i;
    if (meters) {
        for (x = 0; x < 128; ++x)
            lcd_frame[4][x] &= 1; /* Track 4 ends at pixel 32. */
        for (i = 5; i < 8; ++i)
            clear_words(lcd_frame[i], 128);
    } else {
        for (x = 0; x < 128; ++x) {
            lcd_frame[1][x] &= debug_page ? 0 : 7;
            lcd_frame[6][x] &= debug_page ? 0 : 0xf0;
        }
        for (i = 2; i < 6; ++i)
            clear_words(lcd_frame[i], 128);
    }
    box(y, LEFT, RIGHT - LEFT, 28);
    return y;
}
static void power_hint(void)
{
    Word y = overlay_box();
    const char *line = "STOP RECORDING";
    center(y + 5, line, BOLD);
    center(y + 16, "FIRST", BOLD);
}
static void level_dialog(void)
{
    static const char *const levels[] = {"5", "10", "20", "30", "40", "50", "60", "70"};
    Word y = overlay_box();
    Word i, x, steps, active, pitch;
    const char *name, *value;
    char digits[3];
    if (level_overlay == LEVEL_PLAY_FIRST || level_overlay == LEVEL_FIXED_SPEED) {
        center(y + 10, level_overlay == LEVEL_PLAY_FIRST ? "Press PLAY first" : "WV Lossy: 1x only", BOLD);
        return;
    }
    if (level_overlay == LEVEL_INPUT_ERROR) {
        label(y + 10, 12, "Input error", BOLD);
        return;
    }
    if (level_overlay == LEVEL_VOLUME) {
        Word v = volume;
        name = "Volume";
        digits[2] = 0;
        value = decimal_field(digits, 2, v);
        steps = 31;
        active = v;
        pitch = 3;
    } else {
        Word gain = gains[source];
        name = !source ? (four_track ? "Gain 3+4" : "Mic gain") :
               link_inputs ? "Gain 1+2" : source == SOURCE_IN1 ? "Gain 1" : "Gain 2";
        value = levels[gain];
        steps = 8;
        active = gain + 1;
        pitch = 12;
    }
    label(y + 5, 12, name, NORMAL);
    right(y + 5, 116, value, BOLD);
    x = (128 - steps * pitch + 1) / 2;
    for (i = 0; i < steps; ++i) {
        Word j;
        for (j = 0; j < pitch - 1; ++j)
            column(y + 16, x + j, i < active ? 0x7f : 0x40);
        x += pitch;
    }
}
static void buffer_readout(Word percent)
{
    char line[] = "Buffer used: %100";
    if (percent < 100) {
        char *digits = line + sizeof("Buffer used: %") - 1;
        decimal_field(digits, 2, percent);
        digits[2] = 0;
    }
    right(36, RIGHT, line, NORMAL);
}
static void large_line(Word y, const char *s);
static void home(void)
{
    Word i, update = TICKS(last_meter) >= METER_MS;
    Word four = four_meters();
    Word high = mode == CAPTURE && fill >= capture_capacity() / 2;
    Word playing = mode == LISTEN || mode == PAUSED;
    /* Reserve the same gutter for all live jack states, even during debounce. */
    Word rear = !playing && ext_mic && (four || source == SOURCE_MIC);
    Word external = !playing && (four || source != SOURCE_MIC);
    Word offset = external || rear ? 4 : 0;
    Word show_buffer = debug_info && (playing || (mode == CAPTURE && buffer_percent > 10));
    Word fmt = playing ? audio_format : recording_profile();
    Word type = playing ? active_wv : wavpack;
    if (mode == CAPTURE) {
        if (record_led)
            ICON(0, 4, record);
        else
            ICON(0, 4, record_outline);
        label(0, 15, gaps ? "GAP" : "REC", BOLD);
    } else if (mode == LISTEN) {
        ICON(0, 4, play);
        label(0, 15, "PLAY", BOLD);
    } else if (mode == PAUSED) {
        ICON(0, 4, pause);
        label(0, 15, "PAUSE", BOLD);
    } else {
        ICON(0, 4, stop);
        label(0, 15, "STOP", BOLD);
    }
    if (controls_locked)
        label(1, 51, "HOLD", SMALL);
    else if (play_speed && playing) {
        static const char *const speeds[] = {"1X", "1.25X", "1.5X", "1.75X", "2X", "0.5X"};
        label(1, 51, speeds[play_speed], SMALL);
    } else if (stamina && !playing)
        label(1, 44, NOTICE_STAMINA, SMALL);
    else if (!four && type)
        label(1, 51, type == WV_LOSSY ? "LOSSY" : "WV", SMALL);
    right(0, (type == WV_LOSSY || stamina) ? 109 : 107, format_name(fmt), NORMAL);
    if (battery == POWER_ADAPTER)
        ICON(0, 111, plug);
    else if (battery || !(ticks & 512)) {
        ICON(0, 111, battery);
        for (i = 0; i < battery; i++)
            lcd_frame[0][113 + i * 3] = lcd_frame[0][114 + i * 3] = 93;
    }
    if (debug_page) {
        text(1, 2, "RX");
        hex(1, 33, peak[0], 4);
        hex(1, 78, peak[1], 4);
        text(2, 2, "PCM");
        hex(2, 33, fill, 4);
        hex(2, 78, high_water, 4);
        text(3, 2, "CL");
        hex(3, 24, disk.next, 8);
        text(3, 77, "FAT");
        text(3, 101, "32");
        text(4, 2, "CMD");
        sd_diagnostic(4, 32);
        text(5, 2, "LBA");
        hex(5, 32, sd_lba, 8);
        hex(5, 91, sd_retries, 4);
        text(6, 2, "PART");
        number(6, 36, part, 1, 0);
        text(6, 61, "GAPS");
        number(6, 98, gaps, 1, 0);
        if (mode == CAPTURE || mode == LISTEN || mode == PAUSED)
            timer();
        return;
    }
    if (four != last_four) {
        clear_words(width, LEN(width));
        clear_words(hold, LEN(hold));
        last_four = four;
        update = 1;
    }
    rule(8);
    for (i = 0; i < (four ? 4 : 2); ++i)
        meter(i, update, four, offset);
    /* Only live input gains are paired. In 4CH, MIC is always 3+4,
     * regardless of which gain the user is currently adjusting. */
    if (!playing) {
        Word w = offset ? 2 : 3;
        if ((!four && source == SOURCE_MIC) || link_inputs)
            meter_bracket(9, 12, four, w);
        if (four)
            meter_bracket(9, 24, four, w);
    }
    if (offset || phantom || phantom_problem)
        input_marks(four, external, rear);
    if (update)
        last_meter = ticks;
    if (!four || absent || (mounted && !high && !show_buffer))
        scale(four, offset);
    if (absent) {
        /* Start visible, then blink on the existing home refresh. */
        if (!no_card_active) {
            no_card_start = ticks;
            no_card_active = 1;
        }
        if (!(TICKS(no_card_start) & 512))
            large_line(48, "NO CARD");
    } else if (!mounted) {
        label(34, LEFT, "Card offline", NORMAL);
        if (!unsupported)
            hint_at(FOOT_Y, LEFT, CAP_STOP, "RETRY");
    } else if (show_buffer)
        /* Slot occupancy is live. Keep zero visible while the last TX blocks drain. */
        buffer_readout(playing ? (fill * 100 + PLAY_SLOTS / 2) / PLAY_SLOTS : buffer_percent);
    if (high) {
        if (show_buffer)
            label(34, LEFT, "HIGH", ALERT);
        else
            label(40, 49, "BUFFER HIGH", ALERT);
    }
    counters();
}
static const H4nTallGlyph *large_glyph(char c)
{
    Word i;
    for (i = 0; i < LEN(h4n_large); ++i)
        if (h4n_large[i].character == c)
            return &h4n_large[i];
    return &h4n_large[LEN(h4n_large) - 1]; /* '?' */
}

static void large_line(Word y, const char *s)
{
    const char *end = s;
    Word ink = 0, n = 0, gap, w, x;
    while (*end && *end != '\n') {
        ink += *end == ' ' ? 3 : large_glyph(*end)->width;
        ++end;
        ++n;
    }
    if (!n)
        return;
    gap = ink + 2 * (n - 1) <= RIGHT - LEFT ? 2 : 1;
    w = ink + gap * (n - 1);
    x = w <= RIGHT - LEFT ? (128 - w) / 2 : LEFT;
    for (; s < end; ++s) {
        if (*s == ' ')
            x += 3;
        else {
            const H4nTallGlyph *g = large_glyph(*s);
            Word i;
            /* Split before shifting to preserve descenders on the 16-bit DSP. */
            for (i = 0; i < g->width; ++i) {
                column(y, x, g->columns[i] & 255);
                column(y + 8, x++, g->columns[i] >> 8);
            }
        }
        x += gap;
    }
}
static void full_dialog(void)
{
    Word x, row;
    Word left = (128 - hint_width(CAP_STOP, "DISMISS")) / 2;
    home();
    /* Preserve the transport, take and clocks around the alert. */
    for (x = 0; x < 128; ++x) {
        lcd_frame[1][x] &= 1;
        lcd_frame[5][x] &= 0xc0;
    }
    for (row = 2; row < 5; ++row)
        clear_words(lcd_frame[row], 128);
    box(11, LEFT, RIGHT - LEFT, 34);
    large_line(14, NOTICE_CARD_FULL);
    hint_at(31, left, CAP_STOP, "DISMISS");
    screen_light = FLASH_LIGHT;
}
static const char *diagnostic(void)
{
    if (message == NOTICE_PLAY_TX_STALL)
        return "TX STALL";
    if (message == NOTICE_PLAY_UNDERRUN)
        return tx_issue == TX_DMA_ERROR ? "DMA FAULT" : tx_issue ? "REFILL LATE" : "QUEUE EMPTY";
    if (message == NOTICE_RX_DMA_ERROR)
        return "RX DMA";
    if (message == NOTICE_SDRAM_ERROR)
        return "SDRAM";
    if (message == NOTICE_CODEC_ERROR)
        return "CODEC";
    if (message == NOTICE_CRC_MISMATCH)
        return "CRC MISMATCH";
    if (message == NOTICE_NO_CHECKSUM)
        return "NO CHECKSUM";
    if (message == NOTICE_WAV_SAVED_LOG_ERROR)
        return "REPORT ERROR";
    return 0;
}
static void notice(void)
{
    const char *second = message;
    while (*second && *second != '\n')
        ++second;
    if (message == NOTICE_PH_ADC || message == NOTICE_PH_BUS) {
        title(title_phantom);
        center(17, phantom == PH_UNKNOWN ? "Check power!" : "Power off", BOLD);
        center(32, message == NOTICE_PH_ADC ? NOTICE_PH_ADC : "Control failed", NORMAL);
        return;
    }
    if (message == NOTICE_STAMINA) {
        title(message);
        center(15, "Stereo WAV 44.1/16", BOLD);
        center(29, "Checksums off", NORMAL);
        center(39, "Restart with STAMINA off", NORMAL);
        return;
    }
    if (message == NOTICE_UNSUPPORTED_FORMAT) {
        title(message);
        center(16, "FAT32 or exFAT", BOLD);
        center(28, "Back up all files first", NORMAL);
        center(39, "Menu>Card>Erase card", NORMAL);
        return;
    }
    if (message == NOTICE_CANNOT_OPEN_SD) {
        title(message);
        if (debug_info) {
            number(2, text(2, LEFT, "SD ERROR  "), mount_attempts, 2, 0);
            sd_diagnostic(3, text(3, LEFT, "CMD  "));
        } else
            center(20, "Reinsert or swap cards", NORMAL);
        hint_at(38, (128 - hint_width(CAP_STOP, "RETRY")) / 2, CAP_STOP, "RETRY");
        return;
    }
    if (message == NOTICE_SCAN_FAILED || message == NOTICE_SD_ERROR) {
        title(message);
        center(20, "Back up your files", NORMAL);
        center(33, "Check card on a PC", NORMAL);
        return;
    }
    if (message == speed_test) {
        Word i;
        title(speed_test);
        right(2, RIGHT, "60 KiB", SMALL);
        for (i = 0; i < 2; ++i) {
            Word row = 2 + 2 * i;
            label(row * 8, LEFT, i ? "Read" : "Write", BOLD);
            speed_label(row * 8, RIGHT, card_rate[i].tenths, 0);
            text(row + 1, number(row + 1, text(row + 1, LEFT, "Slowest  "), card_rate[i].slowest, 1, 0), " ms");
        }
        return;
    }
    if (message == NOTICE_SETTINGS_NOT_SAVED) {
        const char *reason = preferences_status();
        large_line(2, message);
        if (*second)
            large_line(20, second + 1);
        center(40, reason, NORMAL);
        return;
    }
    if (*second) {
        large_line(8, message);
        large_line(27, second + 1);
    } else
        large_line(message == NOTICE_WAV_SAVED ? 25 : 18, message);
    if (message == NOTICE_NO_TAKES)
        center(39, "Try another folder", NORMAL);
    else if (!debug_info && message == NOTICE_NO_CHECKSUM)
        center(43, "No checksum file", NORMAL);
    else if (!debug_info && message == NOTICE_CRC_MISMATCH)
        center(43, "Audio may be damaged", NORMAL);
    else if (message == NOTICE_TEST_EXISTS)
        center(43, "Move H4NBENCH.TMP", NORMAL);
    else if (message == NOTICE_FORMAT_FAILED || message == NOTICE_CARD_REMOVED)
        center(43, "Reinsert the card", NORMAL);
    else if (!debug_info && message == NOTICE_PLAY_UNDERRUN)
        center(43, "Try another card", NORMAL);
    else if (debug_info && message == NOTICE_CRC_MATCH && verify_tenths)
        speed_label(43, RIGHT, verify_tenths, 0);
    else if (debug_info) {
        const char *detail = diagnostic();
        if (detail)
            center(44, detail, NORMAL);
    }
}
enum { FIGURE_WIDTH = 2 * LEN(h4n_figures[0]) };
static void figure(Word row, Word x, Word digit)
{
    Word i;
    for (i = 0; i < 3; ++i)
        packed_pixels(row + i, x, h4n_figures[3 * digit + i], FIGURE_WIDTH);
}
static Word percent_digits(Word row, Word middle, Word value)
{
    enum { FIGURE_PITCH = 16 };
    Word figures[4], n = 0, x;
    if (value > 100)
        value = 100;
    figures[n++] = 10; /* percent sign */
    do {
        figures[n++] = value % 10;
        value /= 10;
    } while (value);
    x = middle - (FIGURE_PITCH * n - 2) / 2;
    while (n) {
        figure(row, x, figures[--n]);
        x += FIGURE_PITCH;
    }
    return x;
}
static void percent_complete(Word value, Word bar)
{
    enum { BAR_WIDTH = RIGHT - LEFT - 4 };
    Word i, filled = bar > 100 ? BAR_WIDTH : bar * BAR_WIDTH / 100;
    Word x = percent_digits(1, (128 - 7 - span("complete", NORMAL)) / 2, value);
    label(18, x + 5, "complete", NORMAL);
    box(34, LEFT, RIGHT - LEFT, 9);
    for (i = 0; i < filled; ++i)
        column(36, LEFT + 2 + i, 0x1f);
}
static void power_reminder(Word middle)
{
    label(45, middle - span("Keep power on", NORMAL) / 2, "Keep power on", NORMAL);
    label(55, middle - span("Leave card in", NORMAL) / 2, "Leave card in", NORMAL);
}
static void batch_heading(void)
{
    char heading[22] = "Verify ", digits[6] = "00000";
    char *out = heading + 7, *p = decimal_field(digits, 5, batch.current);
    while (*p)
        *out++ = *p++;
    *out++ = ' ';
    *out++ = 'o';
    *out++ = 'f';
    *out++ = ' ';
    p = decimal_field(digits, 5, count);
    while (*p)
        *out++ = *p++;
    *out = 0;
    if (count <= 99)
        large_line(1, heading);
    else
        center(5, heading, NORMAL);
}
/* The document uses the space normally reserved for card capacity.
 * Keep a clear pixel between the progress fill and the folded corner. */
static void progress_icon(Word origin, Word pct, Word document)
{
    Word top = document ? 21 : 31;
    Word height = document ? (debug_info ? 30 : 40) : 31;
    Word width = document ? 34 : 28;
    Word corner = document ? 10 : 7;
    Word fold = origin + width - 1 - corner;
    Word y, x;
    for (y = 0; y < height; ++y) {
        Word notch = !document && y >= 9 && y < 15;
        Word left = origin + (notch ? 2 : 0);
        Word right = fold + (y < corner ? y : corner);
        Word row = top + y;
        column(row, left, 1);
        column(row, right, 1);
        if (notch && (y == 9 || y == 14))
            column(row, origin + 1, 1);
        if (document && y <= corner) {
            column(row, fold, 1);
            if (y == corner)
                for (x = fold + 1; x < right; ++x)
                    column(row, x, 1);
        }
        if (!y || y == height - 1) {
            for (x = left + 1; x < right; ++x)
                column(row, x, 1);
        } else if (y >= 2 && y < height - 2 && (y - 2) * 100 < pct * (height - 4)) {
            Word edge = document && y <= corner + 1 ? fold : right;
            for (x = left + 2; x <= edge - 2; ++x)
                column(row, x, 1);
        }
    }
}
static void time_left(U32 seconds)
{
    char field[] = "000m 00s left";
    const char *s;
    if (seconds >= 3600000UL)
        s = "Over 999h left";
    else {
        U32 minutes;
        if (seconds >= 3600) {
            seconds = divide(seconds, 60);
            field[3] = 'h';
            field[7] = 'm';
        }
        minutes = divide(seconds, 60);
        s = decimal_field(field + 5, 2, (Word)(seconds - minutes * 60));
        if (minutes)
            s = decimal_field(field, 3, (Word)minutes);
    }
    label(42, 85 - span(s, NORMAL) / 2, s, NORMAL);
}
/* A null job is the mount check. Leave space below the digits for
 * operation-specific guidance on Erase, Verify and both speed passes. */
static void card_progress(const char *job)
{
    Word document = job == verifying_wav;
    Word pct = progress_percent, origin = document ? 9 : job ? 12 : 25;
    if (document && batch.current)
        batch_heading();
    else
        large_line(1, job ? job : "Checking card");
    /* Before identification last_lba may still describe the previous card. */
    if (!document && (job || mount_pending == MOUNT_READING) && last_lba) {
        char size[] = "0000 GB";
        Word value = (Word)capacity_gb();
        const char *caption;
        if (!value) {
            size[5] = 'M';
            value = (Word)divide((last_lba + 1) * 8 + 7812, 15625);
        }
        caption = decimal_field(size, 4, value);
        label(20, origin + 14 - span(caption, NORMAL) / 2, caption, NORMAL);
    }
    progress_icon(origin, pct, document);
    if (!job) {
        if (pct)
            percent_digits(4, 84, pct);
        else
            pixels(5, 77, h4n_spinner[(ticks >> 8) & 3], LEN(h4n_spinner[0]));
        return;
    }
    percent_digits(2, 85, progress_number);
    if (job == formatting)
        power_reminder(85);
    else {
        if (document && debug_info && verify_tenths)
            speed_label(54, 53, verify_tenths, 0);
        if (document && verify_eta)
            time_left(verify_eta);
        hint_at(document ? FOOT_Y : 46, 85 - hint_width(CAP_STOP, "CANCEL") / 2, CAP_STOP, "CANCEL");
    }
}
static void busy_page(void)
{
    const unsigned char *dots = h4n_spinner[(ticks >> 9) & 3];
    if (checking || message == formatting)
        card_progress(message);
    else if (message == saving_wav && active_wv) {
        percent_complete(progress_number, progress_percent);
        label(1, LEFT, message, BOLD);
        pixels(0, RIGHT - LEN(h4n_spinner[0]), dots, LEN(h4n_spinner[0]));
        power_reminder(64);
    } else {
        large_line(18, message);
        pixels(5, (128 - LEN(h4n_spinner[0])) / 2, dots, LEN(h4n_spinner[0]));
    }
}
static void file_list(void)
{
    Word i, folders = page == FOLDER_PAGE, verify_page = page == VERIFY_PAGE;
    Word rows = folders ? LAST_FOLDER + 1 + FOLDER_FIRST : count + verify_page;
    Word top = cursor >= 4 ? cursor - 3 : 0;
    label(1, LEFT, folders ? title_folder : verify_page ? title_verify : "Playback", BOLD);
    if (!folders)
        folder_label(1, RIGHT);
    for (i = 0; i < 4 && top + i < rows; ++i) {
        Word row = top + i, y = LIST_Y + PITCH * i;
        if (folders) {
            char folder[VOICE_WIDTH+1];
            if (row < FOLDER_FIRST) {
                label(y, 6, row ? "Rename current" : "New folder", NORMAL);
                continue;
            }
            fit_title(folder,row-FOLDER_FIRST,104);
            label(y, 6, folder, NORMAL);
            if (row == disk.folder + FOLDER_FIRST) {
                Word j;
                for (j = 0; j < LEN(h4n_checkmark); ++j)
                    column(y, RIGHT - 10 + j, h4n_checkmark[j]);
            }
        } else if (verify_page && !row) {
            label(y, 6, "Verify all", NORMAL);
        } else {
            Word id = take_at(rows - 1 - row);
            char name[] = "Take 0000";
            decimal_field(name + 5, 4, id);
            label(y, 6, name, NORMAL);
            if (verify_page && batch.current) {
                Word status = verify_results()[id];
                right(y, RIGHT - 2, status == GOOD ? "Verified" :
                      status == NO_CRC ? "No checksum" : "Failed", NORMAL);
            }
        }
    }
    highlight(LIST_Y - 1 + PITCH * (cursor - top), LEFT, PITCH);
    if (folders && cursor < FOLDER_FIRST)
        actions("OPEN");
    else
    if (folders || verify_page)
        actions(folders ? "SET" : "VERIFY");
    else {
        hint_at(FOOT_Y, LEFT, CAP_PLAY, "PLAY");
        right_hint(FOOT_Y, CAP_WHEEL, "INFO");
    }
}
static void take_info(void)
{
    Word x;
    U32 m = divide(details.seconds, 60), h = divide(m, 60);
    char stem[12], name[13];
    name_audio(stem, details.id, 0, details.wv);
    audio_filename(name, stem, details.wv);
    label(1, LEFT, name, BOLD);
    folder_label(1, RIGHT);
    if (page == DELETE_PAGE) {
        label(15, LEFT, "Delete entire take?", BOLD);
        label(27, LEFT, "Cannot be undone", NORMAL);
        hint_at(FOOT_Y, LEFT, CAP_REC, "DELETE");
        right_hint(FOOT_Y, CAP_MENU, "BACK");
        return;
    }
    x = number(2, LEFT, h, 1, 0);
    x = number(2, text(2,x,":"), m - h * 60, 2, 0);
    number(2, text(2,x,":"), details.seconds - m * 60, 2, 0);
    if (details.sectors < 2048)
        text(2, number(2, 68, (details.sectors + 1) / 2, 1, 0), " KiB");
    else
        text(2, number(2, 68, details.sectors >> 11, 1, 0), " MiB");
    x = label(24, LEFT, details.four ? "4CH " : "2CH ", NORMAL);
    label(24, x, format_name(details.fmt), NORMAL);
    if (details.parts > 1)
        text(3, number(3, 78, details.parts, 1, 0), " parts");
    if (details.checksum == GOOD)
        center(38, "Ready to check", NORMAL);
    else {
        label(38, LEFT, "Checksum", NORMAL);
        right(38, RIGHT, details.checksum == VERIFIED ? "Verified" :
                        details.checksum == NO_CRC ? "Missing" : "Failed", NORMAL);
    }
    hint_at(FOOT_Y, LEFT, CAP_WHEEL, "CHECK");
    right_hint(FOOT_Y, CAP_REC, "DELETE");
}
static void summary_line(Word y, const char *name, Word value)
{
    char s[5];
    s[4] = 0;
    label(y, LEFT, name, NORMAL);
    right(y, RIGHT, decimal_field(s, 4, value), BOLD);
}
static void summary(void)
{
    title("Results");
    folder_label(2, RIGHT);
    summary_line(16, "Verified", batch.passed);
    summary_line(28, "Failed", batch.failed);
    summary_line(40, "No checksum", batch.missing);
    actions("VIEW");
}
static void voice_glyph(Word y, Word x, char c)
{
    const H4nGlyph *g = original_glyph(c, 0);
    Word j;
    for (j=0; j<5; ++j)
        column(y, x+j, c==' ' ? (j==0 || j==4 ? 0x70 : 0x40) : packed_column(g->columns, j));
}
/* Keep the track shortcut distinct from the characters it selects. */
static void voice_shortcut(Word y, Word x, char key, const char *action)
{
    const H4nGlyph *digit = original_glyph(key, 1);
    Word i;
    for (i = 0; i < 7; ++i) {
        Word bits = i == 0 || i == 6 ? 0x3e : 0x7f;
        if (i >= 2 && i < 5)
            bits ^= packed_column(digit->columns, i-2) << 1;
        column(y, x+i, bits);
    }
    label(y, x+9, action, NORMAL);
}
/* The selected character stays in the name. Six extra pixels around its
 * column leave a clear gap on both sides, even at the 20-character limit. */
static void voice_dial(void)
{
    char choices[VOICE_VISIBLE];
    Word i, x = (123 - 6*voice.length)/2;
    voice_choices(choices);
    voice_shortcut(1, LEFT, '1', "A-Z");
    voice_shortcut(1, 36, '2', "0-9");
    voice_shortcut(1, 68, '3', "Add");
    voice_shortcut(1, 100, '4', "Del");
    for (i=0; i<voice.length; ++i, x+=6) {
        if (i==voice.pos) {
            Word j;
            x+=3;
            voice_glyph(9, x, choices[0]);
            voice_glyph(17, x, choices[1]);
            voice_glyph(26, x, voice.draft);
            voice_glyph(35, x, choices[3]);
            voice_glyph(43, x, choices[4]);
            for (j=0; j<9; ++j) {
                Word mask = j==0 || j==8 ? 0x01fc : 0x03fe;
                lcd_frame[3][x-2+j] ^= mask & 255;
                lcd_frame[4][x-2+j] ^= mask >> 8;
            }
            x+=3;
        } else {
            voice_glyph(26, x, voice.text[i]);
            if (voice.marked[i]) {
                Word k;
                for (k=0; k<5; ++k)
                    column(35, x+k, 1);
            }
        }
    }
    hint_at(FOOT_Y, LEFT, CAP_WHEEL, "KEEP");
    right_hint(FOOT_Y, CAP_MENU, "UNDO");
}
/* Uncertain characters remain visible after DONE, when the user has
 * a chance to review the result before the second REC saves it. */
static void name_line(Word y, const char *s, const Word *marked)
{
    Word x=(129-6*(Word)strlen(s))/2, i, j;
    for (i=0; s[i]; ++i, x+=6) {
        const H4nGlyph *g = original_glyph(s[i], 0);
        for (j=0; j<5; ++j)
            column(y,x+j,s[i]==' ' ? 0 : packed_column(g->columns, j));
        if (marked && marked[i])
            for (j=0; j<5; ++j)
                column(y+9,x+j,1);
    }
}
static void voice_page(void)
{
    Word i, j, x;
    char current[VOICE_WIDTH+1];
    if (editor_dialog()) {
        title(voice.notice);
        if (voice.length)
            name_line(25, voice.text, 0);
        else
            center(25, "Use wheel to type", NORMAL);
        single_hint(CAP_MENU, "DISMISS");
        return;
    }
#ifdef WITH_SPEECH
    if (voice_processing()) {
        /* Reserve the full suffix so the title never shifts as dots appear. */
        title("Processing");
        label(2, LEFT + span("Processing", BOLD) + 1,
              "..." + (3 - voice.dots), BOLD);
    }
    if (voice.finishing) {
        name_line(22,voice.text,voice.marked);
        single_hint(CAP_STOP,"CANCEL");
        return;
    }
#endif
    folder_title(current,disk.folder);
    if (voice.accepted) {
        if (voice.creating) {
            title("Create folder?");
            name_line(27,voice.text,voice.marked);
        } else {
            title("Save new name?");
            name_line(16,current,0);
            name_line(37,voice.text,voice.marked);
            for (i=0; i<4; ++i) {
                column(26,60+i,3u<<i);
                column(26,67-i,3u<<i);
            }
        }
        if (!panel_warning)
            hint_at(FOOT_Y, LEFT, CAP_REC, "SAVE");
        right_hint(FOOT_Y, CAP_MENU, "EDIT");
        return;
    }
    if (voice.draft) {
        voice_dial();
        return;
    }
    if (voice.notice)
        title(voice.notice);
#ifdef WITH_SPEECH
    else if (!voice_processing()) {
        title(voice.creating ? (voice.length || voice.listening ? "New" : "New folder") : "Rename");
        if (voice.listening)
            right(2, RIGHT, voice_status(), NORMAL);
        else
#else
    else {
        title(voice.creating ? (voice.length ? "New" : "New folder") : "Rename");
#endif
        if (voice.length) {
            voice_shortcut(2, 68, '3', "Add");
            voice_shortcut(2, 100, '4', "Del");
        }
    }
    if (!voice.length && !voice.listening) {
        hint_at(22, LEFT, CAP_WHEEL, "TYPE");
#ifdef WITH_SPEECH
        right_hint(22, CAP_REC, "SPEAK");
#endif
        single_hint(CAP_MENU, "BACK");
        return;
    }
#ifdef WITH_SPEECH
    if (!voice.length) {
        label(16, LEFT, "Say one letter or", NORMAL);
        label(26, LEFT, "number at a time", NORMAL);
        hint_at(38, LEFT, CAP_WHEEL, "TYPE");
    } else
#endif
    {
        x = (129 - 6 * voice.length) / 2;
        for (i = 0; i < voice.length; ++i, x += 6) {
            voice_glyph(22, x, voice.text[i]);
            if (voice.marked[i])
                for (j=0; j<5; ++j)
                    column(31, x+j, 1);
            if (i == voice.pos) {
                for (j=0; j<4; ++j) {
                    Word bits = (1u << (j+1)) - 1;
                    column(16, x-1+j, bits);
                    column(16, x+5-j, bits);
                }
            }
        }
    }
    if (voice.length) {
        label(39, LEFT, "Turn to move", NORMAL);
        right_hint(37, CAP_WHEEL, "EDIT");
    }
#ifdef WITH_SPEECH
    if (voice.original) {
        hint_at(FOOT_Y, LEFT, CAP_REC, "SPEAK");
        right_hint(FOOT_Y, CAP_MENU, "BACK");
    } else
#endif
    {
        hint_at(FOOT_Y, LEFT, CAP_REC, "DONE");
        right_hint(FOOT_Y, CAP_MENU, "CANCEL");
    }
}
void paint(void)
{
    Word i;
    screen_light = LIGHT_DEFAULT;
    if (!absent || page != HOME || debug_page || level_overlay || shutdown_count)
        no_card_active = 0;
    for (i = 0; i < 8; i++)
        clear_words(lcd_frame[i], 128);
    if (shutdown_ready) {
        screen_light = 0;
        return;
    }
    if (shutdown_count) {
        title("Shut down");
        figure(3, (128 - FIGURE_WIDTH) / 2, shutdown_count);
        center(51, "Release to cancel", NORMAL);
    } else if (mount_pending && !absent)
        card_progress(0);
    else
        switch (page) {
        case HOME:
            home();
            break;
        case PLUG_CONFIRM:
            title(title_rear);
            center(17, "Plug-in power", BOLD);
            center(30, "Turn power on?", NORMAL);
            hint_at(FOOT_Y, LEFT, CAP_REC, "ON");
            right_hint(FOOT_Y, CAP_MENU, "CANCEL");
            break;
        case PHANTOM_PAGE:
        case PHANTOM_CONFIRM:
        case PHANTOM_WAIT:
            phantom_page();
            break;
        case MENU_PAGE:
            menu();
            break;
        case WAV_PAGE:
            formats();
            break;
        case SD_PAGE:
        case REVIEW_PAGE:
        case CONFIRM_PAGE:
            card_page();
            break;
        case DETAILS_PAGE:
        case DELETE_PAGE:
            take_info();
            break;
        case FILES_PAGE:
        case FOLDER_PAGE:
        case VERIFY_PAGE:
            file_list();
            break;
        case VOICE_PAGE:
            voice_page();
            break;
        case SUMMARY_PAGE:
            summary();
            break;
        case BUSY_PAGE:
            busy_page();
            break;
        case RESULT_PAGE:
            if (message == NOTICE_CARD_FULL) {
                full_dialog();
                break;
            }
            if (message == NOTICE_WAV_SAVED) {
                notice();
                break;
            }
            if (debug_info && io_error && message != NOTICE_SETTINGS_NOT_SAVED) {
                title(message);
                text(2, 3, "ERR");
                sd_diagnostic(2, 30);
                text(3, 3, "LBA");
                hex(3, 30, sd_lba, 8);
            } else
                notice();
            single_hint(CAP_MENU, "DISMISS");
            break;
        }
    if (page == HOME && mode == CAPTURE && (power_key || level_overlay == LEVEL_STOP_FIRST))
        power_hint();
    else if (stamina_hint && !shutdown_count) {
        Word y = overlay_box();
        center(y + 5, "STAMINA MODE", BOLD);
        center(y + 16, "Power off/on to apply", NORMAL);
    } else if (unlock_hint && !panel_warning && !shutdown_count) {
        Word y = overlay_box();
        center(y + 5, "Controls locked", BOLD);
        center(y + 16, "Slide to unlock", NORMAL);
    } else if (level_overlay && !shutdown_count)
        level_dialog();
    if (panel_warning) {
        /* A single badge for all pages, including long-running jobs. */
        for (i = 100; i < 128; ++i) {
            lcd_frame[0][i] = 0;
            lcd_frame[1][i] &= ~3u;
        }
        right(1, RIGHT, panel_warning == PANEL_KEYS_MISSING ? "KEYS" : "GPIO", SMALL);
    }
}
