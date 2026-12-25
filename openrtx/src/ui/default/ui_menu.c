/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <inttypes.h>
#include "core/utils.h"
#include "core/audio_stream.h"
#include "ui/ui_default.h"
#include "core/roger_beep.h"
#include "core/vox.h"
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#endif
#include "core/zones.h"
#ifdef CONFIG_DMR_TX
#include "protocols/DMR/DmrTx.h"
#endif
#ifdef CONFIG_NXDN_TX
#include "protocols/NXDN/NxdnTx.h"
#endif
#ifdef CONFIG_P25_TX
#include "protocols/P25/P25Tx.h"
#endif
#ifdef CONFIG_YSF_TX
#include "protocols/YSF/YsfTx.h"
#endif
#ifdef CONFIG_DSTAR_TX
#include "protocols/DSTAR/DstarTx.h"
#endif
#ifdef CONFIG_TETRA
#include "protocols/TETRA/TetraIds.h"
#endif
#ifdef CONFIG_P25
#include "protocols/P25/P25Status.h"
#endif
#ifdef CONFIG_POCSAG
#include "protocols/POCSAG/Pocsag.h"
#endif
#ifdef CONFIG_TETRAPOL
#include "protocols/TETRAPOL/Tetrapol.h"
#endif
#include "interfaces/radio.h"
#include "protocols/TETRA/TetraCallRec.h"
#include "interfaces/audio.h"
#ifdef CONFIG_MEMCH
#include "core/memch.h"
#endif
#include "interfaces/nvmem.h"
#include "interfaces/cps_io.h"
#include "interfaces/platform.h"
#include "interfaces/delays.h"
#include "core/memory_profiling.h"
#include "ui/ui_strings.h"
#include "core/voicePromptUtils.h"

#ifdef PLATFORM_TTWRPLUS
#include "drivers/baseband/SA8x8.h"
#endif

/* UI main screen helper functions, their implementation is in "ui_main.c" */
extern void _ui_drawMainBottom();
extern const char* _ui_getToneEnabledString(bool tone_tx_enable,
                            bool tone_rx_enable, bool use_abbreviation);

static char priorSelectedMenuName[MAX_ENTRY_LEN] = "\0";
static char priorSelectedMenuValue[MAX_ENTRY_LEN] = "\0";
static bool priorEditMode = false;
static uint32_t lastValueUpdate=0;

const char *display_timer_values[] =
{
    "OFF",
    "5 s",
    "10 s",
    "15 s",
    "20 s",
    "25 s",
    "30 s",
    "1 min",
    "2 min",
    "3 min",
    "4 min",
    "5 min",
    "15 min",
    "30 min",
    "45 min",
    "1 hour"
};
void _ui_reset_menu_anouncement_tracking()
 {
     *priorSelectedMenuName='\0';
     *priorSelectedMenuValue='\0';
 }

static bool DidSelectedMenuItemChange(char* menuName, char* menuValue)
{
    // menu name can't be empty.
    if ((menuName == NULL) || (*menuName == '\0'))
        return false;

    // If value is supplied it can't be empty but it does not have to be supplied.
    if ((menuValue != NULL) && (*menuValue == '\0'))
        return false;

    if (strcmp(menuName, priorSelectedMenuName) != 0)
    {
        strcpy(priorSelectedMenuName, menuName);
        if (menuValue != NULL)
            strcpy(priorSelectedMenuValue, menuValue);
        else
            *priorSelectedMenuValue = '\0'; // reset it since we've changed menu item.

        return true;
    }

    if ((menuValue != NULL) && (strcmp(menuValue, priorSelectedMenuValue) != 0))
    {
        // avoid chatter when value changes rapidly!
    uint32_t now=getTick();

        uint32_t interval=now - lastValueUpdate;
        lastValueUpdate = now;
        if (interval < 1000)
            return false;
        strcpy(priorSelectedMenuValue, menuValue);
        return true;
    }

    return false;
}
/*
Normally we determine if we should say the word menu if a menu entry has no
associated value that can be changed.
There are some menus however with no associated value which are not submenus,
e.g. the entries under Channels, contacts, Info,
which are navigable but not modifyable.
*/
static bool ScreenContainsReadOnlyEntries(int menuScreen)
{
    switch (menuScreen)
    {
    case MENU_CHANNEL:
    case MENU_CONTACTS:
    case MENU_INFO:
        return true;
    }
    return false;
}

static void announceMenuItemIfNeeded(char* name, char* value, bool editMode)
{
    if (state.settings.vpLevel < vpLow)
        return;

    if ((name == NULL) || (*name == '\0'))
        return;

    if (DidSelectedMenuItemChange(name, value) == false)
        return;

    // Stop any prompt in progress and/or clear the buffer.
    vp_flush();

    vp_announceText(name, vpqDefault);
// We determine if we should say the word Menu as follows:
// The name has no  associated value ,
// i.e. does not represent a modifyable name/value pair.
// We're not in edit mode.
// The screen is navigable but entries  are readonly.
    if (!value && !editMode && !ScreenContainsReadOnlyEntries(state.ui_screen))
        vp_queueStringTableEntry(&currentLanguage->menu);

    if (editMode)
        vp_queuePrompt(PROMPT_EDIT);
    if ((value != NULL) && (*value != '\0'))
        vp_announceText(value, vpqDefault);

    vp_play();
}

/**
 * Width of a text in pixels. gfx_getTextWidth() stops counting at the
 * screen width: measure a few letters at a time.
 */
static uint16_t _ui_menuTextWidth(fontSize_t font, const char *text)
{
    char part[5];
    uint16_t width = 0;
    size_t len = strlen(text);

    for (size_t i = 0; i < len; i += sizeof(part) - 1) {
        snprintf(part, sizeof(part), "%s", text + i);
        width += gfx_getTextWidth(font, part);
    }
    return width;
}

/**
 * Print a menu line of a name and its value, the value on the right. When
 * both do not fit, the value goes a size smaller, and if still too long
 * the name is cut short: they never overlap.
 */
static void _ui_printNameValue(point_t pos, color_t color, char *name,
                               const char *value)
{
    const uint16_t gap = 4;
    fontSize_t valueFont = layout.menu_font;
    uint16_t nameW = _ui_menuTextWidth(layout.menu_font, name);
    uint16_t valueW = _ui_menuTextWidth(valueFont, value);

    if (nameW + gap + valueW > CONFIG_SCREEN_WIDTH
        && valueFont > FONT_SIZE_5PT) {
        valueFont = (fontSize_t)(valueFont - 1);
        valueW = _ui_menuTextWidth(valueFont, value);
    }

    size_t len = strlen(name);
    while (len > 1 && nameW + gap + valueW > CONFIG_SCREEN_WIDTH) {
        name[--len] = '\0';
        name[len - 1] = '.';
        nameW = _ui_menuTextWidth(layout.menu_font, name);
    }

    gfx_print(pos, layout.menu_font, TEXT_ALIGN_LEFT, color, "%s", name);
    // As text: a value may hold a %
    gfx_print(pos, valueFont, TEXT_ALIGN_RIGHT, color, "%s", value);
}

uint16_t _ui_listFirst(uint16_t sel, uint16_t rows, uint16_t count)
{
    /* One list is on screen at a time: one window for all of them */
    static uint16_t top;

    if (rows == 0)
        rows = 1;
    if (sel < top)
        top = sel;
    else if (sel >= top + rows)
        top = sel - rows + 1;
    if (count > 0 && top + rows > count)
        top = (count > rows) ? count - rows : 0;
    return top;
}

/* Forward declarations for O(1) list-length lookup in menu chrome */
static int _ui_getChannelModeEntry(char *buf, uint8_t max_len, uint8_t index);
static int _ui_getChannelOfModeName(char *buf, uint8_t max_len, uint8_t index);
static uint8_t _ui_channelModeCount(void);
static int _ui_channelCountOfMode(uint8_t mode);
static uint8_t listedMode;
#ifdef CONFIG_MEMCH
static int _ui_cheditListEntry(char *buf, uint8_t max_len, uint8_t index);
#endif

static uint8_t _ui_probeMenuCount(int (*getCurrentEntry)(char *buf, uint8_t max_len, uint8_t index))
{
    if (getCurrentEntry == _ui_getChannelModeEntry)
        return _ui_channelModeCount();
    if (getCurrentEntry == _ui_getChannelOfModeName) {
        int c = _ui_channelCountOfMode(listedMode);
        return (c > 255) ? 255 : (c > 0 ? (uint8_t)c : 0);
    }
#ifdef CONFIG_MEMCH
    if (getCurrentEntry == _ui_cheditListEntry)
        return (MEMCH_SLOTS > 255) ? 255 : (uint8_t)MEMCH_SLOTS;
#endif
    char tmp[MAX_ENTRY_LEN];
    uint8_t count = 0;
    while (count < 64 && (*getCurrentEntry)(tmp, sizeof(tmp), count) != -1)
        count++;
    return count;
}

static void _ui_drawMenuChrome(uint8_t selected, uint8_t scroll,
                               uint8_t visible, uint8_t total)
{
    static const color_t muted = { 150, 150, 150, 255 };
    static const color_t track = { 50, 50, 50, 255 };
    if (total > 1) {
        point_t cpos = { layout.horizontal_pad, (uint16_t)(layout.top_pos.y - 1) };
        gfx_print(cpos, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT, muted, "%u/%u",
                  (unsigned)(selected + 1), (unsigned)total);
    }
    if (total > visible && visible > 0) {
        uint16_t trackY = layout.top_h + 2;
        uint16_t trackH = (CONFIG_SCREEN_HEIGHT > trackY + 2)
                              ? (CONFIG_SCREEN_HEIGHT - trackY - 2) : 4;
        uint16_t thumbH = (uint16_t)((uint32_t)trackH * visible / total);
        if (thumbH < 6)
            thumbH = 6;
        if (thumbH > trackH)
            thumbH = trackH;
        uint8_t maxScroll = (uint8_t)(total - visible);
        uint8_t sc = (scroll > maxScroll) ? maxScroll : scroll;
        uint16_t thumbY = trackY;
        if (maxScroll > 0 && trackH > thumbH)
            thumbY = (uint16_t)(trackY + (uint32_t)(trackH - thumbH) * sc / maxScroll);
        point_t tp = { (uint16_t)(CONFIG_SCREEN_WIDTH - 2), trackY };
        gfx_drawRect(tp, 2, trackH, track, true);
        point_t bp = { (uint16_t)(CONFIG_SCREEN_WIDTH - 2), thumbY };
        gfx_drawRect(bp, 2, thumbH, muted, true);
    }
}

static void _ui_drawMenuBg(void)
{
    uint8_t th = last_state.settings.uiTheme;
    color_t bodyBg, ruleCol;
    if (th == 1) {
        /* DM32 Dark */
        bodyBg  = (color_t){   0,   0,   0, 255 };
        ruleCol = (color_t){  72,  72,  72, 255 };
    } else if (th == 2) {
        /* UV-K1 F4HWN */
        bodyBg  = (color_t){   8,  16,  24, 255 };
        ruleCol = (color_t){  64, 210, 240, 255 };
    } else {
        /* Classique */
        bodyBg  = (color_t){  20,  40,  68, 255 };
        ruleCol = (color_t){  90, 185, 255, 255 };
    }
    point_t rule = { 0, layout.top_h };
    gfx_drawRect(rule, CONFIG_SCREEN_WIDTH, 1, ruleCol, true);
    point_t body = { 0, (uint16_t)(layout.top_h + 1) };
    uint16_t bh = (CONFIG_SCREEN_HEIGHT > body.y)
                      ? (uint16_t)(CONFIG_SCREEN_HEIGHT - body.y) : 1;
    gfx_drawRect(body, CONFIG_SCREEN_WIDTH, bh, bodyBg, true);
}

void _ui_drawMenuList(uint8_t selected, int (*getCurrentEntry)(char *buf, uint8_t max_len, uint8_t index))
{
    _ui_drawMenuBg();
    uint8_t th = last_state.settings.uiTheme;
    color_t fgNorm = (th == 2) ? (color_t){ 235, 248, 255, 255 } : color_white;
    color_t selBg  = (th == 1) ? (color_t){  32,  96, 200, 255 }
                   : (th == 2) ? (color_t){  64, 210, 240, 255 }
                               : (color_t){ 220, 238, 255, 255 };
    color_t selFg  = (th == 1) ? color_white : color_black;

    point_t pos = layout.line1_pos;
    // Number of menu entries that fit in the screen height
    uint8_t entries_in_screen = (CONFIG_SCREEN_HEIGHT - 1 - pos.y) / layout.menu_h + 1;
    uint8_t total = _ui_probeMenuCount(getCurrentEntry);
    uint8_t scroll = _ui_listFirst(selected, entries_in_screen, total);
    char entry_buf[MAX_ENTRY_LEN] = "";
    color_t text_color = fgNorm;
    for(int item=0, result=0; (result == 0) && (pos.y < CONFIG_SCREEN_HEIGHT); item++)
    {
        // Call function pointer to get current menu entry string
        result = (*getCurrentEntry)(entry_buf, sizeof(entry_buf), item+scroll);
        if(result != -1)
        {
            text_color = fgNorm;
            if(item + scroll == selected)
            {
                text_color = selFg;
                // Draw rectangle under selected item, compensating for text height
                point_t rect_pos = {0, pos.y - layout.menu_h + 3};
                gfx_drawRect(rect_pos, CONFIG_SCREEN_WIDTH - ((total > entries_in_screen) ? 3 : 0),
                             layout.menu_h, selBg, true);
                announceMenuItemIfNeeded(entry_buf, NULL, false);
            }
            gfx_print(pos, layout.menu_font, TEXT_ALIGN_LEFT, text_color, "%s", entry_buf);
            pos.y += layout.menu_h;
        }
    }
    _ui_drawMenuChrome(selected, scroll, entries_in_screen, total);
}

void _ui_drawMenuListValueMax(ui_state_t* ui_state, uint8_t selected,
                              uint8_t max_rows,
                              int (*getCurrentEntry)(char *buf, uint8_t max_len, uint8_t index),
                              int (*getCurrentValue)(char *buf, uint8_t max_len, uint8_t index))
{
    _ui_drawMenuBg();
    uint8_t th = last_state.settings.uiTheme;
    color_t fgNorm = (th == 2) ? (color_t){ 235, 248, 255, 255 } : color_white;
    color_t selBg  = (th == 1) ? (color_t){  32,  96, 200, 255 }
                   : (th == 2) ? (color_t){  64, 210, 240, 255 }
                               : (color_t){ 220, 238, 255, 255 };
    color_t selFg  = (th == 1) ? color_white : color_black;
    color_t editBd = (th == 1) ? (color_t){ 240, 168,   0, 255 } : yellow_fab413;

    point_t pos = layout.line1_pos;
    // Number of menu entries that fit in the screen height
    uint8_t entries_in_screen = (CONFIG_SCREEN_HEIGHT - 1 - pos.y) / layout.menu_h + 1;
    if ((max_rows > 0) && (entries_in_screen > max_rows))
        entries_in_screen = max_rows;
    uint8_t total = _ui_probeMenuCount(getCurrentEntry);
    uint8_t scroll = _ui_listFirst(selected, entries_in_screen, total);
    char entry_buf[MAX_ENTRY_LEN] = "";
    char num_buf[MAX_ENTRY_LEN + 6] = "";
    char value_buf[MAX_ENTRY_LEN] = "";
    color_t text_color = fgNorm;
    for(int item=0, result=0;
        (result == 0) && (pos.y < CONFIG_SCREEN_HEIGHT) && (item < entries_in_screen);
        item++)
    {
        // Call function pointer to get current menu entry string
        result = (*getCurrentEntry)(entry_buf, sizeof(entry_buf), item+scroll);
        // Call function pointer to get current entry value string
        result = (*getCurrentValue)(value_buf, sizeof(value_buf), item+scroll);
        if(result != -1)
        {
            text_color = fgNorm;
            if(item + scroll == selected)
            {
                // Draw rectangle under selected item, compensating for text height
                // If we are in edit mode, draw a hollow rectangle
                text_color = selFg;
                bool full_rect = true;
                color_t rect_col = selBg;
                if(ui_state->edit_mode)
                {
                    text_color = fgNorm;
                    full_rect = false;
                    rect_col = editBd;
                }
                point_t rect_pos = {0, pos.y - layout.menu_h + 3};
                gfx_drawRect(rect_pos, CONFIG_SCREEN_WIDTH - ((total > entries_in_screen) ? 3 : 0),
                             layout.menu_h, rect_col, full_rect);
                bool editModeChanged = priorEditMode != ui_state->edit_mode;
                priorEditMode = ui_state->edit_mode;
                if (editModeChanged)
                    priorSelectedMenuName[0]='\0';
                if (!ui_state->edit_mode || editModeChanged)
                {
                    announceMenuItemIfNeeded(entry_buf, value_buf,
                                             ui_state->edit_mode);
                }
            }
            if (entry_buf[0] >= '0' && entry_buf[0] <= '9')
                sniprintf(num_buf, sizeof(num_buf), "%s", entry_buf);
            else
                sniprintf(num_buf, sizeof(num_buf), "%u.%s",
                          (unsigned)(item + scroll + 1), entry_buf);
            _ui_printNameValue(pos, text_color, num_buf, value_buf);
            pos.y += layout.menu_h;
        }
    }
    _ui_drawMenuChrome(selected, scroll, entries_in_screen, total);
}

void _ui_drawMenuListValue(ui_state_t* ui_state, uint8_t selected,
                           int (*getCurrentEntry)(char *buf, uint8_t max_len, uint8_t index),
                           int (*getCurrentValue)(char *buf, uint8_t max_len, uint8_t index))
{
    _ui_drawMenuListValueMax(ui_state, selected, 0, getCurrentEntry,
                             getCurrentValue);
}

void _ui_freqTyped(char *buf, const ui_state_t *ui)
{
    uint32_t place = 100000000; /* First digit typed: 100 MHz */
    uint8_t n = 0;

    for (uint8_t i = 1; i <= FREQ_DIGITS; i++, place /= 10)
    {
        if (i == 4)
            buf[n++] = '.';
        buf[n++] = (i <= ui->input_position)
                       ? (char)('0' + ui->new_rx_frequency / place % 10)
                       : '_';
    }
    buf[n] = '\0';
}

int _ui_getMenuTopEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= menu_num) return -1;
    sniprintf(buf, max_len, "%u. %s", (unsigned)(index + 1), menu_items[index]);
    return 0;
}

/* Mode picker overlay (Side+5 / long-5): numbered 1..N (must match ui.c) */
#define MPICK_FM_25   0x81U
#define MPICK_NFM_12  0x82U
#define MPICK_NFM_6   0x83U
#define MPICK_WFM     0x84U
#define MPICK_NXDN48  0x85U
#define MPICK_NXDN96  0x86U

static const uint8_t modePickModes[] = {
    MPICK_FM_25,
    MPICK_NFM_12,
    MPICK_NFM_6,
#ifdef CONFIG_BCAST_FM
    MPICK_WFM,
#endif
    OPMODE_AM,
    OPMODE_AUTO,
#ifdef CONFIG_DMR_RX
    OPMODE_DMR,
#endif
#ifdef CONFIG_TETRA
    OPMODE_TETRA,
#endif
#ifdef CONFIG_M17
    OPMODE_M17,
#endif
#ifdef CONFIG_NXDN_RX
    MPICK_NXDN48,
    MPICK_NXDN96,
#endif
#ifdef CONFIG_P25
    OPMODE_P25,
#endif
#ifdef CONFIG_YSF
    OPMODE_YSF,
#endif
#ifdef CONFIG_DSTAR
    OPMODE_DSTAR,
#endif
#ifdef CONFIG_POCSAG
    OPMODE_POCSAG,
#endif
#ifdef CONFIG_TETRAPOL
    OPMODE_TETRAPOL,
#endif
};
static const char *const modePickNames[] = {
    "FM (25k)",
    "NFM (12.5k)",
    "NFM+ (6.25k)",
#ifdef CONFIG_BCAST_FM
    "WFM (86-108)",
#endif
    "AM Avia",
    "AUTO (Detect)",
#ifdef CONFIG_DMR_RX
    "DMR",
#endif
#ifdef CONFIG_TETRA
    "TETRA",
#endif
#ifdef CONFIG_M17
    "M17",
#endif
#ifdef CONFIG_NXDN_RX
    "NXDN 4800",
    "NXDN 9600",
#endif
#ifdef CONFIG_P25
    "P25",
#endif
#ifdef CONFIG_YSF
    "YSF",
#endif
#ifdef CONFIG_DSTAR
    "D-STAR",
#endif
#ifdef CONFIG_POCSAG
    "POCSAG",
#endif
#ifdef CONFIG_TETRAPOL
    "TETRAPOL",
#endif
};
#define MODE_PICK_COUNT (sizeof(modePickModes) / sizeof(modePickModes[0]))

static int _ui_getModePickEntry(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= MODE_PICK_COUNT)
        return -1;
    sniprintf(buf, max_len, "%u.%s", (unsigned)(index + 1),
              modePickNames[index]);
    return 0;
}

static int _ui_getModePickValue(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= MODE_PICK_COUNT)
        return -1;
    uint8_t curTag = (ui_autoModeStatus() != NULL) ? OPMODE_AUTO : last_state.channel.mode;
    if (curTag == OPMODE_FM) {
        curTag = (last_state.channel.bandwidth == BW_25)   ? MPICK_FM_25 :
                 (last_state.channel.bandwidth == BW_6_25) ? MPICK_NFM_6 : MPICK_NFM_12;
    }
    if (modePickModes[index] == curTag)
        sniprintf(buf, max_len, "actif");
    else
        buf[0] = '\0';
    return 0;
}

void _ui_drawModePick(ui_state_t *ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "Mode");
    _ui_drawMenuListValue(ui_state, ui_state->mode_pick_sel,
                          _ui_getModePickEntry, _ui_getModePickValue);
}

int _ui_getSettingsEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_num) return -1;
    sniprintf(buf, max_len, "%u. %s", (unsigned)(index + 1),
              settings_items[_ui_settingsItemAt(index,
                                                last_state.channel.mode)]);
    return 0;
}

int _ui_getDisplayEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= display_num) return -1;
    sniprintf(buf, max_len, "%s", display_items[index]);
    return 0;
}

int _ui_getDisplayValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= display_num) return -1;
    uint8_t value = 0;
    switch(index)
    {
#ifdef CONFIG_SCREEN_BRIGHTNESS
        case D_BRIGHTNESS:
            value = last_state.settings.brightness;
            break;
#endif
#ifdef CONFIG_SCREEN_CONTRAST
        case D_CONTRAST:
            value = last_state.settings.contrast;
            break;
#endif
        case D_TIMER:
            sniprintf(buf, max_len, "%s",
                     display_timer_values[last_state.settings.display_timer]);
            return 0;
        case D_DIM_TIMER:
            sniprintf(buf, max_len, "%s",
                     display_timer_values[last_state.settings.dimTimer]);
            return 0;
        case D_DIM_LEVEL: {
            uint8_t pct = last_state.settings.dimLevel;
            sniprintf(buf, max_len, "%u%%",
                      (pct == 0) ? DIM_LEVEL_DEFAULT : pct);
            return 0;
        }
        case D_BATTERY: {
            static const char *const styles[] = { "Icon, %", "Icon", "%",
                                                  "% in icon" };
            sniprintf(buf, max_len, "%s",
                      styles[last_state.settings.batteryStyle & 3]);
            return 0;
        }
        case D_THEME: {
            static const char *const thNames[3] = { "Classique", "DM32 Dark", "UV-K1 F4HWN" };
            uint8_t th = last_state.settings.uiTheme;
            sniprintf(buf, max_len, "%s", thNames[(th < 3) ? th : 0]);
            return 0;
        }
    }
    sniprintf(buf, max_len, "%d", value);
    return 0;
}

#ifdef CONFIG_GPS
int _ui_getSettingsGPSEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_gps_num) return -1;
    sniprintf(buf, max_len, "%s", settings_gps_items[index]);
    return 0;
}

int _ui_getSettingsGPSValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_gps_num) return -1;
    switch(index)
    {
        case G_ENABLED:
            sniprintf(buf, max_len, "%s", (last_state.settings.gps_enabled) ?
                                                      currentLanguage->on  :
                                                      currentLanguage->off);
            break;
#ifdef CONFIG_RTC
        case G_SET_TIME:
            sniprintf(buf, max_len, "%s", (last_state.settings.gpsSetTime) ?
                                               currentLanguage->on :
                                               currentLanguage->off);
            break;
        case G_TIMEZONE:
        {
            int8_t tz_hr = (last_state.settings.utc_timezone / 2);
            int8_t tz_mn = (last_state.settings.utc_timezone % 2) * 5;
            char   sign  = ' ';

            if(last_state.settings.utc_timezone > 0)
            {
                sign = '+';
            }
            else if(last_state.settings.utc_timezone < 0)
            {
                sign   = '-';
                tz_hr *= (-1);
                tz_mn *= (-1);
            }

            sniprintf(buf, max_len, "%c%d.%d", sign, tz_hr, tz_mn);
        }
            break;
#endif
    }
    return 0;
}
#endif

int _ui_getRadioEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= _ui_radioRows(last_state.ui_screen)) return -1;
    sniprintf(buf, max_len, "%s",
              settings_radio_items[_ui_radioItemAt(last_state.ui_screen,
                                                   index)]);
    return 0;
}

int _ui_getRadioValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= _ui_radioRows(last_state.ui_screen))
        return -1;
    index = _ui_radioItemAt(last_state.ui_screen, index);

    switch(index)
    {
        case R_POWER: {
            uint32_t p = last_state.channel.power;
            if (p % 1000 == 0)
                sniprintf(buf, max_len, "%lu W", (unsigned long)(p / 1000));
            else
                sniprintf(buf, max_len, "%lu.%lu W", (unsigned long)(p / 1000),
                          (unsigned long)(p % 1000 / 100));
            return 0;
        }
        case R_TX_TIMEOUT: {
            static const char *const toNames[4] = { "180 s", "60 s", "120 s", "Off" };
            sniprintf(buf, max_len, "%s",
                      toNames[last_state.settings.txTimeout & 3]);
            return 0;
        }
        case R_FM_BCL: {
            static const char *const bclNames[3] = { "Off", "Carrier", "Diff tone" };
            uint8_t b = last_state.settings.fmBcl;
            sniprintf(buf, max_len, "%s", bclNames[(b < 3) ? b : 0]);
            return 0;
        }
        case R_AUDIO_EQ: {
            static const char *const eqNames[4] = {
                "Neutre", "Voix claire", "Doux", "Grave"
            };
            sniprintf(buf, max_len, "%s", eqNames[audioEq_getMode() & 3]);
            return 0;
        }
#ifdef CONFIG_ROGER_BEEP
        case R_TALK_PERMIT:
            sniprintf(buf, max_len, "%s",
                      talkPermit_name(last_state.settings.talkPermit));
            return 0;
        case R_ROGER_BEEP:
            sniprintf(buf, max_len, "%s",
                      rogerBeep_name(last_state.settings.rogerBeep));
            return 0;
#endif
#ifdef CONFIG_VOX
        case R_VOX:
            if (last_state.settings.voxLevel == 0)
                sniprintf(buf, max_len, "%s", currentLanguage->off);
            else
                sniprintf(buf, max_len, "%u", last_state.settings.voxLevel);
            return 0;
        case R_VOX_DELAY: {
            uint32_t ms = vox_hangMs(last_state.settings.voxDelay);
            if (ms % 1000 == 0)
                sniprintf(buf, max_len, "%lu s", (unsigned long)(ms / 1000));
            else
                sniprintf(buf, max_len, "%lu.%lu s", (unsigned long)(ms / 1000),
                          (unsigned long)(ms % 1000 / 100));
            return 0;
        }
#endif
#ifdef CONFIG_SCAN
        case R_SCAN_MODES:
            sniprintf(buf, max_len, "%s", last_state.settings.scanAllModes ?
                                          "All modes" : "This mode");
            return 0;
        case R_SCAN_RESUME: {
            static const char *names[] = { "Carrier", "Time", "Stop" };
            uint8_t r = last_state.settings.scanResume;
            sniprintf(buf, max_len, "%s",
                      names[(r < SCAN_RESUME_NUM) ? r : 0]);
            return 0;
        }
        case R_SCAN_HOLD: {
            static const char *const hNames[4] = { "2 s", "1 s", "3 s", "5 s" };
            uint8_t h = last_state.settings.scanHold;
            sniprintf(buf, max_len, "%s", hNames[(h < 4) ? h : 0]);
            return 0;
        }
        case R_CLEAR_SKIP:
            sniprintf(buf, max_len, "Effacer (%u)",
                      (unsigned)zones_permSkipCount());
            return 0;
#endif
        case R_ZONE: {
            uint8_t z = last_state.settings.activeZone;
            if (z == 0) {
                sniprintf(buf, max_len, "Toutes");
                return 0;
            }
            uint8_t cz = zones_count();
            if (z <= cz) {
                const char *zn = zones_getName((uint8_t)(z - 1U));
                sniprintf(buf, max_len, "%s", zn ? zn : "Toutes");
                return 0;
            }
#ifdef CONFIG_CHLIST
            uint8_t clIdx = (uint8_t)(z - 1U - cz);
            if (clIdx < chlist_zoneCount()) {
                const char *zn = chlist_zoneName(clIdx);
                sniprintf(buf, max_len, "%s", zn ? zn : "Toutes");
                return 0;
            }
#endif
            sniprintf(buf, max_len, "Toutes");
            return 0;
        }
        case R_SMETER:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.smeterStyle ? "Aiguille" : "Bargraphe");
            return 0;
        case R_NOISE_GATE:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.rxNoiseGate ? "On" : "Off");
            return 0;
        case R_DIG_RX_BOOST: {
            static const char *const bNames[3] = { "0 dB", "+3 dB", "+6 dB" };
            uint8_t b = last_state.settings.digRxBoost;
            sniprintf(buf, max_len, "%s", bNames[(b < 3) ? b : 0]);
            return 0;
        }
        case R_DIG_MIC_GAIN: {
            static const char *const mNames[4] = { "Auto", "4x", "8x", "16x" };
            sniprintf(buf, max_len, "%s",
                      mNames[last_state.settings.digMicGain & 3]);
            return 0;
        }
        case R_DIG_TX_DEV: {
            int8_t tr = last_state.settings.digTxDevTrim;
            if (tr == 0)
                sniprintf(buf, max_len, "0%% (Def)");
            else
                sniprintf(buf, max_len, "%+d%%", (int)tr);
            return 0;
        }
        case R_STARTUP_SND:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.startupSoundOff ? currentLanguage->off
                                                          : currentLanguage->on);
            return 0;
        case R_KEY_BEEP:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.keyBeep ? currentLanguage->on
                                                  : currentLanguage->off);
            return 0;
#if defined(CONFIG_TORCH) || defined(CONFIG_REPLAY)
        case R_P1_SHORT:
            sniprintf(buf, max_len, "%s",
                      _ui_progKeyName(last_state.settings.keyP1Short));
            return 0;
        case R_P1_LONG:
            sniprintf(buf, max_len, "%s",
                      _ui_progKeyName(last_state.settings.keyP1Long));
            return 0;
        case R_P2_SHORT:
            sniprintf(buf, max_len, "%s",
                      _ui_progKeyName(last_state.settings.keyP2Short));
            return 0;
        case R_P2_LONG:
            sniprintf(buf, max_len, "%s",
                      _ui_progKeyName(last_state.settings.keyP2Long));
            return 0;
#endif
        default:
            break;
    }

    // Only returning the sign
    if(index == R_DIRECTION)
    {
        buf[0] = (last_state.channel.tx_frequency >= last_state.channel.rx_frequency) ? '+' : '-';
        buf[1] = '\0';

        return 0;
    }

    // Return an x.y string
    uint32_t value  = 0;
    switch(index)
    {
        case R_OFFSET:
        {
            uint32_t txFreq = last_state.channel.tx_frequency;
            uint32_t rxFreq = last_state.channel.rx_frequency;

            // Yes, we're basically reinventing the abs() here. The problem is
            // that abs() works on signed integers and using it would mean
            // casting values back and forth between signed and unsigned.
            if(txFreq > rxFreq)
                value = txFreq - rxFreq;
            else
                value = rxFreq - txFreq;
        }
            break;

        case R_STEP:
            value = freq_steps[last_state.step_index];
            break;
    }

    uint32_t div    = 1;
    char     prefix = ' ';

    if(value >= 1000000)
    {
        prefix = 'M';
        div    = 1000000;
    }
    else if(value >= 1000)
    {
        prefix = 'k';
        div    = 1000;
    }

    char str[16];
    if(div == 1000000)
        sniprintf(str, sizeof(str), "%u.%06u", (unsigned int)(value / div),
                                               (unsigned int)(value % div));
    else if(div == 1000)
        sniprintf(str, sizeof(str), "%u.%03u", (unsigned int)(value / div),
                                               (unsigned int)(value % div));
    else
        sniprintf(str, sizeof(str), "%u", (unsigned int)value);
    stripTrailingZeroes(str);
    sniprintf(buf, max_len, "%s%cHz", str, prefix);

    return 0;
}

#ifdef CONFIG_M17
int _ui_getM17EntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_m17_num) return -1;
    sniprintf(buf, max_len, "%s", settings_m17_items[index]);
    return 0;
}

int _ui_getM17ValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_m17_num)
        return -1;

    switch(index)
    {
        case M17_CALLSIGN:
            sniprintf(buf, max_len, "%s", last_state.settings.callsign);
            break;

        case M17_METATEXT:
            // limit display to 8 characters
            if (strlen(last_state.settings.M17_meta_text) > 7)
            {
                char tmp[8];
                memcpy(tmp, last_state.settings.M17_meta_text, 7);
                tmp[7] = 0;
                // append asterisk to indicate more characters than displayed
                sniprintf(buf, max_len, "%s*", tmp);
            }
            else
                sniprintf(buf, max_len, "%s", last_state.settings.M17_meta_text);
        break;

        case M17_CAN:
            sniprintf(buf, max_len, "%d", last_state.settings.m17_can);
            break;
        case M17_CAN_RX:
            sniprintf(buf, max_len, "%s", (last_state.settings.m17_can_rx) ?
                                                           currentLanguage->on :
                                                           currentLanguage->off);
            break;
#ifdef CONFIG_TETRA_CALLREC
        case M17_SAVE_CALLS:
            sniprintf(buf, max_len, "%s",
                      (last_state.settings.saveModes & (1u << OPMODE_M17)) ?
                          currentLanguage->on : currentLanguage->off);
            break;
#endif
    }

    return 0;
}
#endif

void _ui_toneName(char *buf, size_t len, uint8_t index, bool dcs, bool inv)
{
#ifdef CONFIG_DCS
    if (dcs) {
        sniprintf(buf, len, "D%03o%c", dcs_code[index % DCS_CODE_NUM],
                  inv ? 'I' : 'N');
        return;
    }
#else
    (void)dcs;
    (void)inv;
#endif
    uint16_t tone = ctcss_tone[index % CTCSS_FREQ_NUM];
    sniprintf(buf, len, "%d.%d", tone / 10, tone % 10);
}

void _ui_stepTone(uint8_t *index, bool *dcs, bool *inv, int step)
{
#ifdef CONFIG_DCS
    const int count = CTCSS_FREQ_NUM + 2 * DCS_CODE_NUM;
    int pos = !*dcs  ? (*index % CTCSS_FREQ_NUM)
            : !*inv ? CTCSS_FREQ_NUM + (*index % DCS_CODE_NUM)
                    : CTCSS_FREQ_NUM + DCS_CODE_NUM + (*index % DCS_CODE_NUM);
#else
    const int count = CTCSS_FREQ_NUM;
    int pos = *index % CTCSS_FREQ_NUM;
#endif
    pos = (pos + count + step) % count;
    *dcs = pos >= CTCSS_FREQ_NUM;
    *inv = pos >= CTCSS_FREQ_NUM + DCS_CODE_NUM;
    *index = (uint8_t)(!*dcs ? pos
                       : (pos - CTCSS_FREQ_NUM) % DCS_CODE_NUM);
}

/*
 * Tone picker (Settings > FM > TX tone or RX tone): first the kind, Off,
 * CTCSS, then with CONFIG_DCS DCS normal and inverted, then a list of the
 * kind's tones or codes. Every choice has a position: Off first, the CTCSS
 * tones, the DCS codes normal, then inverted.
 */

/* First position of each kind */
#define TP_CTCSS 1
#define TP_DCS (TP_CTCSS + CTCSS_FREQ_NUM)
#define TP_DCS_INV (TP_DCS + DCS_CODE_NUM)

uint16_t _ui_tonePickCount(void)
{
#ifdef CONFIG_DCS
    return TP_DCS_INV + DCS_CODE_NUM;
#else
    return TP_DCS;
#endif
}

uint8_t _ui_tonePickKinds(void)
{
#ifdef CONFIG_DCS
    return TP_KIND_DCS_INV + 1;
#else
    return TP_KIND_CTCSS + 1;
#endif
}

uint16_t _ui_tonePickStart(uint8_t kind)
{
    switch (kind) {
        case TP_KIND_CTCSS:
            return TP_CTCSS;
        case TP_KIND_DCS:
            return TP_DCS;
        case TP_KIND_DCS_INV:
            return TP_DCS_INV;
        default:
            return 0;
    }
}

uint16_t _ui_tonePickEnd(uint8_t kind)
{
    if (kind + 1 >= _ui_tonePickKinds())
        return _ui_tonePickCount();
    return _ui_tonePickStart(kind + 1);
}

uint8_t _ui_tonePickKind(uint16_t pos)
{
    if (pos >= TP_DCS_INV)
        return TP_KIND_DCS_INV;
    if (pos >= TP_DCS)
        return TP_KIND_DCS;
    if (pos >= TP_CTCSS)
        return TP_KIND_CTCSS;
    return TP_KIND_OFF;
}

uint16_t _ui_tonePickPos(bool enabled, uint8_t index, bool dcs, bool inv)
{
    if (!enabled)
        return 0;
#ifdef CONFIG_DCS
    if (dcs)
        return (inv ? TP_DCS_INV : TP_DCS) + index % DCS_CODE_NUM;
#else
    (void)dcs;
    (void)inv;
#endif
    return TP_CTCSS + index % CTCSS_FREQ_NUM;
}

void _ui_tonePickGet(uint16_t pos, bool *enabled, uint8_t *index, bool *dcs,
                     bool *inv)
{
    *enabled = pos != 0;
    *dcs = pos >= TP_DCS;
    *inv = pos >= TP_DCS_INV;
    if (pos == 0)
        *index = 0;
    else if (!*dcs)
        *index = (uint8_t)(pos - TP_CTCSS);
    else
        *index = (uint8_t)((pos - TP_DCS) % DCS_CODE_NUM);
}

int _ui_tonePickFind(uint8_t kind, const char *digits)
{
    size_t n = strlen(digits);
    char text[8];

    if ((n == 0) || (kind == TP_KIND_OFF))
        return -1;

    for (uint16_t p = _ui_tonePickStart(kind); p < _ui_tonePickEnd(kind);
         p++) {
        if (p < TP_DCS)
            sniprintf(text, sizeof(text), "%u",
                      ctcss_tone[p - TP_CTCSS] / 10);
#ifdef CONFIG_DCS
        else
            sniprintf(text, sizeof(text), "%03o",
                      dcs_code[(p - TP_DCS) % DCS_CODE_NUM]);
#endif
        if (strncmp(text, digits, n) == 0)
            return p;
    }
    return -1;
}

/** The name of a choice: Off, 88.5 Hz, D023 N */
static void _ui_tonePickName(uint16_t pos, char *name, size_t nlen)
{
    bool enabled, dcs, inv;
    uint8_t index;

    _ui_tonePickGet(pos, &enabled, &index, &dcs, &inv);
    if (!enabled) {
        sniprintf(name, nlen, "%s", currentLanguage->off);
        return;
    }
#ifdef CONFIG_DCS
    if (dcs) {
        sniprintf(name, nlen, "D%03o %c", dcs_code[index], inv ? 'I' : 'N');
        return;
    }
#endif
    uint16_t tone = ctcss_tone[index];
    sniprintf(name, nlen, "%u.%u Hz", tone / 10, tone % 10);
}

static const char *_ui_tonePickKindName(uint8_t kind)
{
    static const char *const names[] = { "Off", "CTCSS", "DCS", "DCS inv" };
    return names[kind % 4];
}

/** One row of the picker, selected or not, text on the right */
static void _ui_tonePickRow(point_t *pos, bool selected, const char *name,
                            const char *right, color_t side)
{
    color_t text = color_white;

    if (selected) {
        point_t r = { 0, (uint16_t)(pos->y - layout.menu_h + 3) };
        gfx_drawRect(r, CONFIG_SCREEN_WIDTH, layout.menu_h, color_white,
                     true);
        text = color_black;
        side = color_black;
    }
    gfx_print(*pos, layout.menu_font, TEXT_ALIGN_LEFT, text, "%s", name);
    point_t at = { pos->x, (uint16_t)(pos->y - 1) };
    gfx_print(at, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT, side, "%s", right);
    pos->y += layout.menu_h;
}

void _ui_drawTonePick(ui_state_t *ui_state)
{
    static const color_t muted = { 150, 150, 150, 255 };
    const channel_t *ch = &last_state.channel;
    bool tx = ui_state->tone_pick_tx;
    uint16_t inUse = tx ? _ui_tonePickPos(ch->fm.txToneEn, ch->fm.txTone,
                                          ch->txDcs, ch->txDcsInv)
                        : _ui_tonePickPos(ch->fm.rxToneEn, ch->fm.rxTone,
                                          ch->rxDcs, ch->rxDcsInv);
    uint8_t kind = ui_state->tone_pick_kind;
    point_t pos = layout.line1_pos;
    char name[16];
    char right[16];

    gfx_clearScreen();

    if (!ui_state->tone_pick_list) {
        // The kinds, the one in use showing its tone
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white,
                  ui_state->tone_pick_both ? "TSQ (TX+RX)"
                                           : (tx ? "TX tone" : "RX tone"));
        for (uint8_t k = 0; k < _ui_tonePickKinds(); k++) {
            uint16_t n = _ui_tonePickEnd(k) - _ui_tonePickStart(k);
            color_t side = muted;

            if (_ui_tonePickKind(inUse) == k) {
                if (k == TP_KIND_OFF)
                    sniprintf(right, sizeof(right), "in use");
                else
                    _ui_tonePickName(inUse, right, sizeof(right));
                side = yellow_fab413;
            } else if (k == TP_KIND_OFF) {
                right[0] = '\0';
            } else {
                sniprintf(right, sizeof(right), "%u %s", n,
                          (k == TP_KIND_CTCSS) ? "tones" : "codes");
            }
            _ui_tonePickRow(&pos, k == kind, _ui_tonePickKindName(k), right,
                            side);
        }
        return;
    }

    // The tones or codes of one kind
    uint16_t start = _ui_tonePickStart(kind);
    uint16_t count = _ui_tonePickEnd(kind) - start;
    uint16_t sel = ui_state->tone_pick_pos - start;
    uint16_t rows = (CONFIG_SCREEN_HEIGHT - 1 - pos.y) / layout.menu_h + 1;

    if (ui_state->tone_pick_digits[0] != '\0')
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  yellow_fab413, "Go to %s_", ui_state->tone_pick_digits);
    else
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "%s %s",
                  ui_state->tone_pick_both ? "TSQ" : (tx ? "TX" : "RX"),
                  _ui_tonePickKindName(kind));
    if (!ui_state->tone_pick_both) {
        point_t hp = { layout.horizontal_pad, (uint16_t)(layout.top_pos.y - 1) };
        gfx_print(hp, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT, muted, "#:both");
    }

    // The selection in the middle, where it can be
    uint16_t first = (sel > rows / 2) ? sel - rows / 2 : 0;
    if (first + rows > count)
        first = (count > rows) ? count - rows : 0;

    for (uint16_t i = first; i < count && pos.y < CONFIG_SCREEN_HEIGHT;
         i++) {
        uint16_t p = start + i;
        _ui_tonePickName(p, name, sizeof(name));
        _ui_tonePickRow(&pos, i == sel, name, (p == inUse) ? "in use" : "",
                        yellow_fab413);
    }
}

#ifdef CONFIG_SELFTEST
/*
 * Self test (Menu > Self test): parts, live figures, keys and registers,
 * one page each.
 */

static const color_t stMuted = { 150, 150, 150, 255 };
static const color_t stPass = { 60, 230, 90, 255 };
static const color_t stFail = { 240, 60, 50, 255 };
static const color_t stLast = { 255, 191, 0, 255 };

/* PTT is not a key of the keyboard: its own bit among the keys seen */
#define SELFTEST_PTT (1UL << 31)

static const struct {
    uint32_t key;
    const char *name;
} stKeys[] = {
    { KEY_ENTER, "Grn" },   { KEY_UP, "Up" },      { KEY_DOWN, "Dn" },
    { KEY_ESC, "Red" },   { KEY_1, "1" },        { KEY_2, "2" },
    { KEY_3, "3" },        { KEY_4, "4" },        { KEY_5, "5" },
    { KEY_6, "6" },        { KEY_7, "7" },        { KEY_8, "8" },
    { KEY_9, "9" },        { KEY_STAR, "*" },     { KEY_0, "0" },
    { KEY_HASH, "#" },     { SELFTEST_PTT, "PTT" }, { KEY_MONI, "Side" },
    { KEY_F1, "P1" },      { KEY_F2, "P2" },
};

/* Keys per row of the keys page: the arrows, the keypad, the side */
static const uint8_t stKeyRows[] = { 4, 3, 3, 3, 3, 4 };

static const char *const stPageNames[] = { "Parts", "Live", "Keys",
                                           "Registers" };

/** A line of the self test: a name on the left, a value on the right */
static void _ui_selfTestLine(point_t pos, const char *name, color_t vc,
                             const char *value)
{
    gfx_print(pos, layout.menu_font, TEXT_ALIGN_LEFT, color_white, "%s",
              name);
    /* Too wide for the row beside the name: the value smaller */
    fontSize_t vf = layout.menu_font;
    if (gfx_getTextWidth(vf, name) + gfx_getTextWidth(vf, value) + 6
        > CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad)
        vf = FONT_SIZE_6PT;
    gfx_print(pos, vf, TEXT_ALIGN_RIGHT, vc, "%s", value);
}

/** Lines that fit below the title */
static uint16_t _ui_selfTestRows(uint16_t rowH)
{
    return (CONFIG_SCREEN_HEIGHT - layout.line1_pos.y + rowH - 9) / rowH;
}

static void _ui_drawSelfTestParts(ui_state_t *ui_state, point_t pos)
{
    uint16_t rows = _ui_selfTestRows(layout.menu_h);
    uint8_t count = ui_state->selftest_count;

    if (count == 0) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  stMuted, "No checks here");
        return;
    }
    if (ui_state->selftest_scroll + rows > count)
        ui_state->selftest_scroll = (count > rows) ? count - rows : 0;

    for (uint16_t i = ui_state->selftest_scroll; i < count && rows > 0;
         i++, rows--) {
        const struct selftestItem *it = &ui_state->selftest_items[i];
        color_t c = (it->result == SELFTEST_PASS)   ? stPass
                  : (it->result == SELFTEST_FAIL) ? stFail
                                                  : color_white;
        _ui_selfTestLine(pos, it->name, c, it->value);
        pos.y += layout.menu_h;
    }
}

static void _ui_drawSelfTestLive(ui_state_t *ui_state, point_t pos)
{
    char v[24];
    uint32_t s = (uint32_t)(getTick() / 1000);
    uint16_t mv = last_state.v_bat;

    (void)ui_state;

    snprintf(v, sizeof(v), "%ld dBm", (long)last_state.rssi);
    _ui_selfTestLine(pos, "Signal", color_white, v);
    pos.y += layout.menu_h;

    snprintf(v, sizeof(v), "%u.%02u V %u%%", mv / 1000, mv % 1000 / 10,
             last_state.charge);
    _ui_selfTestLine(pos, "Battery", color_white, v);
    pos.y += layout.menu_h;

    snprintf(v, sizeof(v), "%u", platform_getMicLevel());
    _ui_selfTestLine(pos, "Mic level", color_white, v);
    pos.y += layout.menu_h;

    bool ptt = platform_getPttStatus();
    _ui_selfTestLine(pos, "PTT", ptt ? stLast : color_white,
                     ptt ? "pressed" : "up");
    pos.y += layout.menu_h;

    snprintf(v, sizeof(v), "%lu:%02lu:%02lu", (unsigned long)(s / 3600),
             (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
    _ui_selfTestLine(pos, "Uptime", color_white, v);
}

static void _ui_drawSelfTestKeys(ui_state_t *ui_state, point_t pos)
{
    const uint16_t rowH = 14;
    const uint16_t pad = layout.horizontal_pad;
    const uint16_t width = CONFIG_SCREEN_WIDTH - 2 * pad;
    uint32_t seen = ui_state->selftest_keys_seen;
    uint32_t last = ui_state->selftest_keys_last;
    unsigned k = 0;
    char lastText[32] = "";

    if (platform_getPttStatus()) {
        seen |= SELFTEST_PTT;
        last = SELFTEST_PTT;
        ui_state->selftest_keys_seen = seen;
    }

    pos.y -= layout.menu_h - 3;
    for (unsigned r = 0; r < sizeof(stKeyRows); r++) {
        uint16_t n = stKeyRows[r];
        uint16_t w = width / n;
        for (unsigned c = 0; c < n; c++, k++) {
            uint32_t key = stKeys[k].key;
            bool on = (seen & key) != 0;
            bool now = (last & key) != 0;
            point_t box = { (uint16_t)(pad + c * w), pos.y };
            color_t fill = now ? stLast : stPass;

            if (on)
                gfx_drawRect(box, w - 2, rowH - 2, fill, true);
            else
                gfx_drawRect(box, w - 2, rowH - 2, stMuted, false);
            point_t t = { box.x, (uint16_t)(box.y + rowH - 4) };
            // Centred in the box: print centred on a box-wide line
            uint16_t tw = (uint16_t)(strlen(stKeys[k].name) * 5);
            t.x = (uint16_t)(box.x + ((w - 2 > tw) ? (w - 2 - tw) / 2 : 0));
            gfx_print(t, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                      on ? color_black : color_white, "%s", stKeys[k].name);
            if (now && lastText[0] == '\0')
                snprintf(lastText, sizeof(lastText), "%s%s",
                         stKeys[k].name,
                         ui_state->selftest_keys_long ? " long" : "");
        }
        pos.y += rowH;
    }

    point_t foot = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 2) };
    if (lastText[0] != '\0')
        gfx_print(foot, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, stLast,
                  "Last: %s", lastText);
    else if (last != 0)
        gfx_print(foot, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, stLast,
                  "Last: 0x%08lx", (unsigned long)last);
    else
        gfx_print(foot, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, stMuted,
                  "Press each key. Red twice to leave");
}

static void _ui_drawSelfTestRegs(ui_state_t *ui_state, point_t pos)
{
    const uint16_t rowH = 9;
    const uint16_t pad = layout.horizontal_pad;
    uint16_t rows = _ui_selfTestRows(rowH);
    uint16_t total = 0;
    uint8_t addr;
    uint16_t value;

    while (selftest_reg(total, &addr, NULL))
        total++;
    if (total == 0) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  stMuted, "No registers");
        return;
    }

    // Two registers a line
    uint16_t lines = (total + 1) / 2;
    if (ui_state->selftest_scroll + rows > lines)
        ui_state->selftest_scroll = (lines > rows) ? lines - rows : 0;

    pos.y -= layout.menu_h - rowH;
    for (uint16_t l = ui_state->selftest_scroll; l < lines && rows > 0;
         l++, rows--) {
        for (uint16_t c = 0; c < 2; c++) {
            uint16_t n = l * 2 + c;
            if (!selftest_reg(n, &addr, &value))
                break;
            point_t at = { (uint16_t)(pad + c * CONFIG_SCREEN_WIDTH / 2),
                           pos.y };
            gfx_print(at, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, stMuted, "%02X",
                      addr);
            at.x += 18;
            gfx_print(at, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, color_white,
                      "%04X", value);
        }
        pos.y += rowH;
    }
}

void _ui_drawSelfTest(ui_state_t *ui_state)
{
    uint8_t page = ui_state->selftest_page % SELFTEST_PAGES;
    point_t pos = { layout.horizontal_pad, layout.line1_pos.y };

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "%s %u/%u", stPageNames[page], page + 1, SELFTEST_PAGES);

    switch (page) {
        case SELFTEST_PAGE_PARTS:
            _ui_drawSelfTestParts(ui_state, pos);
            break;
        case SELFTEST_PAGE_LIVE:
            _ui_drawSelfTestLive(ui_state, pos);
            break;
        case SELFTEST_PAGE_KEYS:
            _ui_drawSelfTestKeys(ui_state, pos);
            break;
        default:
            _ui_drawSelfTestRegs(ui_state, pos);
            break;
    }
}
#endif

int _ui_getFMEntryName(char* buf, uint8_t max_len, uint8_t index)
{
    if (index >= settings_fm_num)
        return -1;

    sniprintf(buf, max_len, "%s", settings_fm_items[index]);
    return 0;
}

int _ui_getFMValueName(char* buf, uint8_t max_len, uint8_t index)
{
    if (index >= settings_fm_num)
        return -1;

    const channel_t *ch = &last_state.channel;

    switch (index) {
        case FM_SQUELCH: {
            uint8_t level = last_state.settings.sqlLevel;
            if (level == 0)
                sniprintf(buf, max_len, "%s", currentLanguage->off);
            else
                sniprintf(buf, max_len, "%ld dBm", (long)sql_levelToDbm(level));
            break;
        }

        case FM_WIDTH:
            sniprintf(buf, max_len, "%s",
                      (ch->bandwidth == BW_25)   ? "25 kHz" :
                      (ch->bandwidth == BW_6_25) ? "6.25 kHz" : "12.5 kHz");
            break;

        case FM_TSQ:
            if (ch->fm.txToneEn && ch->fm.rxToneEn
                && (ch->fm.txTone == ch->fm.rxTone)
                && (ch->txDcs == ch->rxDcs)
                && (!ch->txDcs || (ch->txDcsInv == ch->rxDcsInv)))
                _ui_toneName(buf, max_len, ch->fm.txTone, ch->txDcs,
                             ch->txDcsInv);
            else if (!ch->fm.txToneEn && !ch->fm.rxToneEn)
                sniprintf(buf, max_len, "%s", currentLanguage->off);
            else
                sniprintf(buf, max_len, "Split");
            break;

        case FM_RF_ATTEN: {
            static const char *const attNames[6] = {
                "Off", "-6dB", "-12dB", "-24dB", "LNA Off", "LNA-12dB"
            };
            sniprintf(buf, max_len, "%s", attNames[radio_fmRfAttenGet() % 6u]);
            break;
        }
#ifdef CONFIG_DTMF
        case FM_TX_HASH:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.txHash1750 ? "1750 Hz" : "DTMF #");
            break;
#endif
#ifdef CONFIG_TETRA_CALLREC
        case FM_SAVE_CALLS:
            sniprintf(buf, max_len, "%s",
                      (last_state.settings.saveModes & (1u << OPMODE_FM)) ?
                          currentLanguage->on : currentLanguage->off);
            break;
#endif

        case FM_TX_TONE:
        case FM_RX_TONE: {
            if (index == FM_TX_TONE && !ch->fm.txToneEn)
                sniprintf(buf, max_len, "%s", currentLanguage->off);
            else if (index == FM_RX_TONE && !ch->fm.rxToneEn)
                sniprintf(buf, max_len, "%s", currentLanguage->off);
            else if (index == FM_TX_TONE)
                _ui_toneName(buf, max_len, ch->fm.txTone, ch->txDcs,
                             ch->txDcsInv);
            else
                _ui_toneName(buf, max_len, ch->fm.rxTone, ch->rxDcs,
                             ch->rxDcsInv);
            break;
        }
    }

    return 0;
}

int _ui_getAccessibilityEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_accessibility_num) return -1;
    sniprintf(buf, max_len, "%s", settings_accessibility_items[index]);
    return 0;
}

int _ui_getAccessibilityValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_accessibility_num) return -1;
    uint8_t value = 0;
    switch(index)
    {
        case A_LEVEL:
        {
            value = last_state.settings.vpLevel;
            switch (value)
            {
                case vpNone:
                    sniprintf(buf, max_len, "%s", currentLanguage->off);
                    break;
                case vpBeep:
                    sniprintf(buf, max_len, "%s", currentLanguage->beep);
                    break;
                default:
                                    sniprintf(buf, max_len, "%d", (value-vpBeep));
                    break;
            }
            break;
        }
        case A_PHONETIC:
            sniprintf(buf, max_len, "%s", last_state.settings.vpPhoneticSpell ? currentLanguage->on : currentLanguage->off);
            break;
        case A_MACRO_LATCH:
            sniprintf(buf, max_len, "%s", last_state.settings.macroMenuLatch ? currentLanguage->on : currentLanguage->off);
            break;
    }
    return 0;
}

#ifdef CONFIG_TETRA
int _ui_getTetraEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_tetra_num) return -1;
    sniprintf(buf, max_len, "%s", settings_tetra_items[index]);
    return 0;
}

int _ui_getTetraValueName(char *buf, uint8_t max_len, uint8_t index)
{
    bool on;

    if(index >= settings_tetra_num) return -1;
    switch(index)
    {
        case T_FOLLOW:
            on = !last_state.settings.tetraFollowOff;
            break;
        case T_JOIN:
            on = !last_state.settings.tetraJoinOff;
            break;
        case T_ROAM:
            on = !last_state.settings.tetraRoamOff;
            break;
        case T_ALARM_BEEP:
            on = !last_state.settings.tetraAlarmOff;
            break;
        case T_LAST_CALL:
            on = !last_state.settings.tetraLastCallOff;
            break;
#ifdef CONFIG_TETRA_CALLREC
        case T_SAVE_CALLS: {
            static const char *modes[CALLREC_MODES] = { NULL, "All", "Marked",
                                                        "Filter" };
            uint8_t m = last_state.settings.tetraSaveCalls;
            if (m == 0 || m >= CALLREC_MODES)
                sniprintf(buf, max_len, "%s", currentLanguage->off);
            else
                sniprintf(buf, max_len, "%s", modes[m]);
            return 0;
        }
#endif
#ifdef CONFIG_TETRA_AFC
        case T_AFC:
            on = !last_state.settings.tetraAfcOff;
            break;
#endif
        case T_CLEAR_IGNORED:
            sniprintf(buf, max_len, "(%u)", (unsigned)tetraIds_ignoredCount());
            return 0;
        case T_DMO_ONLY:
            on = (last_state.settings.tetraDmoOnly != 0u);
            break;
        default:
            on = !last_state.settings.tetraFilterReset;
            break;
    }
    sniprintf(buf, max_len, "%s", on ? currentLanguage->on : currentLanguage->off);
    return 0;
}
#endif

#ifdef CONFIG_DMR_RX
int _ui_getDmrEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_dmr_num) return -1;
    sniprintf(buf, max_len, "%s", settings_dmr_items[index]);
    return 0;
}

int _ui_getDmrValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_dmr_num) return -1;
    switch(index)
    {
        case DMR_TIMESLOT:
            if(last_state.settings.dmrSlotFilter == 0)
                sniprintf(buf, max_len, "Both");
            else
                sniprintf(buf, max_len, "TS%u",
                          last_state.settings.dmrSlotFilter);
            break;
        case DMR_COLOUR_CODE:
            if(last_state.settings.dmrColourCode == 0)
                sniprintf(buf, max_len, "Any");
            else
                sniprintf(buf, max_len, "%u",
                          last_state.settings.dmrColourCode - 1);
            break;
        case DMR_TG_FILTER:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.dmrTgListedOnly ? "Listed" : "All");
            break;
        case DMR_HIDE_ENC:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.dmrHideEnc ? currentLanguage->on
                                                     : currentLanguage->off);
            break;
#ifdef CONFIG_TETRA_CALLREC
        case DMR_SAVE_CALLS:
            sniprintf(buf, max_len, "%s",
                      (last_state.settings.saveModes & (1u << OPMODE_DMR)) ?
                          currentLanguage->on : currentLanguage->off);
            break;
#endif
#ifdef CONFIG_DMR_TX
        case DMR_TX_CC:
            sniprintf(buf, max_len, "%u",
                      dmrTx_colourCode(last_state.settings.dmrTxCc));
            break;
        case DMR_TX_CC_FOLLOW:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.dmrTxCcFollowRx ? "Follow" : "Fixed");
            break;
        case DMR_TX_TG:
            sniprintf(buf, max_len, "%lu", (unsigned long)
                      dmrTx_talkgroup(last_state.settings.dmrTxTg));
            break;
        case DMR_TX_TYPE:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.dmrTxPrivate ? "Priv" : "Group");
            break;
        case DMR_TX_ID:
            if(last_state.settings.dmrTxId == 0)
                sniprintf(buf, max_len, "Not set");
            else
                sniprintf(buf, max_len, "%lu",
                          (unsigned long)last_state.settings.dmrTxId);
            break;
        case DMR_ADMIT: {
            static const char *const adm[3] = { "Always", "Ch free", "CC free" };
            uint8_t a = last_state.settings.dmrAdmit;
            sniprintf(buf, max_len, "%s", adm[(a < 3) ? a : 0]);
            break;
        }
        case DMR_REPEATER_TX:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.dmrRepeaterTx ? "Split" : "Simplex");
            break;
#endif
        case DMR_BP_KEY:
            if (last_state.settings.dmrBpKey == 0)
                sniprintf(buf, max_len, "Off");
            else
                sniprintf(buf, max_len, "Key %u",
                          (unsigned)last_state.settings.dmrBpKey);
            break;
    }
    return 0;
}
#endif

int _ui_getBackupRestoreEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= backup_restore_num) return -1;
    sniprintf(buf, max_len, "%s", backup_restore_items[index]);
    return 0;
}

int _ui_getInfoEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= info_num) return -1;
    sniprintf(buf, max_len, "%s", info_items[index]);
    return 0;
}

int _ui_getInfoValueName(char *buf, uint8_t max_len, uint8_t index)
{
    enum {
        INFO_VER = 0,
        INFO_VBAT,
        INFO_CHG,
        INFO_RSSI,
        INFO_HEAP,
        INFO_BAND,
        INFO_VHF,
        INFO_UHF,
#ifndef PLATFORM_C62
        INFO_HWVER,
#endif
#ifdef PLATFORM_TTWRPLUS
        INFO_RADIO,
        INFO_RADIO_FW,
#endif
#ifdef TARGET_C62
        INFO_LAST_CRASH,
#endif
    };
    const hwInfo_t* hwinfo = platform_getHwInfo();
    if(index >= info_num) return -1;
    switch(index)
    {
        case INFO_VER: // Git Version, without the "ultra62-" or "super62-" of the tags
        {
            const char *v = GIT_VERSION;
            if(strncmp(v, "ultra62-", 8) == 0)
                v += 8;
            else if(strncmp(v, "super62-", 8) == 0)
                v += 8;
            sniprintf(buf, max_len, "%s", v);
        }
            break;
        case INFO_VBAT: // Battery voltage
        {
            uint16_t volt  = (last_state.v_bat + 50) / 1000;
            uint16_t mvolt = ((last_state.v_bat - volt * 1000) + 50) / 100;
            sniprintf(buf, max_len, "%d.%dV", volt, mvolt);
        }
            break;
        case INFO_CHG: // Battery charge
            sniprintf(buf, max_len, "%d%%", last_state.charge);
            break;
        case INFO_RSSI: // RSSI
            sniprintf(buf, max_len, "%"PRIi32"dBm", last_state.rssi);
            break;
        case INFO_HEAP: // Heap usage
            sniprintf(buf, max_len, "%dB", getHeapSize() - getCurrentFreeHeap());
            break;
        case INFO_BAND: // Band
            sniprintf(buf, max_len, "%s %s", hwinfo->vhf_band ? currentLanguage->VHF : "", hwinfo->uhf_band ? currentLanguage->UHF : "");
            break;
        case INFO_VHF: // VHF
            sniprintf(buf, max_len, "%d - %d", hwinfo->vhf_minFreq, hwinfo->vhf_maxFreq);
            break;
        case INFO_UHF: // UHF
            sniprintf(buf, max_len, "%d - %d", hwinfo->uhf_minFreq, hwinfo->uhf_maxFreq);
            break;
#ifndef PLATFORM_C62
        case INFO_HWVER: // LCD Type
            sniprintf(buf, max_len, "%d", hwinfo->hw_version);
            break;
#endif
#ifdef PLATFORM_TTWRPLUS
        case INFO_RADIO: // Radio model
            strncpy(buf, sa8x8_getModel(), max_len);
            break;
        case INFO_RADIO_FW: // Radio firmware version
        {
            uint8_t major, minor, patch, release;
            const char *fwVer = sa8x8_getFwVersion();

            sscanf(fwVer, "sa8x8-fw/v%hhu.%hhu.%hhu.r%hhu", &major, &minor, &patch, &release);
            sniprintf(buf, max_len,"v%hhu.%hhu.%hhu.r%hhu", major, minor, patch, release);
        }
            break;
#endif
#ifdef TARGET_C62
        case INFO_LAST_CRASH:
            if(!platform_lastCrash(buf, max_len))
                sniprintf(buf, max_len, "None");
            break;
#endif
    }
    return 0;
}

int _ui_getBankName(char *buf, uint8_t max_len, uint8_t index)
{
    int result = 0;
    // First bank "All channels" is not read from flash
    if(index == 0)
    {
        strncpy(buf, currentLanguage->allChannels, max_len);
    }
    else
    {
        bankHdr_t bank;
        result = cps_readBankHeader(&bank, index - 1);
        if(result != -1)
            sniprintf(buf, max_len, "%s", bank.name);
    }
    return result;
}

int _ui_getChannelName(char *buf, uint8_t max_len, uint8_t index)
{
    channel_t channel;
    int result = cps_readChannel(&channel, index);
    if(result != -1)
        sniprintf(buf, max_len, "%s", channel.name);
    return result;
}

/*
 * Menu > Channels, by mode: first the modes that have channels, then the
 * channels of the one picked. Analog is FM.
 */
static const uint8_t channelModes[] = { OPMODE_FM, OPMODE_AM, OPMODE_AUTO,
                                        OPMODE_DMR, OPMODE_M17, OPMODE_TETRA,
#ifdef CONFIG_NXDN_RX
                                        OPMODE_NXDN,
#endif
#ifdef CONFIG_P25
                                        OPMODE_P25,
#endif
#ifdef CONFIG_YSF
                                        OPMODE_YSF,
#endif
#ifdef CONFIG_DSTAR
                                        OPMODE_DSTAR,
#endif
#ifdef CONFIG_POCSAG
                                        OPMODE_POCSAG,
#endif
#ifdef CONFIG_TETRAPOL
                                        OPMODE_TETRAPOL,
#endif
                                      };
static const char *channelModeNames[] = { "Analog", "AM Avia", "AUTO",
                                          "DMR", "M17", "TETRA",
#ifdef CONFIG_NXDN_RX
                                          "NXDN",
#endif
#ifdef CONFIG_P25
                                          "P25",
#endif
#ifdef CONFIG_YSF
                                          "YSF",
#endif
#ifdef CONFIG_DSTAR
                                          "D-STAR",
#endif
#ifdef CONFIG_POCSAG
                                          "POCSAG",
#endif
#ifdef CONFIG_TETRAPOL
                                          "TETRAPOL",
#endif
                                        };
#define CHANNEL_MODES (sizeof(channelModes) / sizeof(channelModes[0]))
/* Channels looked at, at most: the list, then the saved FM channels */
#define CHANNELS_MAX 4096

static int channelModeCounts[CHANNEL_MODES];
static bool channelCacheValid;

void _ui_channelCacheInvalidate(void)
{
    channelCacheValid = false;
}

static void _ui_channelCacheEnsure(void)
{
    if (channelCacheValid)
        return;
    memset(channelModeCounts, 0, sizeof(channelModeCounts));
    channel_t ch;
    for (int i = 0; i < CHANNELS_MAX && cps_readChannel(&ch, i) != -1; i++) {
        for (size_t m = 0; m < CHANNEL_MODES; m++) {
            if (channelModes[m] == ch.mode) {
                channelModeCounts[m]++;
                break;
            }
        }
    }
    channelCacheValid = true;
}

/** @return the number of channels of a mode (single-pass cached) */
static int _ui_channelCountOfMode(uint8_t mode)
{
    _ui_channelCacheEnsure();
    for (size_t m = 0; m < CHANNEL_MODES; m++)
        if (channelModes[m] == mode)
            return channelModeCounts[m];
    return 0;
}

static uint8_t _ui_channelModeCount(void)
{
    _ui_channelCacheEnsure();
    uint8_t n = 0;
    for (size_t m = 0; m < CHANNEL_MODES; m++)
        if (channelModeCounts[m] > 0)
            n++;
    return n;
}

int _ui_channelOfMode(uint8_t mode, uint8_t n)
{
    channel_t ch;
    unsigned seen = 0;
    for (int i = 0; i < CHANNELS_MAX && cps_readChannel(&ch, i) != -1; i++) {
        if (ch.mode != mode)
            continue;
        if (seen++ == n)
            return i;
    }
    return -1;
}

int _ui_channelModeAt(uint8_t n)
{
    unsigned seen = 0;
    for (size_t m = 0; m < CHANNEL_MODES; m++) {
        if (_ui_channelCountOfMode(channelModes[m]) == 0)
            continue;
        if (seen++ == n)
            return channelModes[m];
    }
    return -1;
}

int _ui_channelModeIndex(uint8_t mode)
{
    for (uint8_t n = 0; n < CHANNEL_MODES; n++)
        if (_ui_channelModeAt(n) == (int)mode)
            return n;
    return 0;
}

static const char *_ui_channelModeName(uint8_t mode)
{
    for (size_t m = 0; m < CHANNEL_MODES; m++)
        if (channelModes[m] == mode)
            return channelModeNames[m];
    return "";
}

static int _ui_getChannelModeEntry(char *buf, uint8_t max_len, uint8_t index)
{
    int mode = _ui_channelModeAt(index);
    if (mode < 0)
        return -1;
    sniprintf(buf, max_len, "%s (%d)", _ui_channelModeName((uint8_t)mode),
              _ui_channelCountOfMode((uint8_t)mode));
    return 0;
}

static int _ui_getChannelOfModeName(char *buf, uint8_t max_len, uint8_t index)
{
    int i = _ui_channelOfMode(listedMode, index);
    if (i < 0)
        return -1;
    /* With the number memory mode shows for it: its place in the mode */
    channel_t ch;
    if (cps_readChannel(&ch, i) == -1)
        return -1;
    sniprintf(buf, max_len, "%u  %s", (unsigned)index + 1, ch.name);
    return 0;
}

int _ui_getContactName(char *buf, uint8_t max_len, uint8_t index)
{
#if defined(CONFIG_CHLIST) && defined(CONFIG_DMR_RX)
    /* The DMR contacts of the channel list: name and ID */
    uint32_t id;
    const char *name;
    if (!chlist_dmrContact(index, &id, &name))
        return -1;
    sniprintf(buf, max_len, "%s  %lu", name, (unsigned long)id);
    return 0;
#else
    contact_t contact;
    int result = cps_readContact(&contact, index);
    if(result != -1)
        sniprintf(buf, max_len, "%s", contact.name);
    return result;
#endif
}

void _ui_drawMenuTop(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Menu" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->menu);
    // Print menu entries
    _ui_drawMenuList(ui_state->menu_selected, _ui_getMenuTopEntryName);
}

void _ui_drawMenuBank(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Bank" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->banks);
    // Print bank entries
    _ui_drawMenuList(ui_state->menu_selected, _ui_getBankName);
}

void _ui_drawMenuChannel(ui_state_t* ui_state)
{
    gfx_clearScreen();
    if (ui_state->channel_mode == 0) {
        // The modes that have channels
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, currentLanguage->channels);
        _ui_drawMenuList(ui_state->menu_selected, _ui_getChannelModeEntry);
        return;
    }
    // The channels of the mode picked
    listedMode = ui_state->channel_mode - 1;
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "%s %s", _ui_channelModeName(listedMode),
              currentLanguage->channels);
    _ui_drawMenuList(ui_state->menu_selected, _ui_getChannelOfModeName);
}

void _ui_drawMenuContacts(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Contacts" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->contacts);
    // Print contact entries
    _ui_drawMenuList(ui_state->menu_selected, _ui_getContactName);
}

#ifdef CONFIG_GPS
void _ui_drawMenuGPS()
{
    char *fix_buf, *type_buf;
    gfx_clearScreen();
    // Print "GPS" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->gps);
    point_t fix_pos = {layout.line2_pos.x, CONFIG_SCREEN_HEIGHT * 2 / 5};
    // Print GPS status, if no fix, hide details
    if(!last_state.gpsDetected)
        gfx_print(fix_pos, layout.line3_large_font, TEXT_ALIGN_CENTER,
                  color_white, currentLanguage->noGps);
    else if(!last_state.settings.gps_enabled)
        gfx_print(fix_pos, layout.line3_large_font, TEXT_ALIGN_CENTER,
                  color_white, currentLanguage->gpsOff);
    else if (last_state.gps_data.fix_quality == FIX_QUALITY_NO_FIX)
        gfx_print(fix_pos, layout.line3_large_font, TEXT_ALIGN_CENTER,
                  color_white, currentLanguage->noFix);
    else if (last_state.gps_data.fix_quality == FIX_QUALITY_ESTIMATED)
        gfx_print(fix_pos, layout.line3_large_font, TEXT_ALIGN_CENTER,
                  color_white, currentLanguage->fixLost);
    else
    {
        switch(last_state.gps_data.fix_quality)
        {
            case FIX_QUALITY_GPS:
                fix_buf = "GPS";
                break;
            case FIX_QUALITY_DGPS:
                fix_buf = "DGPS";
                break;
            case FIX_QUALITY_PPS:
                fix_buf = "PPS";
                break;
            case FIX_QUALITY_RTK:
            case FIX_QUALITY_RTK_FLOAT:
                fix_buf = "RTK";
                break;
            default:
                fix_buf = (char*)currentLanguage->error;
                break;
        }

        switch(last_state.gps_data.fix_type)
        {
            case FIX_TYPE_NOT_AVAIL:
                type_buf = "";
                break;
            case FIX_TYPE_2D:
                type_buf = "2D";
                break;
            case FIX_TYPE_3D:
                type_buf = "3D";
                break;
            default:
                type_buf = (char*)currentLanguage->error;
                break;
        }
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_LEFT,
                  color_white, fix_buf);

        // Convert from signed longitude, to unsigned + direction
        int32_t latitude     = abs(last_state.gps_data.latitude);
        uint8_t latitude_int = latitude / 1000000;
        int32_t latitude_dec = latitude % 1000000;
        char *direction_lat  = (last_state.gps_data.latitude < 0) ? "S     " : "N     ";

        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, direction_lat);
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_RIGHT,
                  color_white, "%d.%.6d", latitude_int, latitude_dec);
        gfx_print(layout.line2_pos, layout.top_font, TEXT_ALIGN_LEFT,
                  color_white, type_buf);

        // Convert from signed longitude, to unsigned + direction
        int32_t longitude     = abs(last_state.gps_data.longitude);
        uint8_t longitude_int = longitude / 1000000;
        int32_t longitude_dec = longitude % 1000000;
        char *direction_lon   = (last_state.gps_data.longitude < 0) ? "W     " : "E     ";

        gfx_print(layout.line2_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, direction_lon);
        gfx_print(layout.line2_pos, layout.top_font, TEXT_ALIGN_RIGHT,
                  color_white, "%d.%.6d", longitude_int, longitude_dec);
        gfx_print(layout.bottom_pos, layout.bottom_font, TEXT_ALIGN_CENTER,
                  color_white, "S %dkm/h  A %dm",
                  last_state.gps_data.speed,
                  last_state.gps_data.altitude);
    }
    // Draw compass
    point_t compass_pos = {layout.horizontal_pad * 2, CONFIG_SCREEN_HEIGHT / 2};
    gfx_drawGPScompass(compass_pos,
                       CONFIG_SCREEN_WIDTH / 9 + 2,
                       last_state.gps_data.tmg_true,
                       last_state.gps_data.fix_quality != 0 &&
                       last_state.gps_data.fix_quality != 6);
    // Draw satellites bar graph
    point_t bar_pos = {layout.line3_large_pos.x + CONFIG_SCREEN_WIDTH * 1 / 3, CONFIG_SCREEN_HEIGHT / 2};
    gfx_drawGPSgraph(bar_pos,
                     (CONFIG_SCREEN_WIDTH * 2 / 3) - layout.horizontal_pad,
                     CONFIG_SCREEN_HEIGHT / 3,
                     last_state.gps_data.satellites,
                     last_state.gps_data.active_sats);
}
#endif

void _ui_drawMenuSettings(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Settings" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->settings);
    // Print menu entries
    _ui_drawMenuList(ui_state->menu_selected, _ui_getSettingsEntryName);
}

void _ui_drawMenuBackupRestore(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Backup & Restore" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->backupAndRestore);
    // Print menu entries
    _ui_drawMenuList(ui_state->menu_selected, _ui_getBackupRestoreEntryName);
}

void _ui_drawMenuBackup(ui_state_t* ui_state)
{
    (void) ui_state;

    gfx_clearScreen();
    // Print "Flash Backup" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->flashBackup);
    // Print backup message
    point_t line = layout.line2_pos;
    gfx_print(line, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->connectToRTXTool);
    line.y += 18;
    gfx_print(line, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->toBackupFlashAnd);
    line.y += 18;
    gfx_print(line, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->pressPTTToStart);

   if (!platform_getPttStatus())
        return;

    state.devStatus     = DATATRANSFER;
    state.backup_eflash = true;
}

void _ui_drawMenuRestore(ui_state_t* ui_state)
{
    (void) ui_state;

    gfx_clearScreen();
    // Print "Flash Restore" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->flashRestore);
    // Print backup message
    point_t line = layout.line2_pos;
    gfx_print(line, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->connectToRTXTool);
    line.y += 18;
    gfx_print(line, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->toRestoreFlashAnd);
    line.y += 18;
    gfx_print(line, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->pressPTTToStart);

    if (!platform_getPttStatus())
        return;

    state.devStatus      = DATATRANSFER;
    state.restore_eflash = true;
}

void _ui_drawMenuInfo(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Info" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->info);
    // Print menu entries
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_getInfoEntryName,
                           _ui_getInfoValueName);
}

void _ui_drawMenuAbout(ui_state_t* ui_state)
{
    gfx_clearScreen();

    point_t logo_pos;
    if(CONFIG_SCREEN_HEIGHT >= 100)
    {
        logo_pos.x = 0;
        logo_pos.y = CONFIG_SCREEN_HEIGHT / 5;
#ifdef CONFIG_SPLASH_LOGO
        // The firmware's own logo, as on the start screen
        gfx_print(logo_pos, FONT_SIZE_12PT, TEXT_ALIGN_CENTER, yellow_fab413,
                  CONFIG_SPLASH_LOGO);
#else
        gfx_print(logo_pos, FONT_SIZE_12PT, TEXT_ALIGN_CENTER, yellow_fab413,
                  "O P N\nR T X");
#endif
    }
    else
    {
        logo_pos.x = layout.horizontal_pad;
        logo_pos.y = layout.line3_large_h;
        gfx_print(logo_pos, layout.line3_large_font, TEXT_ALIGN_CENTER,
                  yellow_fab413, currentLanguage->openRTX);
    }

    point_t pos = {CONFIG_SCREEN_WIDTH / 7, CONFIG_SCREEN_HEIGHT - (layout.menu_h * 3) - 5};
    uint8_t entries_in_screen = (CONFIG_SCREEN_HEIGHT - 1 - pos.y) / layout.menu_h + 1;
    uint8_t max_scroll = author_num - entries_in_screen;

    if(ui_state->menu_selected >= max_scroll)
        ui_state->menu_selected = max_scroll;

    for(uint8_t item = 0; item < entries_in_screen; item++)
    {
        uint8_t elem = ui_state->menu_selected + item;
        gfx_print(pos, layout.menu_font, TEXT_ALIGN_LEFT, color_white, authors[elem]);
        pos.y += layout.menu_h;
    }
}

void _ui_drawSettingsDisplay(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Display" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->display);
    // Print display settings entries
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_getDisplayEntryName,
                           _ui_getDisplayValueName);
}

#ifdef CONFIG_GPS
void _ui_drawSettingsGPS(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "GPS Settings" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->gpsSettings);
    // Print display settings entries
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_getSettingsGPSEntryName,
                          _ui_getSettingsGPSValueName);
}
#endif

#ifdef CONFIG_RTC
void _ui_drawSettingsTimeDate()
{
    gfx_clearScreen();
    datetime_t local_time = utcToLocalTime(last_state.time,
                                           last_state.settings.utc_timezone);
    // Print "Time&Date" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->timeAndDate);
    // Print current time and date
    gfx_print(layout.line2_pos, layout.input_font, TEXT_ALIGN_CENTER,
              color_white, "%02d/%02d/%02d",
              local_time.date, local_time.month, local_time.year);
    gfx_print(layout.line3_large_pos, layout.input_font, TEXT_ALIGN_CENTER,
              color_white, "%02d:%02d:%02d",
              local_time.hour, local_time.minute, local_time.second);
}

void _ui_drawSettingsTimeDateSet(ui_state_t* ui_state)
{
    (void) last_state;

    gfx_clearScreen();
    // Print "Time&Date" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->timeAndDate);
    if(ui_state->input_position <= 0)
    {
        strcpy(ui_state->new_date_buf, "__/__/__");
        strcpy(ui_state->new_time_buf, "__:__:00");
    }
    else
    {
        char input_char = ui_state->input_number + '0';
        // Insert date digit
        if(ui_state->input_position <= 6)
        {
            uint8_t pos = ui_state->input_position -1;
            // Skip "/"
            if(ui_state->input_position > 2) pos += 1;
            if(ui_state->input_position > 4) pos += 1;
            ui_state->new_date_buf[pos] = input_char;
        }
        // Insert time digit
        else
        {
            uint8_t pos = ui_state->input_position -7;
            // Skip ":"
            if(ui_state->input_position > 8) pos += 1;
            ui_state->new_time_buf[pos] = input_char;
        }
    }
    gfx_print(layout.line2_pos, layout.input_font, TEXT_ALIGN_CENTER,
              color_white, ui_state->new_date_buf);
    gfx_print(layout.line3_large_pos, layout.input_font, TEXT_ALIGN_CENTER,
              color_white, ui_state->new_time_buf);
}
#endif

#ifdef CONFIG_M17
void _ui_drawSettingsM17(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "M17 Settings" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->m17settings);
    if((ui_state->edit_mode) && (ui_state->menu_selected == M17_CALLSIGN))
    {
        uint16_t rect_width = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rect_height = (CONFIG_SCREEN_HEIGHT - (layout.top_h + layout.bottom_h))/2;
        point_t rect_origin = {(CONFIG_SCREEN_WIDTH - rect_width) / 2,
                               (CONFIG_SCREEN_HEIGHT - rect_height) / 2};

        gfx_printLine(1, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                    layout.horizontal_pad, layout.menu_font,
                    TEXT_ALIGN_LEFT, color_white, currentLanguage->callsign);
        gfx_drawRect(rect_origin, rect_width, rect_height, color_white, false);
        // Print M17 callsign being typed
        gfx_printLine(1, 1, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.input_font,
                      TEXT_ALIGN_CENTER, color_white, ui_state->new_callsign);
    }
    else
    if((ui_state->edit_meta_text) && (ui_state->menu_selected == M17_METATEXT))
    {
        const uint8_t BOX_PAD = 2;
        uint16_t rect_width = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rect_height = (CONFIG_SCREEN_HEIGHT - (layout.top_h + layout.bottom_h))/2;
        point_t rect_origin = {(CONFIG_SCREEN_WIDTH - rect_width) / 2,
            (CONFIG_SCREEN_HEIGHT - rect_height) / 2};

        gfx_printLine(1, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                    layout.horizontal_pad, layout.menu_font,
                    TEXT_ALIGN_LEFT, color_white, currentLanguage->metaText);
        gfx_drawRect(rect_origin, rect_width, rect_height, color_white, false);

        // Print the M17 meta text being typed inside the box, shifted up so
        // that the character being edited stays visible once the text grows
        // past the bottom of the box. Left alignment is required: the scroll
        // offset is computed from the same wrap decisions gfx_measureText()
        // makes, and those only match the rendered layout for left-aligned
        // text.
        uint8_t font_h    = gfx_getFontHeight(layout.message_font);
        int16_t text_x    = rect_origin.x + BOX_PAD;
        uint16_t max_x    = rect_origin.x + rect_width - BOX_PAD;
        int16_t clip_top  = rect_origin.y + 1;
        int16_t clip_bot  = rect_origin.y + rect_height - 1;
        int16_t scroll    = gfx_scrollOffsetForCursor(layout.message_font,
                                ui_state->new_meta_text,
                                ui_state->input_position, text_x, max_x,
                                clip_bot - clip_top);
        point_t text_start = {text_x, clip_top + font_h - scroll};

        gfx_printBufferClipped(text_start, layout.message_font, TEXT_ALIGN_LEFT,
                               color_white, ui_state->new_meta_text, max_x,
                               clip_top, clip_bot);
    }
    else
    {
        _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_getM17EntryName,
                              _ui_getM17ValueName);
    }
}
#endif

void _ui_drawSettingsFM(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "FM (-xxxdBm)" on top bar so RF attenuation changes are visible live
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "%s (%ddBm)", currentLanguage->fm, (int)rtx_getRssi());
    // Print FM settings entries
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_getFMEntryName,
                          _ui_getFMValueName);
}

void _ui_drawSettingsAccessibility(ui_state_t* ui_state)
{
    gfx_clearScreen();
    // Print "Accessibility" on top bar
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->accessibility);
    // Print accessibility settings entries
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_getAccessibilityEntryName,
                           _ui_getAccessibilityValueName);
}

#ifdef CONFIG_TETRA
void _ui_drawSettingsTetra(ui_state_t* ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "TETRA");
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_getTetraEntryName, _ui_getTetraValueName);
}
#endif

#ifdef CONFIG_DMR_RX
void _ui_drawSettingsDmr(ui_state_t* ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "DMR");
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_getDmrEntryName, _ui_getDmrValueName);
}
#endif

#ifdef CONFIG_NXDN_RX
extern const char *settings_nxdn_items[];

static int _ui_getNxdnEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_nxdn_num) return -1;
    sniprintf(buf, max_len, "%s", settings_nxdn_items[index]);
    return 0;
}

static int _ui_getNxdnValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if(index >= settings_nxdn_num) return -1;
    switch(index)
    {
        case NXDN_RATE:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.nxdn96 ? "9600 bps" : "4800 bps");
            break;
        case NXDN_RAN:
            if(last_state.settings.nxdnRan == 0)
                sniprintf(buf, max_len, "Any");
            else
                sniprintf(buf, max_len, "%u", last_state.settings.nxdnRan - 1);
            break;
        case NXDN_FOLLOW:
            sniprintf(buf, max_len, "%s", last_state.settings.nxdnNoFollow ?
                          currentLanguage->off : currentLanguage->on);
            break;
        case NXDN_ENCRYPTED:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.nxdnHideEnc ? "Hide" : "Show");
            break;
#ifdef CONFIG_NXDN_TX
        case NXDN_TX_RAN:
            sniprintf(buf, max_len, "%u",
                      nxdnTx_ran(last_state.settings.nxdnTxRan));
            break;
        case NXDN_TX_TG:
            sniprintf(buf, max_len, "%u",
                      nxdnTx_talkgroup(last_state.settings.nxdnTxTg));
            break;
        case NXDN_TX_ID:
            if(last_state.settings.nxdnTxId == 0)
                sniprintf(buf, max_len, "Not set");
            else
                sniprintf(buf, max_len, "%u",
                          (unsigned)last_state.settings.nxdnTxId);
            break;
        case NXDN_ADMIT: {
            static const char *const adm[3] = { "Always", "Ch free", "RAN free" };
            uint8_t a = last_state.settings.nxdnAdmit;
            sniprintf(buf, max_len, "%s", adm[(a < 3) ? a : 0]);
            break;
        }
#endif
#ifdef CONFIG_TETRA_CALLREC
        case NXDN_SAVE_CALLS:
            sniprintf(buf, max_len, "%s",
                      (last_state.settings.saveModes & (1u << OPMODE_NXDN)) ?
                          currentLanguage->on : currentLanguage->off);
            break;
#endif
    }
    return 0;
}

void _ui_drawSettingsNxdn(ui_state_t* ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "NXDN");
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_getNxdnEntryName, _ui_getNxdnValueName);
}
#endif

#ifdef CONFIG_P25
static int _ui_getP25EntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= settings_p25_num)
        return -1;
    sniprintf(buf, max_len, "%s", settings_p25_items[index]);
    return 0;
}

static int _ui_getP25ValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= settings_p25_num)
        return -1;
    switch (index) {
        case P25_S_NAC:
            if (last_state.settings.p25Nac == 0)
                sniprintf(buf, max_len, "Any");
            else {
                uint16_t nac = (uint16_t)((last_state.settings.p25Nac - 1u)
                                          & 0x0FFFu);
                if (nac == 0xF7Eu)
                    sniprintf(buf, max_len, "F7E any");
                else if (nac == 0xF7Fu)
                    sniprintf(buf, max_len, "F7F any");
                else
                    sniprintf(buf, max_len, "%03X", (unsigned)nac);
            }
            break;
        case P25_S_FOLLOW:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.p25NoFollow ? currentLanguage->off
                                                      : currentLanguage->on);
            break;
        case P25_S_ENC:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.p25ShowEnc ? "Show" : "Skip");
            break;
        case P25_S_TG_LIST:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.p25MonitorAll ? "All" : "Allow");
            break;
        case P25_S_CLEAR_LO:
            sniprintf(buf, max_len, "(%u)",
                      (unsigned)p25Status_lockoutCount());
            break;
        case P25_S_HANG: {
            static const char *const hNames[4] = { "1.5 s", "0 s", "3 s", "5 s" };
            sniprintf(buf, max_len, "%s",
                      hNames[last_state.settings.p25HangIdx & 3]);
            break;
        }
        case P25_S_EMERG:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.p25EmergAny ? currentLanguage->on
                                                      : currentLanguage->off);
            break;
        case P25_S_PRIV:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.p25FollowUu ? currentLanguage->on
                                                      : "Skip");
            break;
#ifdef CONFIG_P25_TX
        case P25_S_TX_NAC: {
            uint16_t nac = p25Tx_nac(last_state.settings.p25TxNac);
            if (nac == 0xF7Eu)
                sniprintf(buf, max_len, "F7E any");
            else if (nac == 0xF7Fu)
                sniprintf(buf, max_len, "F7F any");
            else
                sniprintf(buf, max_len, "%03X", (unsigned)nac);
            break;
        }
        case P25_S_TX_TG:
            sniprintf(buf, max_len, "%u",
                      (unsigned)p25Tx_talkgroup(last_state.settings.p25TxTg));
            break;
        case P25_S_TX_ID:
            if (last_state.settings.p25TxId == 0
                && last_state.settings.dmrTxId == 0)
                sniprintf(buf, max_len, "Not set");
            else
                sniprintf(buf, max_len, "%lu",
                          (unsigned long)p25Tx_radioId(
                              last_state.settings.p25TxId,
                              last_state.settings.dmrTxId));
            break;
#endif
        default:
            break;
    }
    return 0;
}

void _ui_drawSettingsP25(ui_state_t *ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "P25");
    if (ui_state->edit_mode
        && (ui_state->menu_selected == P25_S_NAC
#ifdef CONFIG_P25_TX
            || ui_state->menu_selected == P25_S_TX_NAC
#endif
           )) {
        static const color_t muted = { 150, 150, 150, 255 };
        uint16_t rect_width = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rect_height =
            (CONFIG_SCREEN_HEIGHT - (layout.top_h + layout.bottom_h)) / 2;
        point_t rect_origin = { (CONFIG_SCREEN_WIDTH - rect_width) / 2,
                                (CONFIG_SCREEN_HEIGHT - rect_height) / 2 };

        gfx_printLine(1, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.menu_font, TEXT_ALIGN_LEFT,
                      color_white,
                      (ui_state->menu_selected == P25_S_NAC) ? "NAC (hex)"
                                                             : "TX NAC (hex)");
        gfx_drawRect(rect_origin, rect_width, rect_height, color_white, false);
        gfx_printLine(1, 1, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.input_font,
                      TEXT_ALIGN_CENTER, color_white, ui_state->new_callsign);
        point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 3) };
        gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, muted,
                  "2:ABC 3:DEF UP/DN:del");
        return;
    }
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_getP25EntryName, _ui_getP25ValueName);
}
#endif

#ifdef CONFIG_YSF
static int _ui_getYsfEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= settings_ysf_num)
        return -1;
    sniprintf(buf, max_len, "%s", settings_ysf_items[index]);
    return 0;
}

static int _ui_getYsfValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= settings_ysf_num)
        return -1;
    switch (index) {
        case S_YSF_DGID:
            if (last_state.settings.ysfDgId == 0)
                sniprintf(buf, max_len, "Any");
            else
                sniprintf(buf, max_len, "%02u",
                          (unsigned)last_state.settings.ysfDgId);
            break;
#ifdef CONFIG_YSF_TX
        case S_YSF_TX_DGID:
            sniprintf(buf, max_len, "%02u",
                      (unsigned)ysfTx_dgId(last_state.settings.ysfTxDgId));
            break;
        case S_YSF_CALLSIGN:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.callsign[0] != '\0'
                          ? last_state.settings.callsign : "N0CALL");
            break;
        case S_YSF_RADIO_ID: {
            char rid[6];
            ysfTx_radioId(last_state.settings.ysfRadioId, rid);
            rid[5] = '\0';
            sniprintf(buf, max_len, "%s", rid);
            break;
        }
#endif
        default:
            break;
    }
    return 0;
}

void _ui_drawSettingsYsf(ui_state_t *ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "YSF");
#ifdef CONFIG_YSF_TX
    if (ui_state->edit_mode
        && (ui_state->menu_selected == S_YSF_CALLSIGN
            || ui_state->menu_selected == S_YSF_RADIO_ID)) {
        uint16_t rect_width = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rect_height =
            (CONFIG_SCREEN_HEIGHT - (layout.top_h + layout.bottom_h)) / 2;
        point_t rect_origin = { (CONFIG_SCREEN_WIDTH - rect_width) / 2,
                                (CONFIG_SCREEN_HEIGHT - rect_height) / 2 };

        gfx_printLine(1, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.menu_font, TEXT_ALIGN_LEFT,
                      color_white,
                      (ui_state->menu_selected == S_YSF_CALLSIGN) ? "Callsign"
                                                                  : "Radio ID");
        gfx_drawRect(rect_origin, rect_width, rect_height, color_white, false);
        gfx_printLine(1, 1, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.input_font,
                      TEXT_ALIGN_CENTER, color_white, ui_state->new_callsign);
        return;
    }
#endif
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_getYsfEntryName, _ui_getYsfValueName);
}
#endif

#ifdef CONFIG_DSTAR
static int _ui_getDstarEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= settings_dstar_num)
        return -1;
    sniprintf(buf, max_len, "%s", settings_dstar_items[index]);
    return 0;
}

static int _ui_getDstarValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= settings_dstar_num)
        return -1;
    switch (index) {
#ifdef CONFIG_DSTAR_TX
        case S_DSTAR_CALLSIGN:
            sniprintf(buf, max_len, "%s",
                      callsign_isSet(last_state.settings.callsign)
                          ? last_state.settings.callsign
                          : "Not set");
            break;
        case S_DSTAR_HOTSPOT:
            sniprintf(buf, max_len, "Set B/G");
            break;
        case S_DSTAR_UR: {
            const char *ur = last_state.settings.dstarTxUr;
            if (ur[0] == '\0')
                sniprintf(buf, max_len, "CQCQCQ");
            else if (strcmp(ur, "       U") == 0)
                sniprintf(buf, max_len, "Unlink (U)");
            else if (strcmp(ur, "       I") == 0)
                sniprintf(buf, max_len, "Info (I)");
            else if (strcmp(ur, "       E") == 0)
                sniprintf(buf, max_len, "Echo (E)");
            else
                sniprintf(buf, max_len, "%s", ur);
            break;
        }
        case S_DSTAR_RPT1:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.dstarTxRpt1[0] != '\0'
                          ? last_state.settings.dstarTxRpt1
                          : "Direct");
            break;
        case S_DSTAR_RPT2:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.dstarTxRpt2[0] != '\0'
                          ? last_state.settings.dstarTxRpt2
                          : "Direct");
            break;
        case S_DSTAR_TEXT:
            if (last_state.settings.M17_meta_text[0] == '\0')
                sniprintf(buf, max_len, "None");
            else if (strlen(last_state.settings.M17_meta_text) > 7)
                sniprintf(buf, max_len, "%.7s*",
                          last_state.settings.M17_meta_text);
            else
                sniprintf(buf, max_len, "%s",
                          last_state.settings.M17_meta_text);
            break;
#else
        case S_DSTAR_MODE:
            sniprintf(buf, max_len, "RX only");
            break;
#endif
        default:
            break;
    }
    return 0;
}

void _ui_drawSettingsDstar(ui_state_t *ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "D-STAR");
#ifdef CONFIG_DSTAR_TX
    if (ui_state->edit_mode && (ui_state->menu_selected == S_DSTAR_TEXT)) {
        uint16_t rect_width = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rect_height =
            (CONFIG_SCREEN_HEIGHT - (layout.top_h + layout.bottom_h)) / 2;
        point_t rect_origin = { (CONFIG_SCREEN_WIDTH - rect_width) / 2,
                                (CONFIG_SCREEN_HEIGHT - rect_height) / 2 };
        gfx_printLine(1, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.menu_font, TEXT_ALIGN_LEFT,
                      color_white, "TX text");
        gfx_drawRect(rect_origin, rect_width, rect_height, color_white, false);
        gfx_printLine(1, 1, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.menu_font,
                      TEXT_ALIGN_CENTER, color_white, ui_state->new_meta_text);
        return;
    }
    if (ui_state->edit_mode
        && (ui_state->menu_selected == S_DSTAR_CALLSIGN
            || ui_state->menu_selected == S_DSTAR_UR
            || ui_state->menu_selected == S_DSTAR_RPT1
            || ui_state->menu_selected == S_DSTAR_RPT2)) {
        const char *label = (ui_state->menu_selected == S_DSTAR_CALLSIGN)
                                ? "Callsign"
                                : (ui_state->menu_selected == S_DSTAR_UR)
                                      ? "UR Callsign"
                                      : (ui_state->menu_selected == S_DSTAR_RPT1)
                                            ? "RPT1"
                                            : "RPT2";
        uint16_t rect_width = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rect_height =
            (CONFIG_SCREEN_HEIGHT - (layout.top_h + layout.bottom_h)) / 2;
        point_t rect_origin = { (CONFIG_SCREEN_WIDTH - rect_width) / 2,
                                (CONFIG_SCREEN_HEIGHT - rect_height) / 2 };

        gfx_printLine(1, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.menu_font, TEXT_ALIGN_LEFT,
                      color_white, "%s", label);
        gfx_drawRect(rect_origin, rect_width, rect_height, color_white, false);
        gfx_printLine(1, 1, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.input_font,
                      TEXT_ALIGN_CENTER, color_white, ui_state->new_callsign);
        return;
    }
#endif
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_getDstarEntryName, _ui_getDstarValueName);
}

#ifdef CONFIG_DSTAR_TX
void _ui_drawDstarRefPick(ui_state_t *ui_state)
{
    static const char *const pfxs[3] = { "REF", "XRF", "DCS" };
    static const color_t muted = { 150, 150, 150, 255 };
    const char *pfx = pfxs[(ui_state->dstar_ref_prefix < 3u)
                               ? ui_state->dstar_ref_prefix : 0u];
    uint16_t num = (ui_state->dstar_ref_num >= 1u
                    && ui_state->dstar_ref_num <= 999u)
                       ? ui_state->dstar_ref_num : 1u;
    char mod = (ui_state->dstar_ref_mod >= 1u && ui_state->dstar_ref_mod <= 4u)
                   ? (char)('A' + ui_state->dstar_ref_mod - 1u) : 'C';
    char numStr[8], modStr[4];
    sniprintf(numStr, sizeof(numStr), "%03u", (unsigned)num);
    sniprintf(modStr, sizeof(modStr), "%c", mod);

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "Link reflector");

    const char *parts[4] = { pfx, numStr, modStr, "L" };
    const fontSize_t font = FONT_SIZE_12PT;
    uint16_t totalW = 0;
    uint16_t widths[4];
    for (int i = 0; i < 4; i++) {
        widths[i] = gfx_getTextWidth(font, parts[i]) + ((i < 3) ? 8 : 4);
        totalW += widths[i];
    }
    int16_t x = (int16_t)((CONFIG_SCREEN_WIDTH - totalW) / 2);
    if (x < 2)
        x = 2;
    uint16_t y = layout.line3_pos.y;
    uint16_t h = gfx_getFontHeight(font);
    for (int i = 0; i < 4; i++) {
        bool sel = (i == ui_state->dstar_ref_field);
        if (sel) {
            point_t r = { (uint16_t)(x - 1), (uint16_t)(y - h + 2) };
            gfx_drawRect(r, widths[i] - 2, h + 4, yellow_fab413, true);
        }
        point_t p = { (uint16_t)(x + 2), y };
        gfx_print(p, font, TEXT_ALIGN_LEFT,
                  sel ? color_black : (i == 3 ? muted : color_white),
                  "%s", parts[i]);
        x += (int16_t)widths[i];
    }

    point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 3) };
    gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, muted,
              "^v:chg *#:fld OK:link");
}
#endif
#endif

/* Menu > Dual watch */
static const char *dwItems[] = { "Enabled", "Watch Freq", "Done" };
static const ui_state_t *dwUi;

static int _ui_getDwEntryName(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= 3)
        return -1;
    sniprintf(buf, max_len, "%s", dwItems[index]);
    return 0;
}

static int _ui_getDwValueName(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= 3)
        return -1;
    switch (index) {
        case 0:
            sniprintf(buf, max_len, "%s",
                      last_state.settings.dwEnabled ? "On" : "Off");
            break;
        case 1:
            if (dwUi->edit_mode && dwUi->menu_selected == 1) {
                _ui_freqTyped(buf, dwUi);
            } else {
                uint32_t hz = last_state.settings.dwFreq;
                if (hz == 0)
                    sniprintf(buf, max_len, "146.52000");
                else
                    sniprintf(buf, max_len, "%lu.%05lu",
                              (unsigned long)(hz / 1000000U),
                              (unsigned long)(hz % 1000000U / 10U));
            }
            break;
        case 2:
            buf[0] = '\0';
            break;
        default:
            return -1;
    }
    return 0;
}

void _ui_drawDwMenu(ui_state_t *ui_state)
{
    dwUi = ui_state;
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "Dual watch");
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_getDwEntryName, _ui_getDwValueName);
}

#ifdef CONFIG_MEMCH
/* Menu > Channel edit (CHEDIT_LIST / CHEDIT_ACTION / CHEDIT_FORM) */
static const ui_state_t *cheditUi;

static const char *_ui_cheditModeShort(uint8_t mode)
{
    switch (mode) {
        case OPMODE_FM:    return "FM";
        case OPMODE_DMR:   return "DMR";
        case OPMODE_M17:   return "M17";
        case OPMODE_TETRA: return "TET";
        case OPMODE_NXDN:  return "NXD";
        case OPMODE_P25:   return "P25";
        case OPMODE_YSF:   return "YSF";
        case OPMODE_DSTAR: return "DST";
        case OPMODE_POCSAG:   return "POC";
        case OPMODE_TETRAPOL: return "TPL";
        case OPMODE_AM:       return "AM";
        case OPMODE_AUTO:   return "AUT";
        default:           return "?";
    }
}

static const char *_ui_cheditModeLong(uint8_t mode)
{
    switch (mode) {
        case OPMODE_FM:    return "FM";
        case OPMODE_DMR:   return "DMR";
        case OPMODE_M17:   return "M17";
        case OPMODE_TETRA: return "TETRA";
        case OPMODE_NXDN:  return "NXDN";
        case OPMODE_P25:   return "P25";
        case OPMODE_YSF:   return "YSF";
        case OPMODE_DSTAR: return "D-STAR";
        case OPMODE_POCSAG:   return "POCSAG";
        case OPMODE_TETRAPOL: return "TETRAPOL";
        case OPMODE_AM:       return "AM Avia";
        case OPMODE_AUTO:   return "AUTO";
        default:           return "?";
    }
}

static int _ui_cheditListEntry(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= MEMCH_SLOTS)
        return -1;
    channel_t ch;
    if (memch_read(index, &ch))
        sniprintf(buf, max_len, "M%u %s", (unsigned)(index + 1), ch.name);
    else
        sniprintf(buf, max_len, "M%u <Empty>", (unsigned)(index + 1));
    return 0;
}

static int _ui_cheditListValue(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= MEMCH_SLOTS)
        return -1;
    channel_t ch;
    buf[0] = '\0';
    if (memch_read(index, &ch)) {
        uint32_t hz = ch.rx_frequency;
        sniprintf(buf, max_len, "%s %lu.%03lu",
                  _ui_cheditModeShort(ch.mode),
                  (unsigned long)(hz / 1000000U),
                  (unsigned long)(hz % 1000000U / 1000U));
    }
    return 0;
}

void _ui_drawCheditList(ui_state_t *ui_state)
{
    cheditUi = ui_state;
    gfx_clearScreen();
    if (ui_state->chedit_jump_digits > 0) {
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  yellow_fab413, "Go to M%u",
                  (unsigned)ui_state->chedit_jump);
    } else {
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "Channel edit");
    }
    _ui_drawMenuListValue(ui_state, ui_state->chedit_slot,
                          _ui_cheditListEntry, _ui_cheditListValue);
}

static int _ui_cheditActionEntry(char *buf, uint8_t max_len, uint8_t index)
{
    bool used = memch_used(cheditUi->chedit_slot);
    uint8_t count = used ? CHEDIT_ACT_NUM : 2;
    if (index >= count)
        return -1;
    switch (index) {
        case CHEDIT_ACT_EDIT:
            sniprintf(buf, max_len, "Edit fields");
            break;
        case CHEDIT_ACT_SAVE_VFO:
            if (cheditUi->chedit_overwrite_armed)
                sniprintf(buf, max_len, "Overwrite M%u? OK",
                          (unsigned)(cheditUi->chedit_slot + 1));
            else
                sniprintf(buf, max_len, "Save VFO here");
            break;
        case CHEDIT_ACT_GOTO:
            sniprintf(buf, max_len, "Go to channel");
            break;
        case CHEDIT_ACT_DELETE:
            sniprintf(buf, max_len, "%s",
                      cheditUi->chedit_delete_armed ? "Confirm delete?"
                                                    : "Delete slot");
            break;
        default:
            return -1;
    }
    return 0;
}

void _ui_drawCheditAction(ui_state_t *ui_state)
{
    cheditUi = ui_state;
    gfx_clearScreen();
    channel_t ch;
    if (memch_read(ui_state->chedit_slot, &ch))
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "M%u %.10s",
                  (unsigned)(ui_state->chedit_slot + 1), ch.name);
    else
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "M%u <Empty>",
                  (unsigned)(ui_state->chedit_slot + 1));
    _ui_drawMenuList(ui_state->chedit_action, _ui_cheditActionEntry);
}

static int _ui_cheditFormEntry(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= _ui_cheditFormCount())
        return -1;
    switch (_ui_cheditFormField(index)) {
        case CHEDIT_F_NAME:       sniprintf(buf, max_len, "Name"); break;
        case CHEDIT_F_MODE:       sniprintf(buf, max_len, "Mode"); break;
        case CHEDIT_F_RX_FREQ:    sniprintf(buf, max_len, "RX Freq"); break;
        case CHEDIT_F_TX_FREQ:    sniprintf(buf, max_len, "TX Freq"); break;
        case CHEDIT_F_WIDTH:      sniprintf(buf, max_len, "Width"); break;
        case CHEDIT_F_POWER:      sniprintf(buf, max_len, "Power"); break;
        case CHEDIT_F_RX_ONLY:    sniprintf(buf, max_len, "RX Only"); break;
        case CHEDIT_F_FM_RX_TONE: sniprintf(buf, max_len, "RX Tone"); break;
        case CHEDIT_F_FM_TX_TONE: sniprintf(buf, max_len, "TX Tone"); break;
        case CHEDIT_F_DMR_CC:       sniprintf(buf, max_len, "CC"); break;
        case CHEDIT_F_DMR_SLOT:     sniprintf(buf, max_len, "Slot"); break;
        case CHEDIT_F_DMR_TX_TG:    sniprintf(buf, max_len, "TX TG"); break;
        case CHEDIT_F_NXDN_RAN:     sniprintf(buf, max_len, "RAN"); break;
        case CHEDIT_F_NXDN_TX_TG:   sniprintf(buf, max_len, "TX TG"); break;
        case CHEDIT_F_P25_NAC:      sniprintf(buf, max_len, "NAC"); break;
        case CHEDIT_F_YSF_DGID:     sniprintf(buf, max_len, "RX DG-ID"); break;
        case CHEDIT_F_YSF_TX_DGID:  sniprintf(buf, max_len, "TX DG-ID"); break;
        case CHEDIT_F_M17_CAN:      sniprintf(buf, max_len, "CAN"); break;
        case CHEDIT_F_SAVE:         sniprintf(buf, max_len, "[ Save Channel ]"); break;
        default:                  return -1;
    }
    return 0;
}

static int _ui_cheditFormValue(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= _ui_cheditFormCount())
        return -1;
    uint8_t field = _ui_cheditFormField(index);
    switch (field) {
        case CHEDIT_F_NAME:
            sniprintf(buf, max_len, "%s",
                      ui_chedit_ch.name[0] != '\0' ? ui_chedit_ch.name : "<None>");
            break;
        case CHEDIT_F_MODE:
            sniprintf(buf, max_len, "%s", _ui_cheditModeLong(ui_chedit_ch.mode));
            break;
        case CHEDIT_F_RX_FREQ:
            if (cheditUi->edit_mode && cheditUi->chedit_row == index) {
                _ui_freqTyped(buf, cheditUi);
            } else {
                uint32_t hz = ui_chedit_ch.rx_frequency;
                sniprintf(buf, max_len, "%lu.%05lu",
                          (unsigned long)(hz / 1000000U),
                          (unsigned long)(hz % 1000000U / 10U));
            }
            break;
        case CHEDIT_F_TX_FREQ:
            if (cheditUi->edit_mode && cheditUi->chedit_row == index) {
                _ui_freqTyped(buf, cheditUi);
            } else {
                uint32_t hz = ui_chedit_ch.tx_frequency;
                sniprintf(buf, max_len, "%lu.%05lu",
                          (unsigned long)(hz / 1000000U),
                          (unsigned long)(hz % 1000000U / 10U));
            }
            break;
        case CHEDIT_F_WIDTH:
            sniprintf(buf, max_len, "%s",
                      (ui_chedit_ch.bandwidth == BW_25) ? "25 kHz" : "12.5 kHz");
            break;
        case CHEDIT_F_POWER: {
            uint32_t p = ui_chedit_ch.power;
            if (p % 1000U == 0)
                sniprintf(buf, max_len, "%lu W", (unsigned long)(p / 1000U));
            else
                sniprintf(buf, max_len, "%lu.%lu W",
                          (unsigned long)(p / 1000U),
                          (unsigned long)(p % 1000U / 100U));
            break;
        }
        case CHEDIT_F_RX_ONLY:
            sniprintf(buf, max_len, "%s", ui_chedit_ch.rx_only ? "Yes" : "No");
            break;
        case CHEDIT_F_FM_RX_TONE:
            if (!ui_chedit_ch.fm.rxToneEn)
                sniprintf(buf, max_len, "Off");
            else
                _ui_toneName(buf, max_len, ui_chedit_ch.fm.rxTone,
                             ui_chedit_ch.rxDcs, ui_chedit_ch.rxDcsInv);
            break;
        case CHEDIT_F_FM_TX_TONE:
            if (!ui_chedit_ch.fm.txToneEn)
                sniprintf(buf, max_len, "Off");
            else
                _ui_toneName(buf, max_len, ui_chedit_ch.fm.txTone,
                             ui_chedit_ch.txDcs, ui_chedit_ch.txDcsInv);
            break;
        case CHEDIT_F_DMR_CC:
            sniprintf(buf, max_len, "%u", (unsigned)ui_chedit_ch.dmr.rxColorCode);
            break;
        case CHEDIT_F_DMR_SLOT:
            sniprintf(buf, max_len, "TS%u",
                      (unsigned)(ui_chedit_ch.dmr.dmr_timeslot == 2 ? 2 : 1));
            break;
        case CHEDIT_F_DMR_TX_TG:
            if (ui_chedit_ch.dmr.txTg == 0)
                sniprintf(buf, max_len, "Default");
            else
                sniprintf(buf, max_len, "%lu",
                          (unsigned long)ui_chedit_ch.dmr.txTg);
            break;
        case CHEDIT_F_NXDN_RAN:
            if (ui_chedit_ch.nxdn.ran == 0)
                sniprintf(buf, max_len, "Any");
            else
                sniprintf(buf, max_len, "%u",
                          (unsigned)(ui_chedit_ch.nxdn.ran - 1u));
            break;
        case CHEDIT_F_NXDN_TX_TG:
            if (ui_chedit_ch.nxdn.txTg == 0)
                sniprintf(buf, max_len, "Default");
            else
                sniprintf(buf, max_len, "%u",
                          (unsigned)ui_chedit_ch.nxdn.txTg);
            break;
        case CHEDIT_F_P25_NAC: {
            uint16_t nac = ui_chedit_ch.p25.rxNac;
            if (nac == 0)
                sniprintf(buf, max_len, "Any");
            else
                sniprintf(buf, max_len, "%03X", (unsigned)((nac - 1U) & 0x0FFFU));
            break;
        }
        case CHEDIT_F_YSF_DGID:
            if (ui_chedit_ch.ysf.rxDgId == 0)
                sniprintf(buf, max_len, "Any");
            else
                sniprintf(buf, max_len, "%02u",
                          (unsigned)ui_chedit_ch.ysf.rxDgId);
            break;
        case CHEDIT_F_YSF_TX_DGID:
            if (ui_chedit_ch.ysf.txDgId == 0)
                sniprintf(buf, max_len, "Default");
            else
                sniprintf(buf, max_len, "%02u",
                          (unsigned)(ui_chedit_ch.ysf.txDgId - 1u));
            break;
        case CHEDIT_F_M17_CAN:
            sniprintf(buf, max_len, "%u", (unsigned)ui_chedit_ch.m17.rxCan);
            break;
        case CHEDIT_F_SAVE:
            buf[0] = '\0';
            break;
        default:
            return -1;
    }
    return 0;
}

void _ui_drawCheditForm(ui_state_t *ui_state)
{
    static const color_t muted = { 150, 150, 150, 255 };
    cheditUi = ui_state;
    gfx_clearScreen();
    if (ui_state->chedit_naming) {
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "Name M%u",
                  (unsigned)(ui_state->chedit_slot + 1));
        uint16_t rect_width = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rect_height = (CONFIG_SCREEN_HEIGHT
                                - (layout.top_h + layout.bottom_h)) / 2;
        point_t rect_origin = { (CONFIG_SCREEN_WIDTH - rect_width) / 2,
                                (CONFIG_SCREEN_HEIGHT - rect_height) / 2 };
        gfx_drawRect(rect_origin, rect_width, rect_height, color_white, false);
        gfx_printLine(1, 1, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.menu_font,
                      TEXT_ALIGN_CENTER, color_white, ui_state->new_name);
        point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 3) };
        gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, muted,
                  "1-9 type ^v del OK save");
        return;
    }
    if (ui_state->chedit_hex_edit) {
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "P25 NAC (hex)");
        uint16_t rect_width = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rect_height = (CONFIG_SCREEN_HEIGHT
                                - (layout.top_h + layout.bottom_h)) / 2;
        point_t rect_origin = { (CONFIG_SCREEN_WIDTH - rect_width) / 2,
                                (CONFIG_SCREEN_HEIGHT - rect_height) / 2 };
        gfx_drawRect(rect_origin, rect_width, rect_height, color_white, false);
        gfx_printLine(1, 1, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.input_font,
                      TEXT_ALIGN_CENTER, color_white, ui_state->new_callsign);
        point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 3) };
        gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, muted,
                  "2:ABC 3:DEF UP/DN:del");
        return;
    }
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "Edit M%u", (unsigned)(ui_state->chedit_slot + 1));
    _ui_drawMenuListValue(ui_state, ui_state->chedit_row,
                          _ui_cheditFormEntry, _ui_cheditFormValue);
}
#endif

void _ui_drawSettingsReset2Defaults(ui_state_t* ui_state)
{
    (void) ui_state;

    static int drawcnt = 0;
    static long long lastDraw = 0;

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, currentLanguage->resetToDefaults);

    // Make text flash yellow once every 1s
    color_t textcolor = drawcnt % 2 == 0 ? color_white : yellow_fab413;
    gfx_printLine(1, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                  layout.horizontal_pad, layout.top_font,
                  TEXT_ALIGN_CENTER, textcolor, currentLanguage->toReset);
    gfx_printLine(2, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                  layout.horizontal_pad, layout.top_font,
                  TEXT_ALIGN_CENTER, textcolor, currentLanguage->pressEnterTwice);

    if((getTick() - lastDraw) > 1000)
    {
        drawcnt++;
        lastDraw = getTick();
    }

    drawcnt++;
}

void _ui_drawSettingsRadio(ui_state_t* ui_state)
{
    gfx_clearScreen();

    // "Radio Settings", or "Repeater", on the top bar
    bool repeater = (last_state.ui_screen == SETTINGS_REPEATER);
    if (repeater)
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "Repeater");
    else
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, currentLanguage->radioSettings);

    // Handle the special case where a frequency is being input
    if (repeater && (ui_state->menu_selected == 0) && (ui_state->edit_mode))
    {
        char buf[17] = { 0 };
        uint16_t rect_width = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rect_height = (CONFIG_SCREEN_HEIGHT - (layout.top_h + layout.bottom_h))/2;
        point_t rect_origin = {(CONFIG_SCREEN_WIDTH - rect_width) / 2,
                               (CONFIG_SCREEN_HEIGHT - rect_height) / 2};

        gfx_drawRect(rect_origin, rect_width, rect_height, color_white, false);

        // Print frequency with the most sensible unit
        char     prefix = ' ';
        uint32_t div    = 1;
        if(ui_state->new_offset >= 1000000)
        {
            prefix = 'M';
            div    = 1000000;
        }
        else if(ui_state->new_offset >= 1000)
        {
            prefix = 'k';
            div    = 1000;
        }

        if(div == 1000000)
            sniprintf(buf, sizeof(buf), "%u.%06u",
                      (unsigned int)(ui_state->new_offset / div),
                      (unsigned int)(ui_state->new_offset % div));
        else if(div == 1000)
            sniprintf(buf, sizeof(buf), "%u.%03u",
                      (unsigned int)(ui_state->new_offset / div),
                      (unsigned int)(ui_state->new_offset % div));
        else
            sniprintf(buf, sizeof(buf), "%u",
                      (unsigned int)ui_state->new_offset);
        stripTrailingZeroes(buf);

        gfx_printLine(1, 1, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.input_font,
                      TEXT_ALIGN_CENTER, color_white, "%s%cHz", buf, prefix);
    }
    else
    {
        // Print radio settings entries
        _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_getRadioEntryName,
                               _ui_getRadioValueName);
    }
}

void _ui_drawMacroTop()
{
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                color_white, currentLanguage->macroMenu);
    if (macro_latched)
    {
        gfx_drawSymbol(layout.top_pos, layout.top_symbol_size, TEXT_ALIGN_LEFT,
                       color_white, SYMBOL_ALPHA_M_BOX_OUTLINE);
    }
    if(last_state.settings.gps_enabled)
    {
        if(last_state.gps_data.fix_quality > 0)
        {
            gfx_drawSymbol(layout.top_pos, layout.top_symbol_size, TEXT_ALIGN_RIGHT,
                           color_white, SYMBOL_CROSSHAIRS_GPS);
        }
        else
        {
            gfx_drawSymbol(layout.top_pos, layout.top_symbol_size, TEXT_ALIGN_RIGHT,
                           color_white, SYMBOL_CROSSHAIRS);
        }
    }
}

#ifdef CONFIG_UI_MACRO_GRID
/*
 * Shortcut menu laid out like the keypad: a 3 x 4 grid with, in each box,
 * the key, what it does and the current value. Keys that do nothing in the
 * current mode are left out, their box empty. Pairs of keys (tone down / up, brightness down /
 * up) share one box, their keys at either end. Up / Down change the
 * squelch while the menu is open.
 */

#define MACRO_ROWS 4
#define MACRO_COLS 3

static const color_t macro_line  = {45, 45, 45, 255};
static const color_t macro_label = {150, 150, 150, 255};

typedef struct
{
    uint8_t     col;
    uint8_t     row;
    uint8_t     span;       // Boxes wide
    const char *key;        // Key on the left, NULL for none
    const char *keyRight;   // Second key on the right, NULL for none
    const char *label;
    const char *value;      // NULL for none
    bool        active;
    int8_t      selected;   // Index in macro_menu_selected, -1 for none
}
macroCell_t;

static uint16_t macroColX(uint8_t col)
{
    return (uint16_t) ((CONFIG_SCREEN_WIDTH * col) / MACRO_COLS);
}

static uint16_t macroRowY(uint8_t row)
{
    return (uint16_t) ((CONFIG_SCREEN_HEIGHT * row) / MACRO_ROWS);
}

static void _ui_drawMacroCell(const ui_state_t *ui_state, const macroCell_t *c)
{
    uint16_t x = macroColX(c->col);
    uint16_t w = macroColX(c->col + c->span) - x;
    uint16_t y = macroRowY(c->row);
    uint16_t h = macroRowY(c->row + 1) - y;
    const uint16_t pad = 3;

    // Lines between the boxes, as on a keypad
    if((c->col + c->span) < MACRO_COLS)
    {
        point_t a = {(int16_t) (x + w - 1), (int16_t) y};
        point_t b = {(int16_t) (x + w - 1), (int16_t) (y + h - 1)};
        gfx_drawLine(a, b, macro_line);
    }
    if((c->row + 1) < MACRO_ROWS)
    {
        point_t a = {(int16_t) x, (int16_t) (y + h - 1)};
        point_t b = {(int16_t) (x + w - 1), (int16_t) (y + h - 1)};
        gfx_drawLine(a, b, macro_line);
    }

    // Nothing to do in this mode: an empty box, not a greyed out one
    if(!c->active)
        return;

#if defined(CONFIG_UI_NO_KEYBOARD)
    if((c->selected >= 0) && (c->selected == ui_state->macro_menu_selected))
    {
        point_t o = {(int16_t) x, (int16_t) y};
        gfx_drawRect(o, w - 1, h - 1, yellow_fab413, false);
    }
#else
    (void) ui_state;
#endif

    const fontSize_t small = FONT_SIZE_6PT;
    const fontSize_t large = FONT_SIZE_8PT;
    int16_t labelY = (int16_t) (y + pad + gfx_getFontHeight(small));
    int16_t valueY = (int16_t) (y + h - pad - 2);
    color_t keyColor   = yellow_fab413;
    color_t labelColor = macro_label;

    uint16_t labelLeft  = x + pad;
    uint16_t labelRight = x + w - pad;
    if(c->key != NULL)
    {
        point_t p = {(int16_t) (x + pad), labelY};
        gfx_print(p, small, TEXT_ALIGN_LEFT, keyColor, "%s", c->key);
        labelLeft += gfx_getTextWidth(small, c->key) + pad;
    }
    if(c->keyRight != NULL)
    {
        uint16_t kw = gfx_getTextWidth(small, c->keyRight);
        point_t p = {(int16_t) (x + w - pad - kw), labelY};
        gfx_print(p, small, TEXT_ALIGN_LEFT, keyColor, "%s", c->keyRight);
        labelRight -= kw + pad;
    }

    // A box with two keys centres its label between them
    uint16_t lw = gfx_getTextWidth(small, c->label);
    uint16_t lx = labelLeft;
    if((c->keyRight != NULL) && ((labelRight - labelLeft) > lw))
        lx = labelLeft + ((labelRight - labelLeft) - lw) / 2;
    point_t lp = {(int16_t) lx, labelY};
    gfx_print(lp, small, TEXT_ALIGN_LEFT, labelColor, "%s", c->label);

    if(c->value != NULL)
    {
        uint16_t vw = gfx_getTextWidth(large, c->value);
        uint16_t vx = x + ((w > vw) ? (w - vw) / 2 : 0);
        point_t vp = {(int16_t) vx, valueY};
        gfx_print(vp, large, TEXT_ALIGN_LEFT, color_white, "%s", c->value);
    }
}

static bool _ui_drawMacroGrid(ui_state_t *ui_state)
{
    // No title: the grid takes the whole screen, and the last box says
    // whether the side key is held or latched
    const channel_t *ch = &last_state.channel;
    bool fm = (ch->mode == OPMODE_FM);
    bool amOrFm = fm || (ch->mode == OPMODE_AM);
    // Power for the modes that transmit: T and NXDN only receive, DMR
    // transmits in its own build
    bool tx = fm;
#ifdef CONFIG_M17
    tx = tx || (ch->mode == OPMODE_M17);
#endif
#ifdef CONFIG_DMR_TX
    tx = tx || (ch->mode == OPMODE_DMR);
#endif
#ifdef CONFIG_NXDN_TX
    tx = tx || (ch->mode == OPMODE_NXDN);
#endif
#ifdef CONFIG_P25_TX
    tx = tx || (ch->mode == OPMODE_P25);
#endif
#ifdef CONFIG_YSF_TX
    tx = tx || (ch->mode == OPMODE_YSF);
#endif
#ifdef CONFIG_DSTAR_TX
    tx = tx || (ch->mode == OPMODE_DSTAR);
#endif
    // 4: the width in FM, the timeslot shown in DMR
    bool dmr = (ch->mode == OPMODE_DMR);
    const char *key4 = "width";

    char tone[12]  = "";
    char width[8]  = "";
    char power[8]  = "-";
    char light[8]  = "";
    char sql[12]   = "";
    char monRev[12] = "";
    const char *mode = "";

    if(fm)
        _ui_toneName(tone, sizeof(tone), ch->fm.txTone, ch->txDcs,
                     ch->txDcsInv);
    sniprintf(width, sizeof(width), "%s",
              (ch->bandwidth == BW_25)   ? "25k" :
              (ch->bandwidth == BW_6_25) ? "6.25k" : "12.5k");
#ifdef CONFIG_DMR_RX
    if(dmr)
    {
        static const char *const slots[] = { "both", "TS1", "TS2" };
        key4 = "slot";
        sniprintf(width, sizeof(width), "%s",
                  slots[last_state.settings.dmrSlotFilter % 3]);
    }
#else
    dmr = false;
#endif
    if(last_state.settings.sqlLevel == 0)
        sniprintf(sql, sizeof(sql), "Off");
    else
        sniprintf(sql, sizeof(sql), "%u %ld",
                  (unsigned)last_state.settings.sqlLevel,
                  (long)sql_levelToDbm(last_state.settings.sqlLevel));
    if(last_state.monitor)
        sniprintf(monRev, sizeof(monRev), "MON");
    else if(fm && (ch->rx_frequency != ch->tx_frequency) && last_state.reverse)
        sniprintf(monRev, sizeof(monRev), "REV");
    else
        sniprintf(monRev, sizeof(monRev), "%s",
                  macro_latched ? "latch" : "held");

    if(ch->power > 0)
    {
        unsigned int w = ch->power / 1000;
        unsigned int d = (ch->power % 1000) / 100;
        if(d == 0)
            sniprintf(power, sizeof(power), "%uW", w);
        else
            sniprintf(power, sizeof(power), "%u.%uW", w, d);
    }

    switch(ch->mode)
    {
        case OPMODE_FM:    mode = "FM";    break;
        case OPMODE_DMR:   mode = "DMR";   break;
#ifdef CONFIG_NXDN_RX
        case OPMODE_NXDN:  mode = "NXDN";  break;
#endif
#ifdef CONFIG_P25
        case OPMODE_P25:   mode = "P25";   break;
#endif
#ifdef CONFIG_YSF
        case OPMODE_YSF:   mode = "YSF";   break;
#endif
#ifdef CONFIG_DSTAR
        case OPMODE_DSTAR: mode = "D-STAR"; break;
#endif
#ifdef CONFIG_M17
        case OPMODE_M17:   mode = "M17";   break;
#endif
#ifdef CONFIG_TETRA
        case OPMODE_TETRA: mode = "TETRA"; break;
#endif
#ifdef CONFIG_POCSAG
        case OPMODE_POCSAG:   mode = "POCSAG";   break;
#endif
#ifdef CONFIG_TETRAPOL
        case OPMODE_TETRAPOL: mode = "TETRAPOL"; break;
#endif
        case OPMODE_AM:     mode = "AM Avia"; break;
        case OPMODE_AUTO:   mode = "AUTO"; break;
        default: break;
    }

    bool hasLight = false;
#ifdef CONFIG_SCREEN_BRIGHTNESS
    hasLight = true;
    sniprintf(light, sizeof(light), "%u%%", state.settings.brightness);
#endif

    const macroCell_t cells[] =
    {
        {0, 0, 1, "1", NULL, "tone",
         _ui_getToneEnabledString(ch->fm.txToneEn, ch->fm.rxToneEn, false),
         fm, 0},
        {1, 0, 2, "2-", "+3", "tone", tone, fm, 1},
        {0, 1, 1, "4", NULL, key4, width, amOrFm || dmr, 3},
        {1, 1, 1, "5", NULL, "mode", mode, true, 4},
        {2, 1, 1, "6", NULL, "power", power, tx, 5},
        {0, 2, 2, "7-", "+8", "light", light, hasLight, 6},
        {2, 2, 1, "9", NULL, "keypad",
         ui_state->input_locked ? "unlock" : "lock", true, 8},
        {0, 3, 1, "^v", NULL, "sql", sql, amOrFm, -1},
#if defined(CONFIG_SPECTRUM)
        {1, 3, 1, "0", NULL, "scope", "band", true, -1},
#elif defined(CONFIG_TETRA_LOG)
        {1, 3, 1, "0", NULL, "log", "send", true, -1},
#else
        {1, 3, 1, NULL, NULL, "", NULL, false, -1},
#endif
        {2, 3, 1, "*", "#", fm ? "Mn/Rv" : "Moni", monRev, true, -1},
    };

    for(size_t i = 0; i < sizeof(cells) / sizeof(cells[0]); i++)
        _ui_drawMacroCell(ui_state, &cells[i]);

    return true;
}
#endif // CONFIG_UI_MACRO_GRID

bool _ui_drawMacroMenu(ui_state_t* ui_state)
{
#ifdef CONFIG_UI_MACRO_GRID
    return _ui_drawMacroGrid(ui_state);
#endif
    // Header
    _ui_drawMacroTop();
    // First row
    if (last_state.channel.mode == OPMODE_FM)
    {
/*
 * If we have a keyboard installed draw all numbers, otherwise draw only the
 * currently selected number.
 */
#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 0)
#endif  // CONFIG_UI_NO_KEYBOARD
            gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_LEFT,
                      yellow_fab413, "1");
        if (last_state.channel.mode == OPMODE_FM)
        {
            char encdec_str[9]  = {0};
            sniprintf(encdec_str, 9, "  %s",
                    _ui_getToneEnabledString(last_state.channel.fm.txToneEn,
                                             last_state.channel.fm.rxToneEn,
                                             true));

            gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_LEFT,
                      color_white, encdec_str);
            char toneStr[12];
            _ui_toneName(toneStr, sizeof(toneStr), last_state.channel.fm.txTone,
                         last_state.channel.txDcs, last_state.channel.txDcsInv);
            gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_LEFT,
                      color_white, "       %s", toneStr);
#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 1)
#endif // CONFIG_UI_NO_KEYBOARD
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  yellow_fab413, "2");
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white,   "       T-");
    }
#ifdef CONFIG_M17
    else if (last_state.channel.mode == OPMODE_M17)
    {
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_LEFT,
                  yellow_fab413, "1");
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_LEFT,
                  color_white, "          ");
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  yellow_fab413, "2");
    }
#endif
#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 2)
#endif  // CONFIG_UI_NO_KEYBOARD
            gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_RIGHT,
                      yellow_fab413, "3        ");
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_RIGHT,
                  color_white, " T+");
    }
#ifdef CONFIG_M17
    else if (last_state.channel.mode == OPMODE_M17)
    {
        char encdec_str[9] = "        ";
        gfx_print(layout.line1_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, encdec_str);
    }
#endif

    // Second row
    // Calculate symmetric second row position, line2_pos is asymmetric like main screen
    point_t pos_2 = {layout.line1_pos.x, layout.line1_pos.y +
                    (layout.line3_large_pos.y - layout.line1_pos.y)/2};

#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 3)
#endif // CONFIG_UI_NO_KEYBOARD
    gfx_print(pos_2, layout.top_font, TEXT_ALIGN_LEFT,
              yellow_fab413, "4");

    if (last_state.channel.mode == OPMODE_FM)
    {
        char bw_str[12] = { 0 };
        switch (last_state.channel.bandwidth)
        {
            case BW_12_5:
                sniprintf(bw_str, 12, "  BW12.5");
                break;
            case BW_25:
                sniprintf(bw_str, 12, "  BW   25");
                break;
            case BW_6_25:
                sniprintf(bw_str, 12, "  BW 6.25");
                break;
        }

        gfx_print(pos_2, layout.top_font, TEXT_ALIGN_LEFT,
                  color_white, bw_str);
    }
#ifdef CONFIG_M17
    else if (last_state.channel.mode == OPMODE_M17)
    {
        gfx_print(pos_2, layout.top_font, TEXT_ALIGN_LEFT,
                  color_white, "       ");

    }
#endif

#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 4)
#endif // CONFIG_UI_NO_KEYBOARD
    gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER,
              yellow_fab413, "5");

    char mode_str[12] = "";
    switch(last_state.channel.mode)
    {
        case OPMODE_FM:
            gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER, color_white, "         FM");
            break;
        case OPMODE_DMR:
            gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER, color_white, "          DMR");
            break;
#ifdef CONFIG_NXDN_RX
        case OPMODE_NXDN:
            gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER, color_white, "         NXDN");
            break;
#endif
#ifdef CONFIG_P25
        case OPMODE_P25:
            gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER, color_white, "          P25");
            break;
#endif
#ifdef CONFIG_YSF
        case OPMODE_YSF:
            gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER, color_white, "          YSF");
            break;
#endif
#ifdef CONFIG_DSTAR
        case OPMODE_DSTAR:
            gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER, color_white, "       D-STAR");
            break;
#endif
#ifdef CONFIG_M17
        case OPMODE_M17:
            gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER, color_white, "          M17");
            break;
#endif
#ifdef CONFIG_TETRA
        case OPMODE_TETRA:
            gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER, color_white, "          T");
            break;
#endif
    }

    gfx_print(pos_2, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, mode_str);

#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 5)
#endif // CONFIG_UI_NO_KEYBOARD
    gfx_print(pos_2, layout.top_font, TEXT_ALIGN_RIGHT,
              yellow_fab413, "6        ");

    // Compute x.y format for TX power avoiding to pull in floating point math.
    // Remember that power is expressed in mW!
    unsigned int power_int = (last_state.channel.power / 1000);
    unsigned int power_dec = (last_state.channel.power % 1000) / 100;

    if (power_dec == 0)
    {
        // Print power output as an integer without a decimal (i.e "5W")
        gfx_print(pos_2, layout.top_font, TEXT_ALIGN_RIGHT,
                  color_white, "%dW", power_int);
    }
    else
    {
        // Smaller font to fit larger strings on screen (i.e "2.5W")
        gfx_print(pos_2, layout.top_font - 1, TEXT_ALIGN_RIGHT,
                  color_white, "%d.%dW", power_int, power_dec);
    }

    // Third row
#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 6)
#endif // CONFIG_UI_NO_KEYBOARD
    gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_LEFT,
              yellow_fab413, "7");
#ifdef CONFIG_SCREEN_BRIGHTNESS
    gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_LEFT,
              color_white, "  B-");
    gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_LEFT,
              color_white, "       %5d",
              state.settings.brightness);
#endif

#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 7)
#endif // CONFIG_UI_NO_KEYBOARD
    gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_CENTER,
              yellow_fab413, "8");
#ifdef CONFIG_SCREEN_BRIGHTNESS
    gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "        B+");
#endif

#if defined(CONFIG_UI_NO_KEYBOARD)
        if (ui_state->macro_menu_selected == 8)
#endif // CONFIG_UI_NO_KEYBOARD
    gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_RIGHT,
              yellow_fab413, "9        ");
    if( ui_state->input_locked == true )
        gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_RIGHT,
                  color_white, "Unlk");
    else
        gfx_print(layout.line3_large_pos, layout.top_font, TEXT_ALIGN_RIGHT,
                    color_white, "Lck");

    // Draw S-meter bar
    _ui_drawMainBottom();
    return true;
}

extern uint8_t uiZoneSelected;
extern uint16_t uiZoneChTotal;
extern int _ui_zoneReadCh(uint16_t idx, channel_t *ch);

static const char *_ui_zoneModeTag(uint8_t mode)
{
    switch (mode) {
        case OPMODE_FM:     return "FM";
        case OPMODE_DMR:    return "DMR";
        case OPMODE_M17:    return "M17";
        case OPMODE_TETRA:  return "TET";
        case OPMODE_NXDN:   return "NXD";
        case OPMODE_P25:    return "P25";
        case OPMODE_YSF:    return "YSF";
        case OPMODE_DSTAR:  return "DST";
        case OPMODE_POCSAG:   return "POC";
        case OPMODE_TETRAPOL: return "TPL";
        case OPMODE_AM:       return "AM";
        case OPMODE_AUTO:   return "AUT";
        default:            return "?";
    }
}

static int _ui_menuZonesEntry(char *buf, uint8_t max_len, uint8_t index)
{
    uint8_t cz = zones_count();
    size_t clz = 0;
#ifdef CONFIG_CHLIST
    clz = chlist_zoneCount();
#endif
    if (index == 0) {
        sniprintf(buf, max_len, "+ Nouvelle zone");
        return 0;
    }
    if (index == 1) {
        sniprintf(buf, max_len, "%sToutes",
                  (last_state.settings.activeZone == 0) ? "* " : "");
        return 0;
    }
    uint8_t pos = (uint8_t)(index - 2U);
    if (pos < cz) {
        const char *n = zones_getName(pos);
        bool act = (last_state.settings.activeZone == (uint8_t)(pos + 1U));
        sniprintf(buf, max_len, "%s%s (%u)", act ? "* " : "",
                  n ? n : "Zone", (unsigned)zones_channelCount(pos));
        return 0;
    }
    pos -= cz;
    if (pos < clz) {
#ifdef CONFIG_CHLIST
        const char *n = chlist_zoneName(pos);
        bool act = (last_state.settings.activeZone == (uint8_t)(cz + pos + 1U));
        sniprintf(buf, max_len, "%s%s [PC]", act ? "* " : "", n ? n : "Zone");
        return 0;
#endif
    }
    return -1;
}

void _ui_drawMenuZones(ui_state_t *ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "Zones (%u)", (unsigned)zones_count());
    _ui_drawMenuList(ui_state->menu_selected, _ui_menuZonesEntry);
}

static int _ui_zoneActionEntry(char *buf, uint8_t max_len, uint8_t index)
{
    uint8_t cz = zones_count();
    bool isCustom = (uiZoneSelected < cz);
    switch (index) {
        case 0: sniprintf(buf, max_len, "Activer zone"); return 0;
        case 1: sniprintf(buf, max_len, "Scanner zone"); return 0;
        case 2:
            if (!isCustom) return -1;
            sniprintf(buf, max_len, "Canaux (%u)",
                      (unsigned)zones_channelCount(uiZoneSelected));
            return 0;
        case 3:
            if (!isCustom) return -1;
            sniprintf(buf, max_len, "Renommer");
            return 0;
        case 4:
            if (!isCustom) return -1;
            sniprintf(buf, max_len, "Supprimer");
            return 0;
        default: return -1;
    }
}

void _ui_drawZoneAction(ui_state_t *ui_state)
{
    uint8_t cz = zones_count();
    const char *title = (uiZoneSelected < cz)
        ? zones_getName(uiZoneSelected)
        :
#ifdef CONFIG_CHLIST
        chlist_zoneName((size_t)(uiZoneSelected - cz));
#else
        "Zone";
#endif
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "%s", title ? title : "Zone");
    _ui_drawMenuList(ui_state->menu_selected, _ui_zoneActionEntry);
}

static int _ui_zoneChannelsEntry(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= uiZoneChTotal)
        return -1;
    channel_t ch;
    if (_ui_zoneReadCh(index, &ch) < 0)
        return -1;
    bool inZ = zones_hasChannel(uiZoneSelected, index);
    sniprintf(buf, max_len, "%s[%s] %s",
              inZ ? "[X]" : "[ ]", _ui_zoneModeTag(ch.mode), ch.name);
    return 0;
}

void _ui_drawZoneChannels(ui_state_t *ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "Canaux (%u)",
              (unsigned)zones_channelCount(uiZoneSelected));
    _ui_drawMenuList(ui_state->menu_selected, _ui_zoneChannelsEntry);
}

void _ui_drawZoneName(ui_state_t *ui_state)
{
    static const color_t muted = { 150, 150, 150, 255 };
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "Nom de zone");
    uint16_t rw = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
    uint16_t rh = (CONFIG_SCREEN_HEIGHT - (layout.top_h + layout.bottom_h)) / 2;
    point_t org = { (CONFIG_SCREEN_WIDTH - rw) / 2,
                    (CONFIG_SCREEN_HEIGHT - rh) / 2 };
    gfx_drawRect(org, rw, rh, color_white, false);
    gfx_print(layout.line3_pos, layout.input_font, TEXT_ALIGN_CENTER,
              color_white, "%s_", ui_state->new_callsign);
    point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 2) };
    gfx_print(hint, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, muted,
              "OK:Valider  ESC:Annuler");
}

/* ---------- Menu > Reglages > AM Avia (Squelch + Bande passante) ---------- */
static const char *const amLabItems[AM_LAB_NUM] = {
    "Squelch",
    "Bande pass.",
};

static int _ui_amLabEntry(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= AM_LAB_NUM)
        return -1;
    sniprintf(buf, max_len, "%s", amLabItems[index]);
    return 0;
}

static int _ui_amLabValue(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= AM_LAB_NUM)
        return -1;
    const struct radioAmTune *at = radio_amTuneGet();
    static const char *const rfNames[5] = { "6.25k", "8.33k", "12.5k", "18k", "25k" };
    switch (index) {
        case AM_SQUELCH:
            if (last_state.settings.sqlLevel == 0u)
                sniprintf(buf, max_len, "S0 (Ouv.)");
            else
                sniprintf(buf, max_len, "S%u %ddB",
                          (unsigned)last_state.settings.sqlLevel,
                          (int)sql_amLevelToDbm(last_state.settings.sqlLevel));
            break;
        case AM_RF_FILT:
            sniprintf(buf, max_len, "%s", rfNames[at->rfFilter % 5u]);
            break;
        default:
            buf[0] = '\0';
            break;
    }
    return 0;
}

void _ui_drawSettingsAmLab(ui_state_t *ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "AM Avia (%ddBm)", (int)rtx_getRssi());
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_amLabEntry, _ui_amLabValue);
}

/* ---------- Menu > Reglages > Touches # (# + 1..9 programmables) ---------- */
static int _ui_hashKeyEntry(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= 9u)
        return -1;
    sniprintf(buf, max_len, "Touche # + %u", (unsigned)(index + 1u));
    return 0;
}

static int _ui_hashKeyValue(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= 9u)
        return -1;
    uint8_t act = settings_getHashKey(&last_state.settings, index);
    sniprintf(buf, max_len, "%s", _ui_hashKeyName(act));
    return 0;
}

void _ui_drawSettingsHashKeys(ui_state_t *ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "Touches # + 1..9");
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_hashKeyEntry, _ui_hashKeyValue);
}

#ifdef CONFIG_POCSAG
/* ---------- Menu > Reglages > POCSAG (7 reglages) ---------- */
static const char *const pocsagMenuItems[POC_NUM] = {
    "Vitesse",
    "Filtre",
    "Polarite",
    "Format",
    "Filtre RIC",
    "Messages",
    "Effacer hist.",
};

static int _ui_pocsagSetEntry(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= POC_NUM)
        return -1;
    sniprintf(buf, max_len, "%s", pocsagMenuItems[index]);
    return 0;
}

static int _ui_pocsagSetValue(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= POC_NUM)
        return -1;
    pocsagStatus_t pst;
    pocsag_getStatus(&pst);
    static const char *const bNames[4] = { "Auto", "512", "1200", "2400" };
    static const char *const pNames[3] = { "Auto", "Norm", "Inv" };
    static const char *const fNames[3] = { "Auto", "Alpha", "Num" };
    switch (index) {
        case POC_BAUD:       sniprintf(buf, max_len, "%s", bNames[pst.baudMode & 3u]); break;
        case POC_CLEAR_ONLY: sniprintf(buf, max_len, "%s", pst.clearOnly ? "Clairs" : "Tous"); break;
        case POC_POLARITY:   sniprintf(buf, max_len, "%s", pNames[pst.polMode % 3u]); break;
        case POC_FORMAT:     sniprintf(buf, max_len, "%s", fNames[pst.fmtMode % 3u]); break;
        case POC_RIC:
            if (pst.filterRic == 0U)
                sniprintf(buf, max_len, "Tous");
            else
                sniprintf(buf, max_len, "%lu", (unsigned long)pst.filterRic);
            break;
        case POC_MESSAGES:   sniprintf(buf, max_len, "%u", (unsigned)pocsag_getCount()); break;
        case POC_CLEAR_HIST: sniprintf(buf, max_len, "OK"); break;
        default:             buf[0] = '\0'; break;
    }
    return 0;
}

void _ui_drawSettingsPocsag(ui_state_t *ui_state)
{
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "POCSAG (%u)", (unsigned)pocsag_getCount());
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_pocsagSetEntry, _ui_pocsagSetValue);
}
#endif

#ifdef CONFIG_TETRAPOL
/* ---------- Menu > Reglages > TETRAPOL (6 reglages) ---------- */
static const char *const tetrapolMenuItems[TP_NUM] = {
    "Suivi CCH->TCH",
    "Ignorer chif.",
    "Plan freq",
    "Gain RF",
    "Historique",
    "Effacer hist.",
};

static int _ui_tetrapolSetEntry(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= TP_NUM)
        return -1;
    sniprintf(buf, max_len, "%s", tetrapolMenuItems[index]);
    return 0;
}

static int _ui_tetrapolSetValue(char *buf, uint8_t max_len, uint8_t index)
{
    if (index >= TP_NUM)
        return -1;
    tetrapolStatus_t tps;
    tetrapol_getStatus(&tps);
    static const char *const planNames[TETRAPOL_PLAN_COUNT] = {
        "INPT 10k", "UHF 12.5k", "400 12.5k"
    };
    static const char *const gainNames[6] = {
        "Auto", "Auto+6dB", "Fixe Max", "Fixe+6dB", "Fixe 0dB", "Fixe-12dB"
    };
    switch (index) {
        case TP_FOLLOW:     sniprintf(buf, max_len, "%s", tps.followEn ? "Oui" : "Non"); break;
        case TP_SKIP_ENC:   sniprintf(buf, max_len, "%s", tps.skipEnc ? "Oui" : "Non"); break;
        case TP_BAND_PLAN:  sniprintf(buf, max_len, "%s", planNames[tps.bandPlan % TETRAPOL_PLAN_COUNT]); break;
        case TP_RF_GAIN:    sniprintf(buf, max_len, "%s", gainNames[radio_tetrapolRfGainGet() % 6u]); break;
        case TP_HISTORY:    sniprintf(buf, max_len, "%u", (unsigned)(tps.historyCount + tps.nNeighbours)); break;
        case TP_CLEAR_HIST: sniprintf(buf, max_len, "OK"); break;
        default:            buf[0] = '\0'; break;
    }
    return 0;
}

void _ui_drawSettingsTetrapol(ui_state_t *ui_state)
{
    tetrapolStatus_t tps;
    tetrapol_getStatus(&tps);
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              color_white, "TPL %s (%ddBm)", tps.synced ? "SYNC" : "RX",
              (int)rtx_getRssi());
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected,
                          _ui_tetrapolSetEntry, _ui_tetrapolSetValue);
}
#endif
