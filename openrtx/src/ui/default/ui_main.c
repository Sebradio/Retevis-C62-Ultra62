/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/platform.h"
#include "interfaces/cps_io.h"
#include "interfaces/delays.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include "ui/ui_default.h"
#include <string.h>
#include "ui/ui_strings.h"
#include "core/zones.h"
#include "core/utils.h"
#include "ui/utils.h"
#include "rtx/rtx.h"
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#endif
#ifdef CONFIG_DMR_RX
#include "protocols/DMR/DmrStatus.h"
#endif
#ifdef CONFIG_NXDN_RX
#include "protocols/NXDN/NxdnStatus.h"
#endif
#ifdef CONFIG_P25
#include "protocols/P25/P25Status.h"
#endif
#ifdef CONFIG_YSF
#include "protocols/YSF/YsfStatus.h"
#endif

/* Room left on the top bar between its left part (status, lock) and its
 * right part (signal, battery), set by _ui_drawMainTop() */
static uint16_t topFreeLeft, topFreeRight = CONFIG_SCREEN_WIDTH;

#ifdef CONFIG_TETRA
#include "protocols/TETRA/TetraIds.h"
#include "protocols/TETRA/TetraRoam.h"
#include "protocols/TETRA/TetraActivity.h"
#include "protocols/TETRA/TetraStatus.h"
#include "protocols/TETRA/TetraCallRec.h"
#include "protocols/TETRA/TetraSpeech.h"
#ifdef CONFIG_TETRA_CALLREC
#include "protocols/TETRA/TetraCallStore.h"
#endif

/* An SDS text stays on the main screen this long */
#define TETRA_SDS_SHOW_MS 30000
/* After a move to another cell, its location is highlighted this long */
#define TETRA_CELL_SHOW_MS 5000

/* Colours of the TETRA screens */
static const color_t tetraGroup = { 90, 200, 255, 255 };   /* Sky blue */
static const color_t tetraPlace = { 110, 220, 110, 255 };  /* Green */
static const color_t tetraStation = { 255, 255, 255, 255 }; /* White */
static const color_t tetraVoice = { 60, 255, 120, 255 };   /* Bright green */
static const color_t tetraTalk = { 255, 191, 0, 255 };     /* Amber */
static const color_t tetraMuted = { 150, 150, 150, 255 };  /* Grey */
static const color_t tetraWarn = { 255, 150, 30, 255 };    /* Orange */
static const color_t tetraText = { 255, 230, 140, 255 };   /* Light yellow */

/* The meter: a traffic light */
static const color_t tetraGood = { 60, 230, 90, 255 };
static const color_t tetraFair = { 250, 200, 40, 255 };
static const color_t tetraPoor = { 240, 60, 50, 255 };

/**
 * Traffic light colour of a reading: green from good, yellow from fair,
 * red below.
 */
static color_t _ui_tetraTraffic(unsigned value, unsigned good, unsigned fair)
{
    if (value >= good)
        return tetraGood;
    if (value >= fair)
        return tetraFair;
    return tetraPoor;
}

/* On the red alarm screen everything is white */
static bool tetraAlarmScreen;

static color_t _ui_tetraColor(color_t c)
{
    if (tetraAlarmScreen)
        return color_white;
    return c;
}

/**
 * Width of a text in pixels. gfx_getTextWidth() stops counting at the
 * screen width, so a text a little too wide would seem to fit: measure it
 * a few letters at a time.
 */
static uint16_t _ui_tetraTextWidth(fontSize_t font, const char *text)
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
 * An SSI as text: its name from the built-in list, else the number after
 * a prefix.
 *
 * @return false if the SSI is not known (0).
 */
static bool _ui_tetraSsiText(char *buf, size_t len, const char *prefix,
                             uint32_t ssi)
{
    if (ssi == 0)
        return false;
    if (!tetraIds_nameOf(ssi, buf, len))
        snprintf(buf, len, "%s%lu", prefix, (unsigned long)ssi);
    return true;
}

/**
 * Draw a radio mast sending a signal, as a symbol of the line font, at the
 * left of a line: a tower, a dot at its top and two arcs on either side.
 */
static void _ui_tetraDrawTower(point_t pos, color_t color)
{
    static const char *const tower[] = {
        ".#.........#.",
        "#..#.....#..#",
        "#.#..###..#.#",
        "#.#..###..#.#",
        "#..#..#..#..#",
        ".#....#....#.",
        ".....#.#.....",
        ".....#.#.....",
        "....#####....",
        "....#...#....",
        "...#.....#...",
        "...#.....#...",
        "..#.......#..",
    };
    const size_t rows = sizeof(tower) / sizeof(tower[0]);

    for (size_t y = 0; y < rows; y++) {
        for (size_t x = 0; tower[y][x] != '\0'; x++) {
            if (tower[y][x] != '#')
                continue;
            point_t px = { (uint16_t)(pos.x + x),
                           (uint16_t)(pos.y - rows + 1 + y) };
            gfx_setPixel(px, color);
        }
    }
}

/**
 * Draw a loudspeaker, as a symbol of the line font, at the left of a line.
 */
static void _ui_tetraDrawSpeaker(point_t pos, fontSize_t font, color_t color)
{
    int16_t cy = pos.y - gfx_getFontHeight(font) / 2;
    int16_t x = pos.x;

    point_t body = { (uint16_t)x, (uint16_t)(cy - 2) };
    gfx_drawRect(body, 3, 5, color, true);
    for (int i = 0; i < 4; i++) {
        point_t a = { (uint16_t)(x + 3 + i), (uint16_t)(cy - 2 - i) };
        point_t b = { (uint16_t)(x + 3 + i), (uint16_t)(cy + 2 + i) };
        gfx_drawLine(a, b, color);
    }
    // Two sound waves
    for (int w = 0; w < 2; w++) {
        int16_t wx = x + 9 + 3 * w;
        int16_t r = 2 + 2 * w;
        point_t a = { (uint16_t)wx, (uint16_t)(cy - r) };
        point_t b = { (uint16_t)wx, (uint16_t)(cy + r) };
        gfx_drawLine(a, b, color);
        point_t ta = { (uint16_t)(wx - 1), (uint16_t)(cy - r - 1) };
        point_t ba = { (uint16_t)(wx - 1), (uint16_t)(cy + r + 1) };
        gfx_setPixel(ta, color);
        gfx_setPixel(ba, color);
    }
}

/**
 * Print two pieces of text centred together on a line, each in its colour.
 */
static void _ui_print2(point_t pos, fontSize_t font, const char *a,
                       color_t ca, const char *b, color_t cb)
{
    uint16_t wa = _ui_tetraTextWidth(font, a);
    uint16_t wb = _ui_tetraTextWidth(font, b);
    int x = ((int)CONFIG_SCREEN_WIDTH - wa - wb) / 2;

    pos.x = (uint16_t)(x < 0 ? 0 : x);
    gfx_print(pos, font, TEXT_ALIGN_LEFT, _ui_tetraColor(ca), "%s", a);
    pos.x += wa;
    gfx_print(pos, font, TEXT_ALIGN_LEFT, _ui_tetraColor(cb), "%s", b);
}

/**
 * Check whether a TETRA call takes over the main screen.
 */
static bool _ui_tetraCallShown(const struct tetraStatus *ts)
{
    return ts->sync && ts->call;
}

/* Line 1 in VFO mode: signal figures instead of the last call heard */
static bool tetraShowSignal;

/**
 * Switch line 1 between the last call heard and the signal figures.
 */
void _ui_tetraToggleLine1(void)
{
    tetraShowSignal = !tetraShowSignal;
}

/**
 * Format a time since, e.g. 45s, 12m, 3h.
 */
static void _ui_tetraAge(char *buf, size_t len, long long ms)
{
    long long s = ms / 1000;

    if (s < 60)
        snprintf(buf, len, "%llds", s);
    else if (s < 3600)
        snprintf(buf, len, "%lldm", s / 60);
    else
        snprintf(buf, len, "%lldh", s / 3600);
}

/**
 * Print "prefix name suffix" into out, shortening the name until the text
 * fits a width in pixels.
 */
static void _ui_tetraFit(char *out, size_t len, fontSize_t font,
                         uint16_t width, const char *prefix, const char *name,
                         const char *suffix)
{
    int n = (int)strlen(name);

    for (;;) {
        snprintf(out, len, "%s%.*s%s", prefix, n, name, suffix);
        if (n == 0 || _ui_tetraTextWidth(font, out) <= width)
            return;
        n--;
        while (n > 0 && name[n - 1] == ' ')
            n--;
    }
}

/**
 * Print "prefix name" in the top bar, in a small font: centred on the
 * screen, or as near the centre as the parts of the bar leave room for.
 * Short of room the prefix goes ("TG ", "Hold ": the colour tells),
 * then the name is shortened.
 */
static void _ui_tetraTopText(const char *prefix, const char *name,
                             color_t color)
{
    uint16_t room = (topFreeRight > topFreeLeft + 4)
                  ? topFreeRight - topFreeLeft - 4 : 0;
    point_t pos = { 0, layout.top_pos.y - 2 };
    char text[40];

    _ui_tetraFit(text, sizeof(text), FONT_SIZE_6PT, room, prefix, name, "");
    if (strlen(text) < strlen(prefix) + strlen(name))
        _ui_tetraFit(text, sizeof(text), FONT_SIZE_6PT, room, "", name, "");
    uint16_t w = gfx_getTextWidth(FONT_SIZE_6PT, text);
    /* Centred on the screen, moved only as far as the battery or the
     * lock needs */
    int x = ((int)CONFIG_SCREEN_WIDTH - w) / 2;
    if (x + w > (int)topFreeRight - 5)
        x = (int)topFreeRight - 5 - w;
    if (x < (int)topFreeLeft + 2)
        x = (int)topFreeLeft + 2;
    pos.x = (uint16_t)x;
    gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, color, "%s", text);
}

/**
 * Name of a talkgroup or radio from the built-in list, or its number.
 */
static void _ui_tetraSsiName(char *buf, size_t len, uint32_t ssi, bool group)
{
    if (!tetraIds_nameOf(ssi, buf, len))
        snprintf(buf, len, "%s%lu", group ? "G " : "", (unsigned long)ssi);
}

/**
 * Name of a cell: the name of its location area from the built-in list,
 * else the channel of the list on its main carrier if there is only one
 * (without a trailing carrier number), else the location area.
 */
static void _ui_tetraCellName(uint16_t laNum, uint32_t dlFreq, char *buf,
                              size_t len)
{
    const char *la = tetraIds_laName(laNum);

    if (la != NULL) {
        snprintf(buf, len, "%s", la);
        return;
    }

    channel_t ch;
    unsigned matches = 0;
    for (uint16_t i = 0; cps_readChannel(&ch, i) == 0; i++) {
        if (ch.mode != OPMODE_TETRA || ch.rx_frequency != dlFreq)
            continue;
        if (matches++ == 0)
            snprintf(buf, len, "%s", ch.name);
    }

    if (matches == 1) {
        size_t n = strlen(buf);
        if (n > 2 && buf[n - 2] == ' ' && buf[n - 1] >= '0' && buf[n - 1] <= '9')
            buf[n - 2] = '\0';
        return;
    }

    snprintf(buf, len, "LA %u", laNum);
}

/**
 * @return true if an identity was called as a group, in the current call
 * or a recent one.
 */
static bool _ui_tetraIsGroup(uint32_t ssi)
{
    struct tetraStatus ts;
    tetra_getStatus(&ts);

    if (ts.call && ts.callDst == ssi)
        return ts.callGroup;
    for (uint8_t i = 0; i < ts.recent.count; i++) {
        if (ts.recent.entry[i].dst == ssi)
            return ts.recent.entry[i].group;
    }
    return false;
}

/**
 * TETRA direct mode: how the channel is relayed, and the network.
 */
static void _ui_formatDmo(char *buf, size_t len, const struct tetraStatus *ts)
{
    static const char *const relays[] = { "Direct", "Repeater", "Gateway",
                                          "Rep/Gate" };
    if (ts->relay == 0)
        snprintf(buf, len, "DMO %s", relays[0]);
    else
        snprintf(buf, len, "%s %u", relays[ts->relay & 3], ts->relayAddr);
}

/**
 * Where the radio is: the name of the current cell, or the network before
 * the cell is known; in direct mode, how the channel is relayed.
 */
static void _ui_tetraLocation(const struct tetraStatus *ts, char *buf,
                              size_t len)
{
    if (ts->dmo)
        _ui_formatDmo(buf, len, ts);
    else if (ts->sysinfo)
        _ui_tetraCellName(ts->la, ts->dlFreq, buf, len);
    else
        snprintf(buf, len, "%u-%u", ts->mcc, ts->mnc);
}

/**
 * Name of the channel on a frequency: the selected channel, else the first
 * of the list.
 *
 * @return false if there is none.
 */
static bool _ui_tetraChannelName(uint32_t freq, char *buf, size_t len)
{
    channel_t ch;

    // Channels can share a frequency: the selected one first
    if (last_state.channel.rx_frequency == freq
        && last_state.channel.name[0] != '\0') {
        snprintf(buf, len, "%s", last_state.channel.name);
        return true;
    }

    for (uint16_t i = 0; cps_readChannel(&ch, i) == 0; i++) {
        if (ch.rx_frequency == freq) {
            snprintf(buf, len, "%s", ch.name);
            return true;
        }
    }
    return false;
}

/**
 * Draw a right arrow, like a letter of a font of the given height, from
 * the left end of its baseline.
 *
 * @return its width.
 */
static uint16_t _ui_tetraDrawArrow(point_t pos, uint8_t height, color_t color)
{
    uint16_t size = height * 2 / 3;
    uint16_t half = size / 2;
    int16_t mid = pos.y - (height * 2 / 5);

    for (int t = -1; t <= 1; t++) {
        point_t a = { pos.x, (uint16_t)(mid + t) };
        point_t b = { (uint16_t)(pos.x + size), (uint16_t)(mid + t) };
        gfx_drawLine(a, b, color);
        point_t tip = { (uint16_t)(pos.x + size + t), (uint16_t)mid };
        point_t up = { (uint16_t)(pos.x + size - half + t),
                       (uint16_t)(mid - half) };
        point_t down = { (uint16_t)(pos.x + size - half + t),
                         (uint16_t)(mid + half) };
        gfx_drawLine(up, tip, color);
        gfx_drawLine(down, tip, color);
    }
    return size + 2;
}

/**
 * Print a large line of text, centred: a prefix (or a right arrow if it is
 * NULL), then the text, each in its colour, in the largest font up to the
 * given one that fits between the line symbols on either side.
 */
static void _ui_tetraBigLine(point_t pos, fontSize_t largest,
                             const char *prefix, color_t cp,
                             const char *text, color_t ct)
{
    static const fontSize_t fonts[] = { FONT_SIZE_16PT, FONT_SIZE_12PT,
                                        FONT_SIZE_10PT, FONT_SIZE_8PT };
    uint16_t room = CONFIG_SCREEN_WIDTH - 2 * (layout.horizontal_pad
                                               + gfx_getFontHeight(layout.line2_font)
                                               + 2);
    fontSize_t font = FONT_SIZE_8PT;
    uint16_t wp = 0, wt = 0;
    uint8_t height = 0;

    for (size_t i = 0; i < sizeof(fonts) / sizeof(fonts[0]); i++) {
        if (fonts[i] > largest)
            continue;
        font = fonts[i];
        height = gfx_getFontHeight(font);
        wp = (prefix != NULL) ? _ui_tetraTextWidth(font, prefix)
                              : height * 2 / 3 + 2
                                    + _ui_tetraTextWidth(font, " ");
        wt = _ui_tetraTextWidth(font, text);
        if (wp + wt <= room)
            break;
    }

    int x = ((int)CONFIG_SCREEN_WIDTH - wp - wt) / 2;
    pos.x = (uint16_t)(x < 0 ? 0 : x);
    if (prefix != NULL)
        gfx_print(pos, font, TEXT_ALIGN_LEFT, _ui_tetraColor(cp), "%s",
                  prefix);
    else
        _ui_tetraDrawArrow(pos, height, _ui_tetraColor(cp));
    pos.x += wp;
    gfx_print(pos, font, TEXT_ALIGN_LEFT, _ui_tetraColor(ct), "%s", text);
}

/**
 * TETRA main screen when no call is shown: the station large, with the
 * frequency, channel, previous station or channel being tried below it in
 * small grey text.
 *
 * @param memory: memory mode, where the channel number is shown.
 */
static void _ui_drawTetraIdle(const struct tetraStatus *ts, bool memory)
{
    point_t big = layout.line3_pos;
    point_t small = layout.line4_pos;
    char where[CPS_STR_SIZE], text[48], freqStr[16], channel[12] = "";
    uint32_t freq = (ts->tunedHz != 0) ? ts->tunedHz
                                       : last_state.channel.rx_frequency;

#if CONFIG_SCREEN_HEIGHT > 127
    big.y -= 6;
    small.y -= 3;
#endif

    snprintf(freqStr, sizeof(freqStr), "%lu.%05lu",
             (unsigned long)(freq / 1000000),
             (unsigned long)(freq % 1000000 / 10));
    if (memory)
        snprintf(channel, sizeof(channel), "Ch %u  ",
                 last_state.channel_number);
    uint16_t width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;

    if (!ts->sync) {
        // The channel being tried, with clear signal/sync diagnosis
        _ui_tetraBigLine(big, FONT_SIZE_16PT, "T ", tetraMuted,
                         ts->searching ? "scanning" : "searching",
                         ts->searching ? tetraWarn : tetraMuted);
        if (ts->searching) {
            if (_ui_tetraChannelName(freq, where, sizeof(where)))
                _ui_tetraFit(text, sizeof(text), layout.line4_font, width, "",
                             where, "");
            else
                snprintf(text, sizeof(text), "%s%s", channel, freqStr);
        } else if (last_state.rssi <= -115) {
            snprintf(text, sizeof(text), "No signal (%ld dBm)",
                     (long)last_state.rssi);
        } else if (ts->phaseErr > 0 && ts->phaseErr < 100) {
            snprintf(text, sizeof(text), "Syncing (err %u%%)",
                     (unsigned)ts->phaseErr);
        } else {
            snprintf(text, sizeof(text), "Signal %ld dBm, no TETRA",
                     (long)last_state.rssi);
        }
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, tetraMuted,
                  "%s", text);
        return;
    }

    _ui_tetraDrawTower(big, tetraPlace);

    /* Direct mode: no cell; how the channel is relayed, and its address */
    if (ts->dmo) {
        _ui_formatDmo(text, sizeof(text), ts);
        _ui_tetraBigLine(big, FONT_SIZE_16PT, "T ", tetraMuted, text,
                         tetraStation);
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, tetraMuted,
                  "%s%s", channel, freqStr);
        return;
    }

    if (!ts->sysinfo) {
        snprintf(text, sizeof(text), "%u-%u CC %u", ts->mcc, ts->mnc,
                 ts->colourCode);
        _ui_tetraBigLine(big, FONT_SIZE_16PT, "T ", tetraMuted, text,
                         tetraStation);
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, tetraMuted,
                  "%s%s", channel, freqStr);
        return;
    }

    // Just moved to another cell: an arrow to it, highlighted, and where
    // from
    bool moved = (ts->cellChanged != 0)
              && (getTick() - ts->cellChanged < TETRA_CELL_SHOW_MS);

    _ui_tetraLocation(ts, where, sizeof(where));
    if (moved) {
        _ui_tetraBigLine(big, FONT_SIZE_16PT, NULL, tetraVoice, where, tetraVoice);
        char prev[CPS_STR_SIZE];
        _ui_tetraCellName(ts->prevLa, ts->prevDlFreq, prev, sizeof(prev));
        if (ts->prevDlFreq != 0)
            _ui_tetraFit(text, sizeof(text), layout.line4_font, width,
                         "from ", prev, "");
        else
            snprintf(text, sizeof(text), "%s%s", channel, freqStr);
    } else {
        _ui_tetraBigLine(big, FONT_SIZE_16PT, "T ", tetraMuted, where,
                         tetraStation);
        snprintf(text, sizeof(text), "%s%s", channel, freqStr);
    }

    // Looking for a better signal (long 0), still on this cell meanwhile
    if (ts->searching && !moved) {
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, tetraWarn,
                  "scanning");
        return;
    }

    gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, tetraMuted,
              "%s", text);

    if (ts->airEncryption) {
        static uint32_t lastEncFreq;
        static uint16_t lastEncLa;
        if ((ts->dlFreq != lastEncFreq) || (ts->la != lastEncLa)) {
            lastEncFreq = ts->dlFreq;
            lastEncLa = ts->la;
            ui_toast("Cell encrypted (no audio)", 3000, UI_TOAST_WARN);
        }
        gfx_print(small, layout.line4_font, TEXT_ALIGN_RIGHT, tetraWarn,
                  "ENC");
    }
}

/**
 * TETRA cell or call information: from line 1 to line 4 during a call,
 * else the station large and the frequency below it.
 *
 * @param memory: memory mode, where the channel number is shown.
 */
static void _ui_drawTetraInfo(bool memory)
{
    struct tetraStatus ts;
    tetra_getStatus(&ts);

    if (_ui_tetraCallShown(&ts)) {
        /*
         * Four lines of call information: the called group large, then
         * who talks, where and for how long, kept clear of the meter
         */
        point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
        point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
        l1.y += 3;
        l2.y += 1;
        l3.y -= 1;
        l4.y -= 3;
#endif
        char text[32];

        // Called group or individual
        point_t sym = l1;
        sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
                  - gfx_getFontHeight(layout.line1_font)) / 2;
        gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT,
                       _ui_tetraColor(tetraGroup), SYMBOL_CALL_RECEIVED);
        if (!_ui_tetraSsiText(text, sizeof(text), ts.callGroup ? "G " : "",
                              ts.callDst))
            snprintf(text, sizeof(text), "%s-", ts.callGroup ? "G " : "");
        _ui_tetraBigLine(l1, FONT_SIZE_12PT, "", tetraGroup, text,
                         tetraGroup);

        // Talking party
        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       _ui_tetraColor(color_white), SYMBOL_CALL_MADE);
        if (_ui_tetraSsiText(text, sizeof(text), "", ts.talker))
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(color_white), "%s", text);
        else
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraMuted), "unknown");

        // Cell, and the traffic carrier the call was followed to, small
        char where[CPS_STR_SIZE];
        _ui_tetraLocation(&ts, where, sizeof(where));
        _ui_tetraDrawTower(l3, _ui_tetraColor(tetraPlace));
        if (ts.followHz != 0) {
            char carrier[16];
            snprintf(carrier, sizeof(carrier), " %lu.%04lu",
                     (unsigned long)(ts.followHz / 1000000),
                     (unsigned long)(ts.followHz % 1000000 / 100));
            // Centred if it can be, else from the right of the symbol
            uint16_t left = layout.horizontal_pad
                          + gfx_getFontHeight(layout.line3_font) + 4;
            uint16_t wc = _ui_tetraTextWidth(FONT_SIZE_6PT, carrier);
            _ui_tetraFit(text, sizeof(text), layout.line3_font,
                         CONFIG_SCREEN_WIDTH - left - layout.horizontal_pad
                             - wc,
                         "", where, "");
            uint16_t wt = _ui_tetraTextWidth(layout.line3_font, text);
            int x = ((int)CONFIG_SCREEN_WIDTH - wt - wc) / 2;
            point_t pos = { (uint16_t)(x < left ? left : x), l3.y };
            gfx_print(pos, layout.line3_font, TEXT_ALIGN_LEFT,
                      _ui_tetraColor(tetraStation), "%s", text);
            pos.x += wt;
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                      _ui_tetraColor(tetraMuted), "%s", carrier);
        } else {
            gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraStation), "%s", where);
        }

        // Call state
        if (ts.callEncrypted) {
            gfx_drawSymbol(l4, layout.line4_symbol_size, TEXT_ALIGN_LEFT,
                           _ui_tetraColor(tetraWarn), SYMBOL_LOCK);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraWarn), "Encrypted");
        } else if (ts.voice) {
            // Length of the current transmission
            long long talk = (getTick() - ts.txStart) / 1000;
            _ui_tetraDrawSpeaker(l4, layout.line4_font,
                                 _ui_tetraColor(tetraTalk));
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraTalk), "%lld:%02lld",
                      talk / 60, talk % 60);
        } else {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER,
                      _ui_tetraColor(tetraMuted), "Idle");
        }
        return;
    }

    _ui_drawTetraIdle(&ts, memory);
}

/**
 * TETRA line 1, when no call is shown: the last SDS, its sender named and
 * its text scrolling, else the last call heard or the demodulator figures.
 */
static void _ui_drawTetraLine1(ui_state_t *ui_state)
{
    struct tetraStatus ts;
    tetra_getStatus(&ts);

    if (_ui_tetraCallShown(&ts))
        return;

    long long now = getTick();
    if (ts.sdsSrc != 0 && now - ts.sdsTime < TETRA_SDS_SHOW_MS) {
        // Sender named as in the calls, held on the left, in white
        char sender[24], label[32];
        uint16_t width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
        _ui_tetraSsiName(sender, sizeof(sender), ts.sdsSrc, false);
        _ui_tetraFit(label, sizeof(label), layout.line1_font, width / 2, "",
                     sender, ":");
        uint16_t wl = _ui_tetraTextWidth(layout.line1_font, label)
                    + _ui_tetraTextWidth(layout.line1_font, " ");
        point_t pos = layout.line1_pos;
        gfx_print(pos, layout.line1_font, TEXT_ALIGN_LEFT, color_white, "%s",
                  label);

        // The text scrolls in yellow in the rest of the line: as many
        // letters as fit, about, then trimmed to fit
        char text[72], msg[32];
        uint16_t room = width - wl;
        size_t window = room / _ui_tetraTextWidth(layout.line1_font, "0");
        if (window > sizeof(msg) - 1)
            window = sizeof(msg) - 1;
        if (window < 1)
            window = 1;
        snprintf(text, sizeof(text), "%s   ", ts.sds);
        scrollTextPeek(text, msg, window + 1,
                       ui_state->m17_meta_text_scroll_position);
        if (now - ui_state->m17_meta_text_last_scroll_tick >= 100) {
            scrollTextAdvance(text, window + 1,
                              &ui_state->m17_meta_text_scroll_position);
            ui_state->m17_meta_text_last_scroll_tick = now;
        }
        size_t n = strlen(msg);
        while (n > 0 && _ui_tetraTextWidth(layout.line1_font, msg) > room)
            msg[--n] = '\0';
        pos.x += wl;
        gfx_print(pos, layout.line1_font, TEXT_ALIGN_LEFT, tetraText, "%s",
                  msg);
        return;
    }

    ui_state->m17_meta_text_scroll_position = 0;

    // The last call heard (Settings > TETRA > Last call), unless switched
    // to the signal figures
    if (!tetraShowSignal && last_state.settings.tetraLastCallOff)
        return;
    if (!tetraShowSignal && ts.recent.count > 0) {
        const struct tetraCallEntry *e = &ts.recent.entry[0];
        uint32_t ssi = (e->dst != 0) ? e->dst : e->src;
        char name[24], age[16], suffix[24];
        _ui_tetraSsiName(name, sizeof(name), ssi, (e->dst != 0) && e->group);
        _ui_tetraAge(age, sizeof(age), now - e->time);
        snprintf(suffix, sizeof(suffix), " %s ago", age);

        uint16_t width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
        uint16_t ws = _ui_tetraTextWidth(layout.line1_font, suffix);
        uint16_t wn = _ui_tetraTextWidth(layout.line1_font, name);
        if (wn + ws <= width) {
            // The name in the talkgroup colour, the age in grey, centred
            _ui_print2(layout.line1_pos, layout.line1_font, name, tetraGroup,
                       suffix, tetraMuted);
            return;
        }

        // Too long: the age held on the right, the name scrolling in the
        // rest of the line, from the start again for another call
        static uint32_t scrollSsi;
        static size_t scrollPos;
        static long long scrollTick;
        if (ssi != scrollSsi) {
            scrollSsi = ssi;
            scrollPos = 0;
            scrollTick = now;
        }
        uint16_t room = width - ws;
        // As many letters as fit, by the name's own average letter width
        size_t window = (size_t)room * strlen(name) / wn;
        char shown[24];
        if (window > sizeof(shown) - 1)
            window = sizeof(shown) - 1;
        if (window < 1)
            window = 1;
        scrollTextPeek(name, shown, window + 1, scrollPos);
        if (now - scrollTick >= 250) {
            scrollTextAdvance(name, window + 1, &scrollPos);
            scrollTick = now;
        }
        size_t n = strlen(shown);
        while (n > 0 && _ui_tetraTextWidth(layout.line1_font, shown) > room)
            shown[--n] = '\0';

        point_t pos = layout.line1_pos;
        pos.x = layout.horizontal_pad;
        gfx_print(pos, layout.line1_font, TEXT_ALIGN_LEFT,
                  _ui_tetraColor(tetraGroup), "%s", shown);
        pos.x = layout.horizontal_pad + width - ws;
        gfx_print(pos, layout.line1_font, TEXT_ALIGN_LEFT,
                  _ui_tetraColor(tetraMuted), "%s", suffix);
        return;
    }

    /*
     * Phase error, carrier offset, lost sample blocks, resyncs: shortened
     * until it fits, as the counters grow (gfx_print() does not clip)
     */
    char demod[4][40];
    snprintf(demod[0], sizeof(demod[0]), "e%u%% %+dHz o%u r%u", ts.phaseErr,
             ts.carrierHz, ts.overruns, ts.resyncs);
    snprintf(demod[1], sizeof(demod[1]), "e%u%% %+d o%u r%u", ts.phaseErr,
             ts.carrierHz, ts.overruns, ts.resyncs);
    snprintf(demod[2], sizeof(demod[2]), "e%u%% %+dHz", ts.phaseErr,
             ts.carrierHz);
    snprintf(demod[3], sizeof(demod[3]), "e%u%%", ts.phaseErr);
    size_t i = 0;
    while (i < 3
           && gfx_getTextWidth(layout.line1_font, demod[i])
                  > CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad)
        i++;
    gfx_print(layout.line1_pos, layout.line1_font, TEXT_ALIGN_CENTER,
              tetraMuted, "%s", demod[i]);
}

/**
 * TETRA main screen, in VFO or memory mode: the call, else line 1 and the
 * station.
 */
static void _ui_drawTetraMain(ui_state_t *ui_state, bool memory)
{
    _ui_drawTetraInfo(memory);
    _ui_drawTetraLine1(ui_state);
}

#ifdef CONFIG_TETRA_CALLREC
/** A day of the year as "Nov 19" */
static void _ui_tetraDate(char *buf, size_t len, uint16_t year, uint16_t day)
{
    static const char *names[12] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                     "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    static const uint8_t days[12] = { 31, 28, 31, 30, 31, 30,
                                      31, 31, 30, 31, 30, 31 };
    bool leap = (year % 4 == 0) && (year % 100 != 0 || year % 400 == 0);
    unsigned m = 0;

    while (m < 11) {
        unsigned d = days[m] + (m == 1 && leap);
        if (day < d)
            break;
        day -= d;
        m++;
    }
    snprintf(buf, len, "%s %u", names[m], day + 1);
}

/**
 * How long ago a saved call was heard, if it was today: from when it was
 * recorded if that was since power on, else from the network's clock.
 *
 * @return false if not known, or a day or more ago.
 */
static bool _ui_tetraSavedAge(char *buf, size_t len,
                              const struct callStoreInfo *ci)
{
    long long tick;
    long long s = -1;

    if (tetraCallRec_heardAt(ci->seq, &tick)) {
        s = (getTick() - tick) / 1000;
    } else if (ci->year != 0) {
        uint16_t year, day;
        uint32_t sec;
        bool local;
        if (tetraStatus_timeNow(&year, &day, &sec, &local)) {
            long long days = (long long)day - ci->dayOfYear;
            if (year == ci->year + 1)
                days += (ci->year % 4 == 0) ? 366 : 365;
            else if (year != ci->year)
                return false;
            s = days * 86400 + (long long)sec - ci->secOfDay;
        }
    }
    if (s < 0 || s >= 86400)
        return false;

    if (s < 60)
        snprintf(buf, len, "just now");
    else if (s < 3600)
        snprintf(buf, len, "%lld min ago", s / 60);
    else
        snprintf(buf, len, "%lld h ago", s / 3600);
    return true;
}

#endif

/**
 * Talk time: 0:45, 12:03, 1:02:03.
 */
static void _ui_activityTime(char *buf, size_t len, uint32_t ms)
{
    uint32_t s = ms / 1000;

    if (s < 3600)
        snprintf(buf, len, "%lu:%02lu", (unsigned long)(s / 60),
                 (unsigned long)(s % 60));
    else
        snprintf(buf, len, "%lu:%02lu:%02lu", (unsigned long)(s / 3600),
                 (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
}

/** Format HH:MM from network clock for a past event ageMs ago */
static bool _ui_tetraClockHm(char *buf, size_t len, long long ageMs)
{
    uint16_t yr, dy;
    uint32_t sec;
    bool loc;
    if ((ageMs < 0) || (ageMs >= 86400000LL)
        || !tetraStatus_timeNow(&yr, &dy, &sec, &loc))
        return false;
    int32_t s = ((int32_t)sec - (int32_t)(ageMs / 1000LL)) % 86400;
    if (s < 0)
        s += 86400;
    snprintf(buf, len, "%02lu:%02lu", (unsigned long)(s / 3600),
             (unsigned long)((s / 60) % 60));
    return true;
}

/** Calls and when last heard: "12 calls, 14:22" or "12 calls, 3m ago" */
static void _ui_activityLine(char *buf, size_t len,
                             const struct tetraActivityEntry *e,
                             long long now)
{
    char age[12], hm[8];

    if (e->talking) {
        snprintf(buf, len, "%u call%s, talking now", e->calls,
                 e->calls == 1 ? "" : "s");
        return;
    }
    if (_ui_tetraClockHm(hm, sizeof(hm), now - e->last)) {
        snprintf(buf, len, "%u call%s, %s", e->calls,
                 e->calls == 1 ? "" : "s", hm);
        return;
    }
    _ui_tetraAge(age, sizeof(age), now - e->last);
    snprintf(buf, len, "%u call%s, %s ago", e->calls,
             e->calls == 1 ? "" : "s", age);
}

/**
 * Activity: talkgroups and radios called since power on, the busiest
 * first, with their talk time. Menu > Activity.
 */
void _ui_drawTetraActivity(ui_state_t *ui_state)
{
    const uint16_t rowH = layout.menu_h + 9;
    uint8_t count = tetraStatus_activityCount();
    long long now = getTick();

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "Activity");
    if (count == 0) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "None yet");
        gfx_print(layout.line3_pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  tetraMuted, "calls heard since power on");
        return;
    }

    uint16_t rows = (CONFIG_SCREEN_HEIGHT - layout.line1_pos.y + layout.menu_h)
                  / rowH;
    if (rows == 0)
        rows = 1;
    if (ui_state->activity_sel >= count)
        ui_state->activity_sel = count - 1;
    uint8_t sel = ui_state->activity_sel;
    uint8_t first = (uint8_t)_ui_listFirst(sel, rows, count);
    point_t pos = layout.line1_pos;

    for (uint8_t n = first; n < count && n < first + rows; n++) {
        struct tetraActivityEntry e;
        if (!tetraStatus_activity(n, &e))
            break;
        bool selected = n == sel;
        color_t ink = selected ? color_black : color_white;
        color_t small = selected ? color_black
                      : e.talking ? tetraVoice
                                  : tetraMuted;
        char name[24], talk[12], fitted[32], line[40];

        if (selected) {
            point_t bar = { 0, (uint16_t)(pos.y - layout.menu_h + 3) };
            gfx_drawRect(bar, CONFIG_SCREEN_WIDTH, rowH, color_white, true);
        }

        _ui_activityTime(talk, sizeof(talk), e.talkMs);
        point_t right = { layout.horizontal_pad, pos.y };
        gfx_print(right, layout.menu_font, TEXT_ALIGN_RIGHT, ink, "%s", talk);
        uint16_t room = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad - 6
                      - _ui_tetraTextWidth(layout.menu_font, talk);
        point_t left = { layout.horizontal_pad, pos.y };
        bool ign = tetraIds_isIgnored(e.dst);
        bool sv = tetraIds_isSaved(e.dst);
        if (ign || sv) {
            const char *tag = ign ? "X " : "S ";
            color_t tc = selected ? color_black : (ign ? tetraPoor : tetraVoice);
            gfx_print(left, layout.menu_font, TEXT_ALIGN_LEFT, tc, "%s", tag);
            uint16_t tw = _ui_tetraTextWidth(layout.menu_font, tag);
            left.x += tw;
            room = (room > tw) ? (room - tw) : 0;
        }
        _ui_tetraSsiName(name, sizeof(name), e.dst, e.group);
        _ui_tetraFit(fitted, sizeof(fitted), layout.menu_font, room, "", name,
                     "");
        gfx_print(left, layout.menu_font, TEXT_ALIGN_LEFT, ink, "%s", fitted);

        _ui_activityLine(line, sizeof(line), &e, now);
        point_t sub = { layout.horizontal_pad, (uint16_t)(pos.y + 9) };
        gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, small, "%s", line);
        pos.y += rowH;
    }
}

/**
 * One talkgroup's activity: talk time, calls, transmissions, and a bar for
 * the talk time of each of the last 24 hours.
 */
void _ui_drawTetraActivityDetail(ui_state_t *ui_state)
{
    struct tetraActivityEntry e;
    char name[24], fitted[32], talk[12], line[40];
    uint16_t width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
    long long now = getTick();

    gfx_clearScreen();
    if (!tetraStatus_activity(ui_state->activity_sel, &e)) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "Gone");
        return;
    }

    _ui_tetraSsiName(name, sizeof(name), e.dst, e.group);
    const char *pfx = tetraIds_isIgnored(e.dst) ? "[X] "
                    : tetraIds_isSaved(e.dst)   ? "[S] "
                                                : "";
    _ui_tetraFit(fitted, sizeof(fitted), layout.top_font, width, pfx, name,
                 "");
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              tetraIds_isIgnored(e.dst) ? tetraPoor
              : e.group                 ? tetraGroup
                                        : color_white,
              "%s", fitted);

    point_t pos = { layout.horizontal_pad, layout.line1_pos.y };
    _ui_activityTime(talk, sizeof(talk), e.talkMs);
    gfx_print(pos, layout.menu_font, TEXT_ALIGN_LEFT, color_white,
              "Talk time %s", talk);

    pos.y += 11;
    snprintf(line, sizeof(line), "%u call%s, %u transmission%s", e.calls,
             e.calls == 1 ? "" : "s", e.talks, e.talks == 1 ? "" : "s");
    gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, tetraMuted, "%s", line);

    pos.y += 9;
    if (e.talking) {
        gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, tetraVoice,
                  "Talking now");
    } else {
        char age[12];
        _ui_tetraAge(age, sizeof(age), now - e.last);
        gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, tetraMuted,
                  "Last heard %s ago", age);
    }

    /* The last 24 hours, the oldest on the left, scaled to the busiest
     * hour, at least 5 minutes */
    uint16_t labelY = CONFIG_SCREEN_HEIGHT - 2;
    uint16_t base = labelY - 9;
    uint16_t top = pos.y + 6;
    uint16_t height = (base > top) ? base - top : 1;
    uint16_t barW = width / TETRA_ACTIVITY_HOURS;
    uint16_t left = layout.horizontal_pad
                  + (width - barW * TETRA_ACTIVITY_HOURS) / 2;
    uint16_t peak = 300;

    for (unsigned k = 0; k < TETRA_ACTIVITY_HOURS; k++)
        if (e.hourSec[k] > peak)
            peak = e.hourSec[k];

    point_t axis = { left, base };
    gfx_drawRect(axis, barW * TETRA_ACTIVITY_HOURS, 1, tetraMuted, true);
    for (unsigned k = 0; k < TETRA_ACTIVITY_HOURS; k++) {
        uint16_t sec = e.hourSec[k];
        if (sec == 0)
            continue;
        uint16_t h = (uint16_t)((uint32_t)sec * height / peak);
        if (h == 0)
            h = 1;
        point_t bar = { (uint16_t)(left + (TETRA_ACTIVITY_HOURS - 1 - k) * barW),
                        (uint16_t)(base - h) };
        gfx_drawRect(bar, barW > 1 ? barW - 1 : 1, h,
                     k == 0 ? tetraTalk : tetraGroup, true);
    }

    point_t l = { left, labelY };
    gfx_print(l, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, tetraMuted, "24h");
    point_t r = { layout.horizontal_pad, labelY };
    gfx_print(r, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT, tetraMuted, "now");
    snprintf(line, sizeof(line), "*:ign #:save %u/%u",
             ui_state->activity_sel + 1, tetraStatus_activityCount());
    point_t c = { 0, labelY };
    gfx_print(c, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, tetraText, "%s", line);
}

/**
 * Messages (SDS) received, newest first: on each, the sender and how long
 * ago, then the start of the text. Menu > Messages.
 */
void _ui_drawTetraMessages(ui_state_t *ui_state)
{
    const uint16_t rowH = layout.menu_h + 9;
    uint8_t count = tetraStatus_messageCount();
    long long now = getTick();

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "Messages");
    if (count == 0) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "None yet");
        gfx_print(layout.line3_pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  tetraMuted, "text and status messages heard");
        return;
    }

    uint16_t rows = (CONFIG_SCREEN_HEIGHT - layout.line1_pos.y + layout.menu_h)
                  / rowH;
    if (rows == 0)
        rows = 1;
    uint8_t sel = ui_state->msg_sel;
    uint8_t first = (uint8_t)_ui_listFirst(sel, rows, count);
    point_t pos = layout.line1_pos;

    for (uint8_t n = first; n < count && n < first + rows; n++) {
        struct tetraMessage m;
        if (!tetraStatus_message(n, &m))
            break;
        bool selected = n == sel;
        color_t ink = selected ? color_black : color_white;
        color_t small = selected ? color_black : tetraMuted;
        char name[24], age[12], fitted[32];

        if (selected) {
            point_t bar = { 0, (uint16_t)(pos.y - layout.menu_h + 3) };
            gfx_drawRect(bar, CONFIG_SCREEN_WIDTH, rowH, color_white, true);
        }

        _ui_tetraAge(age, sizeof(age), now - m.time);
        point_t right = { layout.horizontal_pad, pos.y };
        gfx_print(right, layout.menu_font, TEXT_ALIGN_RIGHT, small, "%s", age);
        uint16_t room = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad - 6
                      - _ui_tetraTextWidth(layout.menu_font, age);
        _ui_tetraSsiName(name, sizeof(name), m.src, false);
        _ui_tetraFit(fitted, sizeof(fitted), layout.menu_font, room, "", name,
                     "");
        point_t left = { layout.horizontal_pad, pos.y };
        gfx_print(left, layout.menu_font, TEXT_ALIGN_LEFT, ink, "%s", fitted);

        point_t sub = { layout.horizontal_pad, (uint16_t)(pos.y + 9) };
        _ui_tetraFit(fitted, sizeof(fitted), FONT_SIZE_6PT,
                     CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad, "",
                     m.text, "");
        gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, small, "%s", fitted);
        pos.y += rowH;
    }
}

/**
 * One message in full: from, to and when, then its text wrapped on as many
 * lines as it takes. Up / Down go to the next and previous ones.
 */
void _ui_drawTetraMessage(ui_state_t *ui_state)
{
    struct tetraMessage m;
    char name[24], to[24], age[12], line[128];
    uint16_t width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;

    gfx_clearScreen();
    if (!tetraStatus_message(ui_state->msg_sel, &m)) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "Gone");
        return;
    }

    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "Message %u/%u", ui_state->msg_sel + 1,
              tetraStatus_messageCount());

    _ui_tetraSsiName(name, sizeof(name), m.src, false);
    _ui_tetraSsiName(to, sizeof(to), m.dst, false);
    _ui_tetraAge(age, sizeof(age), getTick() - m.time);

    /* The sender, then to whom and when */
    point_t pos = layout.line1_pos;
    char fitted[48];
    _ui_tetraFit(fitted, sizeof(fitted), FONT_SIZE_8PT, width, "", name, "");
    gfx_print(pos, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, color_white, "%s", fitted);
    pos.y += 11;
    char tail[24];
    if (m.repeats > 0)
        snprintf(tail, sizeof(tail), ", %s ago, x%u", age, m.repeats + 1);
    else
        snprintf(tail, sizeof(tail), ", %s ago", age);
    _ui_tetraFit(fitted, sizeof(fitted), FONT_SIZE_6PT, width, "to ", to,
                 tail);
    gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, tetraMuted, "%s", fitted);

    /* The text, word wrapped */
    pos.y += 14;
    const char *t = m.text;
    while (*t != '\0' && pos.y < CONFIG_SCREEN_HEIGHT) {
        while (*t == ' ')
            t++;
        size_t n = strlen(t), fit = 0, lastSpace = 0;
        for (size_t i = 1; i <= n && i < sizeof(line); i++) {
            snprintf(line, sizeof(line), "%.*s", (int)i, t);
            if (_ui_tetraTextWidth(FONT_SIZE_8PT, line) > width)
                break;
            fit = i;
            if (t[i] == ' ' || t[i] == '\0')
                lastSpace = i;
        }
        if (fit == 0)
            break;
        size_t take = (fit < n && lastSpace > 0) ? lastSpace : fit;
        snprintf(line, sizeof(line), "%.*s", (int)take, t);
        gfx_print(pos, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, color_white, "%s",
                  line);
        t += take;
        pos.y += 12;
    }
}

/**
 * Recent calls, newest first.
 */
/* One list of the calls heard and saved, rebuilt when drawn */
#ifdef CONFIG_UI_CALLS_SECTION
static struct uiCall callList[UI_CALLS_MAX]
    __attribute__((section(CONFIG_UI_CALLS_SECTION)));
#else
static struct uiCall callList[UI_CALLS_MAX];
#endif

/* The mode whose calls are listed */
static uint8_t callsMode = OPMODE_TETRA;
#ifdef UI_CALL_HISTORY
/* In ui.c: the mode * (-1) or # (+1) goes to */
extern uint8_t _ui_historyNeighbour(uint8_t mode, int dir);
#endif

void _ui_callListMode(uint8_t mode)
{
    callsMode = mode;
}

uint8_t _ui_callListModeGet(void)
{
    return callsMode;
}

/** Calls of a mode other than TETRA: RAM recent (DMR/NXDN) + saved calls */
static uint16_t _ui_callListOther(struct uiCall *out, uint16_t max)
{
    uint16_t n = 0;

#ifdef CONFIG_DMR_RX
    if (callsMode == OPMODE_DMR) {
        struct dmrStatus ds;
        dmr_getStatus(&ds);
        for (uint8_t i = 0; i < ds.nRecent && n < max; i++) {
            const struct dmrStatusCall *rc = &ds.recent[i];
            struct uiCall *c = &out[n++];
            memset(c, 0, sizeof(*c));
            c->mode = OPMODE_DMR;
            c->dst = rc->call.ids ? rc->call.dst : 0;
            c->src = rc->call.ids ? rc->call.src : 0;
            c->group = rc->call.group;
            c->encrypted = rc->call.encrypted && !rc->decrypted;
            c->voice = true;
            c->recent = (int8_t)i;
            c->tick = rc->last;
            c->first = rc->start;
        }
    }
#endif
#ifdef CONFIG_NXDN_RX
    if (callsMode == OPMODE_NXDN) {
        struct nxdnStatus ns;
        nxdn_getStatus(&ns);
        for (uint8_t i = 0; i < ns.nRecent && n < max; i++) {
            const struct nxdnStatusCall *rc = &ns.recent[i];
            struct uiCall *c = &out[n++];
            memset(c, 0, sizeof(*c));
            c->mode = OPMODE_NXDN;
            c->dst = rc->call.ids ? rc->call.dst : 0;
            c->src = rc->call.ids ? rc->call.src : 0;
            c->group = rc->call.group;
            c->encrypted = (rc->call.cipher != 0);
            c->voice = true;
            c->recent = (int8_t)i;
            c->tick = rc->last;
            c->first = rc->start;
        }
    }
#endif

#ifdef CONFIG_TETRA_CALLREC
    uint16_t recent = n;
    uint16_t count = callStore_count();
    for (uint16_t k = 0; k < count && n < max; k++) {
        struct callStoreInfo ci;
        if (!callStore_info(k, &ci))
            break;
        if (callStore_mode(&ci) != callsMode)
            continue;
        long long tick = 0;
        bool heard = tetraCallRec_heardAt(ci.seq, &tick);
        struct uiCall *c = NULL;
        for (uint16_t r = 0; heard && r < recent && c == NULL; r++) {
            struct uiCall *m = &out[r];
            if (!m->saved && m->dst == ci.dst && tick >= m->first - 5000
                && tick <= m->tick + 5000)
                c = m;
        }
        if (c == NULL) {
            c = &out[n++];
            memset(c, 0, sizeof(*c));
            c->mode = callsMode;
            c->dst = ci.dst;
            c->src = ci.talkers[0];
            if (callsMode == OPMODE_M17) {
                c->dstHi = ci.la;
                c->srcHi = (uint16_t)ci.talkers[1];
            }
            c->group = (ci.flags & CALLSTORE_GROUP) != 0;
            c->voice = true;
            c->recent = -1;
            c->tick = heard ? tick : 0;
        }
        if (c->src == 0)
            c->src = ci.talkers[0];
        c->saved = true;
        c->seq = ci.seq;
        c->frames = ci.frames;
        c->year = ci.year;
        c->day = ci.dayOfYear;
        c->sec = ci.secOfDay;
    }
#endif

    for (uint16_t i = 1; i < n; i++) {
        struct uiCall t = out[i];
        uint16_t j = i;
        while (j > 0 && out[j - 1].tick < t.tick) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = t;
    }
    return n;
}

/** An M17 callsign from its base 40 code; "ALL" for none */
static void _ui_m17Callsign(char *buf, size_t len, uint64_t code)
{
    static const char alphabet[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-/.";
    size_t i = 0;
    if (code == 0 || code >= 0xEE6B28000000ull) {
        snprintf(buf, len, "ALL");
        return;
    }
    while (code > 0 && i + 1 < len) {
        buf[i++] = alphabet[code % 40];
        code /= 40;
    }
    buf[i] = '\0';
}

/**
 * A party of a call as shown, by its mode: the called one (dst) or the one
 * who talked. TETRA and DMR by name from the channel list, M17 by callsign,
 * FM by channel name or frequency.
 */
static void _ui_callParty(char *buf, size_t len, const struct uiCall *c,
                          bool dst)
{
    uint32_t id = dst ? c->dst : c->src;
    switch (c->mode) {
        case OPMODE_FM:
            buf[0] = '\0';
            if (!dst || id == 0)
                return;
#ifdef CONFIG_CHLIST
            for (size_t i = 0; i < chlist_channelCount(); i++) {
                struct chlistChannel ch;
                if (chlist_channel(i, &ch) && ch.mode == OPMODE_FM
                    && ch.rxHz == id) {
                    snprintf(buf, len, "%s", ch.name);
                    return;
                }
            }
#endif
            snprintf(buf, len, "%lu.%05lu", (unsigned long)(id / 1000000),
                     (unsigned long)(id % 1000000 / 10));
            return;
        case OPMODE_M17:
            _ui_m17Callsign(buf, len,
                            id | ((uint64_t)(dst ? c->dstHi : c->srcHi)
                                  << 32));
            return;
        case OPMODE_DMR:
        case OPMODE_NXDN: {
#ifdef CONFIG_CHLIST
            const char *name = (c->mode == OPMODE_NXDN)
                                   ? chlist_nxdnName((uint16_t)id)
                                   : chlist_dmrName(id);
            if (name != NULL) {
                snprintf(buf, len, "%s", name);
                return;
            }
#endif
            snprintf(buf, len, "%s%lu", (dst && c->group) ? "TG " : "",
                     (unsigned long)id);
            return;
        }
        default:
            _ui_tetraSsiName(buf, len, id, dst && c->group);
            return;
    }
}

/** The mode of a calls list, as shown */
static const char *_ui_callModeName(uint8_t mode)
{
    switch (mode) {
        case OPMODE_FM:
            return "FM";
        case OPMODE_DMR:
            return "DMR";
        case OPMODE_M17:
            return "M17";
        case OPMODE_NXDN:
            return "NXDN";
#ifdef CONFIG_P25
        case OPMODE_P25:
            return "P25";
#endif
#ifdef CONFIG_YSF
        case OPMODE_YSF:
            return "YSF";
#endif
#ifdef CONFIG_DSTAR
        case OPMODE_DSTAR:
            return "D-STAR";
#endif
        default:
            return "TETRA";
    }
}

uint16_t _ui_callList(struct uiCall *out, uint16_t max)
{
    if (callsMode == OPMODE_NONE)
        return 0; /* No mode's calls are saved */
    if (callsMode != OPMODE_TETRA)
        return _ui_callListOther(out, max);
    struct tetraStatus ts;
    uint16_t n = 0;

    tetra_getStatus(&ts);
    for (uint8_t i = 0; i < ts.recent.count && n < max; i++) {
        const struct tetraCallEntry *e = &ts.recent.entry[i];
        struct uiCall *c = &out[n++];
        memset(c, 0, sizeof(*c));
        c->mode = OPMODE_TETRA;
        c->dst = e->dst;
        c->src = e->src;
        c->group = e->group;
        c->encrypted = e->encrypted;
        c->voice = e->voice;
        c->recent = (int8_t)i;
        c->tick = e->time;
        c->first = e->first;
        c->heard = e->heard;
    }

#ifdef CONFIG_TETRA_CALLREC
    uint16_t recent = n;
    uint16_t count = callStore_count();
    for (uint16_t k = 0; k < count && n < max; k++) {
        struct callStoreInfo ci;
        if (!callStore_info(k, &ci))
            break;
        // The other modes' saved calls are in their call history pages
        if (callStore_mode(&ci) != OPMODE_TETRA)
            continue;

        // Heard since power on: the same call as a recent one of that
        // talkgroup then, if there is one
        long long tick = 0;
        bool heard = tetraCallRec_heardAt(ci.seq, &tick);
        struct uiCall *c = NULL;
        for (uint16_t r = 0; heard && r < recent && c == NULL; r++) {
            struct uiCall *m = &out[r];
            if (!m->saved && m->dst == ci.dst && tick >= m->first - 5000
                && tick <= m->tick + 5000)
                c = m;
        }
        if (c == NULL) {
            c = &out[n++];
            memset(c, 0, sizeof(*c));
            c->mode = OPMODE_TETRA;
            c->dst = ci.dst;
            c->group = (ci.flags & CALLSTORE_GROUP) != 0;
            c->voice = true;
            c->recent = -1;
            c->tick = heard ? tick : 0;
        }
        if (c->src == 0)
            c->src = ci.talkers[0];
        c->saved = true;
        c->seq = ci.seq;
        c->frames = ci.frames;
        c->year = ci.year;
        c->day = ci.dayOfYear;
        c->sec = ci.secOfDay;
    }
#endif

    // Newest first; the saved calls of before power on keep their order
    for (uint16_t i = 1; i < n; i++) {
        struct uiCall t = out[i];
        uint16_t j = i;
        while (j > 0 && out[j - 1].tick < t.tick) {
            out[j] = out[j - 1];
            j--;
        }
        out[j] = t;
    }
    return n;
}

bool _ui_callAt(uint16_t n, struct uiCall *out)
{
    uint16_t count = _ui_callList(callList, UI_CALLS_MAX);
    if (n >= count)
        return false;
    *out = callList[n];
    return true;
}

uint16_t _ui_callCount(void)
{
    return _ui_callList(callList, UI_CALLS_MAX);
}

/**
 * When a call was heard: "2m ago" since power on, else the network's date
 * and time it was saved, "Nov 19 14:02".
 */
static void _ui_callWhen(char *buf, size_t len, const struct uiCall *c,
                         long long now)
{
    if (c->tick != 0) {
        char age[16], hm[8];
        if (_ui_tetraClockHm(hm, sizeof(hm), now - c->tick)) {
            _ui_tetraAge(age, sizeof(age), now - c->tick);
            snprintf(buf, len, "%s %s", hm, age);
            return;
        }
        _ui_tetraAge(age, sizeof(age), now - c->tick);
        snprintf(buf, len, "%s ago", age);
        return;
    }
#ifdef CONFIG_TETRA_CALLREC
    // Saved today: how long ago, from the network's clock
    struct callStoreInfo ci;
    memset(&ci, 0, sizeof(ci));
    ci.seq = c->seq;
    ci.year = c->year;
    ci.dayOfYear = c->day;
    ci.secOfDay = c->sec;
    if (c->saved && _ui_tetraSavedAge(buf, len, &ci))
        return;
    if (c->year != 0) {
        char date[10];
        _ui_tetraDate(date, sizeof(date), c->year, c->day);
        snprintf(buf, len, "%s %02lu:%02lu", date,
                 (unsigned long)(c->sec / 3600),
                 (unsigned long)(c->sec / 60 % 60));
        return;
    }
#endif
    snprintf(buf, len, "earlier");
}

/**
 * The calls, laid out as the saved calls: on each the name and, for a
 * recorded one, its length; below it when and who talked. Short 0 in T
 * mode, or Menu > Saved calls.
 */
void _ui_drawTetraRecent(ui_state_t *ui_state)
{
    static const color_t green = { 60, 255, 120, 255 };
    static const color_t alarm = { 240, 60, 50, 255 };
    const uint16_t rowH = layout.menu_h + 9;
    uint16_t count = _ui_callList(callList, UI_CALLS_MAX);
    uint32_t playSeq = 0;
    uint16_t played = 0, length = 0;
    bool playing = false;
#ifdef CONFIG_TETRA_CALLREC
    playing = tetraCallRec_playing(&playSeq, &played, &length);
#endif

    gfx_clearScreen();
    if (playing) {
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, green,
                  "Playing %u:%02u/%u:%02u", played / 60, played % 60,
                  length / 60, length % 60);
    } else if (callsMode == OPMODE_NONE) {
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "Calls");
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "No mode is saving");
        gfx_print(layout.line3_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "any calls");
        point_t hint = layout.line4_pos;
        gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, tetraMuted,
                  "Turn on Save calls in");
        hint.y += 12;
        gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, tetraMuted,
                  "a mode's settings");
        return;
    } else {
        /* The mode's calls; at the sides, the modes' that * and # go to,
         * if there are others */
        char title[16];
        snprintf(title, sizeof(title), "%s calls", _ui_callModeName(callsMode));
#ifdef UI_CALL_HISTORY
        if (_ui_historyNeighbour(callsMode, 1) != callsMode) {
        char left[8], right[8];
        snprintf(left, sizeof(left), "*%s",
                 _ui_callModeName(_ui_historyNeighbour(callsMode, -1)));
        snprintf(right, sizeof(right), "%s#",
                 _ui_callModeName(_ui_historyNeighbour(callsMode, 1)));
        point_t side = { layout.horizontal_pad, layout.top_pos.y };
        gfx_print(side, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, tetraMuted, "%s",
                  left);
        gfx_print(side, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT, tetraMuted, "%s",
                  right);
        uint16_t sideW = _ui_tetraTextWidth(FONT_SIZE_6PT, left);
        uint16_t rightW = _ui_tetraTextWidth(FONT_SIZE_6PT, right);
        if (rightW > sideW)
            sideW = rightW;
        uint16_t roomT = CONFIG_SCREEN_WIDTH
                       - 2 * (layout.horizontal_pad + sideW + 3);
        if (_ui_tetraTextWidth(layout.top_font, title) > roomT)
            snprintf(title, sizeof(title), "%s", _ui_callModeName(callsMode));
        }
#endif
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "%s", title);
    }

    if (count == 0) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "None yet");
#ifdef CONFIG_TETRA_CALLREC
        if (callsMode == OPMODE_TETRA && !last_state.settings.tetraSaveCalls) {
            gfx_print(layout.line3_pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                      tetraMuted, "to keep calls, turn on");
            gfx_print(layout.line4_pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                      tetraMuted, "Settings > TETRA > Save calls");
        }
#endif
        return;
    }

    uint16_t rows = (CONFIG_SCREEN_HEIGHT - layout.line1_pos.y + layout.menu_h)
                  / rowH;
    if (rows == 0)
        rows = 1;
    if (ui_state->menu_selected >= count)
        ui_state->menu_selected = count - 1;
    uint16_t sel = ui_state->menu_selected;
    uint16_t first = _ui_listFirst(sel, rows, count);
    point_t pos = layout.line1_pos;
    long long now = getTick();

    for (uint16_t n = first; n < count && n < first + rows; n++) {
        const struct uiCall *c = &callList[n];
        bool selected = n == sel;
        bool on = playing && c->saved && c->seq == playSeq;
        bool isAlarm = c->mode == OPMODE_TETRA
                    && (tetraIds_isAlarm(c->dst) || tetraIds_isAlarm(c->src));
        color_t ink = selected ? color_black :
                      on       ? green :
                      isAlarm  ? alarm :
                                 color_white;
        color_t small = selected ? color_black : tetraMuted;
        char name[24], when[24], who[24], len[12], fitted[32];

        if (selected) {
            point_t bar = { 0, (uint16_t)(pos.y - layout.menu_h + 3) };
            gfx_drawRect(bar, CONFIG_SCREEN_WIDTH, rowH, color_white, true);
        }

        // A recorded call: its length on the right, green while it plays
        uint16_t room = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
        if (c->saved) {
            uint32_t sec = (uint32_t)((uint64_t)c->frames * callStore_slotUs(c->mode) / 1000000);
            snprintf(len, sizeof(len), "%lu:%02lu", (unsigned long)(sec / 60),
                     (unsigned long)(sec % 60));
            point_t right = { layout.horizontal_pad, pos.y };
            gfx_print(right, layout.menu_font, TEXT_ALIGN_RIGHT,
                      selected ? color_black : (on ? green : tetraVoice),
                      "%s", len);
            room -= 6 + _ui_tetraTextWidth(layout.menu_font, len);
        }

        point_t left = { layout.horizontal_pad, pos.y };
        if (c->encrypted) {
            gfx_drawSymbol(left, layout.line1_symbol_size, TEXT_ALIGN_LEFT,
                           selected ? color_black : tetraWarn, SYMBOL_LOCK);
            uint16_t lock = gfx_getFontHeight(layout.menu_font) + 2;
            left.x += lock;
            room -= lock;
        }
        if (c->mode == OPMODE_TETRA) {
            uint32_t ssi = (c->dst != 0) ? c->dst : c->src;
            bool ign = (ssi != 0) && tetraIds_isIgnored(ssi);
            bool sv = (ssi != 0) && tetraIds_isSaved(ssi);
            if (ign || sv) {
                const char *tag = ign ? "X " : "S ";
                color_t tc = selected ? color_black
                                      : (ign ? tetraPoor : tetraVoice);
                gfx_print(left, layout.menu_font, TEXT_ALIGN_LEFT, tc, "%s",
                          tag);
                uint16_t tw = _ui_tetraTextWidth(layout.menu_font, tag);
                left.x += tw;
                room = (room > tw) ? (room - tw) : 0;
            }
        }
        _ui_callParty(name, sizeof(name), c,
                      c->dst != 0 || c->mode == OPMODE_M17);
        _ui_tetraFit(fitted, sizeof(fitted), layout.menu_font, room, "", name,
                     "");
        gfx_print(left, layout.menu_font, TEXT_ALIGN_LEFT, ink, "%s", fitted);

        // When, and who talked
        _ui_callWhen(when, sizeof(when), c, now);
        who[0] = '\0';
        if (c->mode == OPMODE_M17 && (c->src != 0 || c->srcHi != 0))
            _ui_callParty(who, sizeof(who), c, false);
        else if (c->src != 0 && c->dst != 0)
            _ui_callParty(who, sizeof(who), c, false);
        else if (c->encrypted)
            snprintf(who, sizeof(who), "encrypted");
        point_t sub = { layout.horizontal_pad, (uint16_t)(pos.y + 9) };
        gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, small, "%s  %s", when,
                  who);
        pos.y += rowH;
    }
}

/**
 * @return the identity to hold: the shown call's talkgroup, or its radio
 * for a call between radios, else the last call heard. 0 if none.
 */
uint32_t _ui_tetraHoldCandidate(void)
{
    struct tetraStatus ts;
    tetra_getStatus(&ts);

    if (_ui_tetraCallShown(&ts)) {
        if (ts.callDst != 0 && (ts.callGroup || tetraIds_name(ts.callDst)))
            return ts.callDst;
        return ts.talker != 0 ? ts.talker : ts.callDst;
    }

    if (ts.recent.count > 0) {
        const struct tetraCallEntry *e = &ts.recent.entry[0];
        return e->dst != 0 ? e->dst : e->src;
    }

    return 0;
}

/**
 * @return true while a TETRA call is heard: the screen stays on (and the dim
 * and standby timers start again). Only a call whose speech plays: on a busy
 * network the calls filtered out come every few seconds, and the screen
 * never dimmed or went to sleep.
 */
bool _ui_tetraCallActive(void)
{
    struct tetraStatus ts;

    if (last_state.channel.mode != OPMODE_TETRA)
        return false;
    tetra_getStatus(&ts);
#ifdef CONFIG_TETRA_SPEECH
    return _ui_tetraCallShown(&ts) && tetraSpeech_playing();
#else
    return _ui_tetraCallShown(&ts);
#endif
}

/**
 * One call in detail: who was called, who talked, how often and when it was
 * heard, and whether it is saved; a saved one plays from here.
 */
void _ui_drawTetraRecentDetail(ui_state_t *ui_state)
{
    static const color_t green = { 60, 255, 120, 255 };
    struct uiCall c;
    char name[24], text[40], age[24];
    long long now = getTick();

    gfx_clearScreen();
    if (!_ui_callAt(ui_state->menu_selected, &c)) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  color_white, "Gone");
        return;
    }

    // Top bar: playing, a delete waiting, or what the call was
    uint32_t playSeq = 0;
    uint16_t played = 0, length = 0;
    bool playing = false;
#ifdef CONFIG_TETRA_CALLREC
    playing = tetraCallRec_playing(&playSeq, &played, &length)
           && c.saved && playSeq == c.seq;
    if (!playing && ui_state->saved_delete_armed)
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  tetraWarn, "Hold green: delete");
    else
#endif
    if (playing)
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, green,
                  "Playing %u:%02u/%u:%02u", played / 60, played % 60,
                  length / 60, length % 60);
    else if (c.mode == OPMODE_FM || c.mode == OPMODE_M17)
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  tetraMuted, "%s call", _ui_callModeName(c.mode));
    else
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  tetraMuted, "%s", c.dst == 0 ? "Call" : c.group ? "Group call"
                                                                  : "Radio call");

    // Called talkgroup or radio, large
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 3;
#endif
    point_t sym = l1;
    sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
              - gfx_getFontHeight(layout.line1_font)) / 2;
    gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, tetraGroup,
                   SYMBOL_CALL_RECEIVED);
    if (c.dst != 0 || c.mode == OPMODE_M17)
        _ui_callParty(text, sizeof(text), &c, true);
    else
        snprintf(text, sizeof(text), "-");
    _ui_tetraBigLine(l1, FONT_SIZE_12PT, "", tetraGroup, text, tetraGroup);

    // Who talked
    point_t l2 = layout.line2_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l2.y += 1;
#endif
    if (c.mode == OPMODE_FM) {
        /* FM: no one named; the frequency, under a channel's name */
        if (c.dst != 0 && (text[0] < '0' || text[0] > '9'))
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white,
                      "%lu.%05lu MHz", (unsigned long)(c.dst / 1000000),
                      (unsigned long)(c.dst % 1000000 / 10));
    } else if (c.src != 0 || (c.mode == OPMODE_M17 && c.srcHi != 0)) {
        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       color_white, SYMBOL_CALL_MADE);
        _ui_callParty(name, sizeof(name), &c, false);
        gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white,
                  "%s", name);
    } else {
        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       color_white, SYMBOL_CALL_MADE);
        gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, tetraMuted,
                  "unknown");
    }

    // How often and when; then saved, or when first heard
    _ui_callWhen(age, sizeof(age), &c, now);
    if (c.heard != 0)
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  tetraVoice, "Heard %ux, %s", c.heard, age);
    else if (c.recent >= 0)
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  c.encrypted ? tetraWarn : tetraMuted, "%s, %s",
                  c.encrypted ? "Encrypted" : "No voice", age);
    else
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  tetraMuted, "%s", age);

    if (c.saved) {
        uint32_t sec = (uint32_t)((uint64_t)c.frames * callStore_slotUs(c.mode) / 1000000);
        gfx_print(layout.line4_pos, layout.line4_font, TEXT_ALIGN_CENTER,
                  green, "Saved, %lu:%02lu", (unsigned long)(sec / 60),
                  (unsigned long)(sec % 60));
    } else if (c.first != 0) {
        _ui_tetraAge(age, sizeof(age), now - c.first);
        gfx_print(layout.line4_pos, layout.line4_font, TEXT_ALIGN_CENTER,
                  tetraMuted, "First %s ago", age);
    }

    // What the keys do here
    point_t hint = { 0, CONFIG_SCREEN_HEIGHT - 3 };
    const char *keys;
    if (c.mode == OPMODE_DMR || c.mode == OPMODE_NXDN)
        keys = c.saved
             ? (playing ? "OK:stop  #:TX TG" : "OK:play  #:TX TG")
             : "OK/#:TX TG   ESC:back";
    else if (c.mode != OPMODE_TETRA)
        keys = playing ? "green: stop   red: back" : "green: play   red: back";
    else if (c.saved)
        keys = playing ? "OK:stop *:ign #:save" : "OK:play *:ign #:save";
    else
        keys = "OK:hold *:ign #:save";
    gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, tetraText, "%s", keys);
}

/* Lines of the field test screen, in a small font */
#define FIELD_TEST_FONT FONT_SIZE_6PT
#define FIELD_TEST_ROWS 36
#define FIELD_TEST_TEXT 40

struct fieldTestRow {
    char text[FIELD_TEST_TEXT];
    color_t color;
};

static struct fieldTestRow fieldTest[FIELD_TEST_ROWS];
static uint8_t fieldTestRows;

/** Add a line to the field test screen */
static void _ui_fieldTestRow(color_t color, const char *fmt, ...)
{
    if (fieldTestRows >= FIELD_TEST_ROWS)
        return;

    struct fieldTestRow *r = &fieldTest[fieldTestRows++];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->text, sizeof(r->text), fmt, ap);
    va_end(ap);
    r->color = color;

    /* Cut what does not fit the screen's width */
    size_t n = strlen(r->text);
    while (n > 0
           && _ui_tetraTextWidth(FIELD_TEST_FONT, r->text)
                  > CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad)
        r->text[--n] = '\0';
}

/** A frequency in MHz, to 10 Hz */
static const char *_ui_fieldTestMhz(char *buf, size_t len, uint32_t hz)
{
    snprintf(buf, len, "%lu.%05lu", (unsigned long)(hz / 1000000),
             (unsigned long)(hz % 1000000 / 10));
    return buf;
}

/** Cell load as a word */
static const char *_ui_fieldTestLoad(uint8_t load)
{
    static const char *const names[] = { "", "low", "medium", "high" };
    return names[load & 3];
}

/**
 * The lines of the field test screen, from the TETRA status.
 */
static void _ui_fieldTestFill(const struct tetraStatus *ts, rssi_t rssi,
                              long long now)
{
    char f[16], name[32], age[24];
    uint16_t room = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;

    fieldTestRows = 0;

    // Reception
    if (ts->sync)
        _ui_fieldTestRow(ts->phaseErr <= 10   ? tetraGood
                         : ts->phaseErr < 45 ? tetraFair
                                             : tetraPoor,
                         "Locked, phase error %u%%", ts->phaseErr);
    else
        _ui_fieldTestRow(tetraPoor, "No lock");
    unsigned slevel = rssiToSlevel(rssi);
    _ui_fieldTestRow(_ui_tetraTraffic(slevel, 7, 4), "Signal %ld dBm",
                     (long)rssi);
    _ui_fieldTestRow(color_white, "Offset %d Hz", ts->carrierHz);
    _ui_fieldTestRow(ts->overruns != 0 ? tetraWarn : color_white,
                     "Resyncs %u, lost %u", ts->resyncs,
                     ts->overruns);

    // CPU budget, speech health & AFC
    struct tetraDiag d;
    tetra_getDiag(&d);
    color_t cpuCol = (d.updateMax >= 28u) ? tetraPoor
                   : (d.updateMax >= 22u) ? tetraFair
                                          : color_white;
    _ui_fieldTestRow(cpuCol, "CPU worst %lu/30 ms",
                     (unsigned long)d.updateMax);
#ifdef CONFIG_TETRA_SPEECH
    if (tetraSpeech_failed()) {
        _ui_fieldTestRow(tetraPoor, "Speech: off (no mem)");
    } else {
        uint32_t sf = 0, sb = 0, so = 0;
        tetraSpeech_stats(&sf, &sb, &so);
        unsigned spErr = (sf > 0u) ? (unsigned)(sb * 100u / sf) : 0u;
        color_t spCol = (spErr >= 30u) ? tetraPoor
                      : (spErr >= 10u) ? tetraFair
                                       : tetraGood;
        _ui_fieldTestRow(spCol, "Speech err %u%%", spErr);
    }
#endif
#ifdef CONFIG_TETRA_AFC
    _ui_fieldTestRow(color_white, "AFC %+ld Hz (saved %+d)",
                     (long)tetra_afcApplied(),
                     (int)last_state.settings.tetraAfcOffset);
#endif
    if (ts->dmo) {
        char dmoStr[32];
        _ui_formatDmo(dmoStr, sizeof(dmoStr), ts);
        _ui_fieldTestRow(tetraGroup, "DMO %u-%u %s", ts->mcc, ts->mnc, dmoStr);
    }

    // Serving cell
    if (!ts->cell) {
        _ui_fieldTestRow(tetraMuted, "No cell yet");
    } else {
        _ui_fieldTestRow(color_white, "Network %u-%u, CC %u", ts->mcc,
                         ts->mnc, ts->colourCode);
        if (ts->sysinfo) {
            const char *place = tetraIds_laName(ts->la);
            char prefix[16];
            snprintf(prefix, sizeof(prefix), "LA %u%s", ts->la,
                     place ? " " : "");
            _ui_tetraFit(name, sizeof(name), FIELD_TEST_FONT, room, prefix,
                         place ? place : "", "");
            _ui_fieldTestRow(tetraPlace, "%s", name);
            _ui_fieldTestRow(color_white, "Main %s",
                             _ui_fieldTestMhz(f, sizeof(f), ts->dlFreq));
        }
        if (ts->load != 0)
            _ui_fieldTestRow(color_white, "Load %s",
                             _ui_fieldTestLoad(ts->load));
        if (ts->airEncryption)
            _ui_fieldTestRow(tetraWarn, "Air encryption");
    }
    if (ts->tunedHz != 0 && ts->tunedHz != ts->dlFreq)
        _ui_fieldTestRow(color_white, "Tuned %s",
                         _ui_fieldTestMhz(f, sizeof(f), ts->tunedHz));
    if (ts->followHz != 0)
        _ui_fieldTestRow(tetraVoice, "Following %s",
                         _ui_fieldTestMhz(f, sizeof(f), ts->followHz));

    // Cell tracking
    if (ts->roamState != TETRA_STATUS_NO_ROAM) {
        static const char *const states[] = {
            "on the cell", "checking neighbours", "measuring all",
            "trying a carrier", "nothing found, waiting",
        };
        _ui_fieldTestRow(ts->roamState == TETRA_ROAM_LOCKED ? color_white
                                                            : tetraWarn,
                         "Tracking: %s",
                         ts->roamState < sizeof(states) / sizeof(states[0])
                             ? states[ts->roamState]
                             : "?");
    }

    // Network time
    if (ts->time) {
        uint32_t t = (uint32_t)((ts->timeOfDay + (now - ts->timeTick) / 1000)
                                % 86400);
        _ui_fieldTestRow(color_white, "Time %02lu:%02lu:%02lu%s",
                         (unsigned long)(t / 3600),
                         (unsigned long)(t / 60 % 60),
                         (unsigned long)(t % 60),
                         ts->timeLocal ? "" : " UTC");
    }

    // Neighbour cells
    if (ts->nNeighbours != 0) {
        _ui_fieldTestRow(tetraMuted, "Neighbours: %u", ts->nNeighbours);
        for (uint8_t i = 0; i < ts->nNeighbours; i++) {
            const struct tetraStatusNeighbour *nb = &ts->neighbour[i];
            char prefix[32];
            const char *place = NULL;

            if (nb->freq != 0)
                _ui_fieldTestMhz(f, sizeof(f), nb->freq);
            else
                snprintf(f, sizeof(f), "carrier %u", nb->carrier);
            if (nb->other)
                place = "other net";
            else if (nb->la != 0xffff)
                place = tetraIds_laName(nb->la);
            if (place == NULL && nb->la != 0xffff) {
                snprintf(prefix, sizeof(prefix), "%s LA %u", f, nb->la);
                _ui_fieldTestRow(color_white, "%s", prefix);
                continue;
            }
            snprintf(prefix, sizeof(prefix), "%s%s", f, place ? " " : "");
            _ui_tetraFit(name, sizeof(name), FIELD_TEST_FONT, room, prefix,
                         place ? place : "", "");
            _ui_fieldTestRow(nb->other ? tetraMuted : color_white, "%s",
                             name);
        }
    }

    // Last measurement by cell tracking
    if (ts->nMeasured != 0) {
        _ui_tetraAge(age, sizeof(age), now - ts->measuredTime);
        _ui_fieldTestRow(tetraMuted, "Measured %s ago", age);
        for (uint8_t i = 0; i < ts->nMeasured; i++) {
            const struct tetraStatusMeasured *m = &ts->measured[i];
            bool serving = m->freq == ts->tunedHz;
            _ui_fieldTestRow(serving ? tetraGood : color_white, "%s %d dBm%s",
                             _ui_fieldTestMhz(f, sizeof(f), m->freq), m->rssi,
                             serving ? " *" : "");
        }
    } else if (ts->roamState != TETRA_STATUS_NO_ROAM) {
        _ui_fieldTestRow(tetraMuted, "Not measured yet");
    }
    _ui_fieldTestRow(tetraText, "#: reset AFC  OK: search");
}

/**
 * Field test: what the receiver knows about the cell, its neighbours and
 * the signal, for checking reception. Scrolls; Enter searches for the best
 * signal, as long 0 does.
 */
void _ui_drawTetraFieldTest(ui_state_t *ui_state)
{
    struct tetraStatus ts;

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "Field test");
    if (last_state.channel.mode != OPMODE_TETRA) {
        gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                  tetraMuted, "Use in TETRA mode");
        return;
    }

    tetra_getStatus(&ts);
    _ui_fieldTestFill(&ts, last_state.rssi, getTick());

    // Rows that fit, scrolled without going past the last one
    uint16_t rowH = gfx_getFontHeight(FIELD_TEST_FONT) + 3;
    point_t pos = { layout.horizontal_pad,
                    (uint16_t)(layout.top_h + rowH + 1) };
    uint8_t rows = (CONFIG_SCREEN_HEIGHT - 1 - pos.y) / rowH + 1;
    uint8_t maxFirst = fieldTestRows > rows ? fieldTestRows - rows : 0;
    if (ui_state->menu_selected > maxFirst)
        ui_state->menu_selected = maxFirst;

    for (uint8_t i = ui_state->menu_selected;
         i < fieldTestRows && pos.y < CONFIG_SCREEN_HEIGHT; i++) {
        gfx_print(pos, FIELD_TEST_FONT, TEXT_ALIGN_LEFT, fieldTest[i].color,
                  "%s", fieldTest[i].text);
        pos.y += rowH;
    }
}

/**
 * One labelled bar of the TETRA meter: the label on the left, then a track
 * filled to value / max.
 */
static void _ui_drawTetraBar(point_t pos, uint16_t width, uint16_t height,
                             uint16_t labelWidth, const char *label,
                             unsigned value, unsigned max, color_t color)
{
    static const color_t track = { 45, 45, 45, 255 };
    static const color_t alarmTrack = { 120, 0, 0, 255 };
    static const color_t dmTrack = { 32, 32, 32, 255 };
    static const color_t uvTrack = { 24, 42, 54, 255 };
    point_t text = { pos.x, (uint16_t)(pos.y + height) };
    point_t bar = { (uint16_t)(pos.x + labelWidth), pos.y };
    uint16_t barWidth = width - labelWidth;
    uint8_t th = last_state.settings.uiTheme;

    gfx_print(text, FONT_SIZE_5PT, TEXT_ALIGN_LEFT,
              _ui_tetraColor(tetraMuted), "%s", label);
    gfx_drawRect(bar, barWidth, height,
                 tetraAlarmScreen ? alarmTrack
                 : (th == 1 ? dmTrack : (th == 2 ? uvTrack : track)),
                 true);
    if (value > max)
        value = max;
    if (value != 0)
        gfx_drawRect(bar, (uint16_t)(barWidth * value / max), height,
                     _ui_tetraColor(color), true);
}

/**
 * The TETRA meter: speaker volume, signal strength and decoding quality,
 * each on a labelled bar. Signal and decoding are a traffic light: green
 * when good, yellow when fair, red when poor.
 */
extern void ui_drawVintageSmeter(point_t pos, uint16_t width, uint16_t height,
                                 unsigned slevel, unsigned maxS, unsigned mark,
                                 bool tx);

static void _ui_drawTetraMeter(point_t pos, uint16_t width, uint16_t height,
                               rssi_t rssi, uint8_t volume)
{
    struct tetraStatus ts;
    tetra_getStatus(&ts);

    // Decoding quality: full at 10% phase error or better, empty at 45%,
    // where decoding fails
    unsigned quality = 0;
    if (ts.sync && ts.phaseErr < 45)
        quality = (ts.phaseErr <= 10) ? 255
                                       : (45 - ts.phaseErr) * 255 / 35;
    unsigned slevel = rssiToSlevel(rssi);
    if (last_state.settings.smeterStyle) {
        ui_drawVintageSmeter(pos, width, height, slevel, 11, 0, false);
        return;
    }

    // A thin volume bar, then the two readings, evenly spaced
    const uint16_t gap = 3;
    uint16_t label = gfx_getTextWidth(FONT_SIZE_5PT, "VOL") + 4;
#ifdef CONFIG_VOLUME_NOT_READ
    // The knob sets the volume in hardware: nothing to show
    (void)volume;
    uint16_t bar = (height - gap) / 2;
#else
    uint16_t vol = height / 8;
    uint16_t bar = (height - vol - 2 * gap) / 2;

    _ui_drawTetraBar(pos, width, vol, label, "VOL", volume, 255,
                     tetraMuted);
    pos.y += vol + gap;
#endif
    _ui_drawTetraBar(pos, width, bar, label, "SIG", slevel, 11,
                     _ui_tetraTraffic(slevel, 7, 4));
    pos.y += bar + gap;
    _ui_drawTetraBar(pos, width, bar, label, "DEC", quality, 255,
                     _ui_tetraTraffic(quality, 170, 90));
}

/**
 * During a call to or from an alarm talkgroup, paint the screen red.
 */
static void _ui_drawTetraAlarm(void)
{
    static const color_t alarmRed = { 170, 0, 0, 255 };
    struct tetraStatus ts;

    tetraAlarmScreen = false;
    if (last_state.channel.mode != OPMODE_TETRA)
        return;
    tetra_getStatus(&ts);
    tetraAlarmScreen = _ui_tetraCallShown(&ts) && ts.callAlarm;
    if (tetraAlarmScreen) {
        point_t origin = { 0, 0 };
        gfx_drawRect(origin, CONFIG_SCREEN_WIDTH, CONFIG_SCREEN_HEIGHT,
                     alarmRed, true);
    }
}
#endif

/**
 * Check whether the current mode shows a call instead of the frequency.
 * TETRA draws its own main screen.
 */
static bool _ui_callShown(void)
{
#ifdef CONFIG_M17
    rtxStatus_t status = rtx_getCurrentStatus();
    if ((status.opMode == OPMODE_M17) && status.lsfOk)
        return true;
#endif
    return false;
}

void _ui_drawMainBackground()
{
    // Print top bar line of hline_h pixel height
    gfx_drawHLine(layout.top_h, layout.hline_h, color_grey);
    // Print bottom bar line of 1 pixel height
    gfx_drawHLine(CONFIG_SCREEN_HEIGHT - layout.bottom_h - 1, layout.hline_h, color_grey);
}

#ifdef CONFIG_BATTERY_PERCENT_ICON
/*
 * The battery icon of the top bar: a wide, low battery with its tip, the
 * charge as a coloured fill and as a number in the middle
 */
#define BAT_W 32 /* Body, tip excluded */
#define BAT_H 12
#define BAT_TIP_W 2
#define BAT_TIP_H 4

/** @return the x where it starts */
static uint16_t _ui_drawBatteryPercent(uint16_t right, uint8_t charge)
{
    const color_t white = { 255, 255, 255, 255 };
    const color_t black = { 0, 0, 0, 255 };
    const color_t green = { 60, 220, 90, 255 };
    const color_t chgCol = { 60, 230, 180, 255 };
    const color_t amber = { 250, 190, 30, 255 };
    const color_t red = { 240, 60, 50, 255 };

    if (charge > 100)
        charge = 100;
    color_t fill = last_state.charging ? chgCol
                 : (charge < 20)       ? red
                 : (charge < 50)       ? amber
                                       : green;

    point_t body = { (uint16_t)(right - BAT_TIP_W - BAT_W),
                     (uint16_t)((layout.top_h - BAT_H) / 2) };

    /* Outline with rounded corners, and the tip */
    gfx_drawRect(body, BAT_W, BAT_H, white, false);
    point_t corner = body;
    gfx_setPixel(corner, black);
    corner.x = body.x + BAT_W - 1;
    gfx_setPixel(corner, black);
    corner.y = body.y + BAT_H - 1;
    gfx_setPixel(corner, black);
    corner.x = body.x;
    gfx_setPixel(corner, black);
    point_t tip = { (uint16_t)(body.x + BAT_W),
                    (uint16_t)(body.y + (BAT_H - BAT_TIP_H) / 2) };
    gfx_drawRect(tip, BAT_TIP_W, BAT_TIP_H, white, true);

    /* The fill, inside a one pixel gap */
    uint16_t inner = BAT_W - 4;
    uint16_t w = (uint16_t)((inner * charge + 50) / 100);
    if (charge > 0 && w == 0)
        w = 1;
    point_t f = { (uint16_t)(body.x + 2), (uint16_t)(body.y + 2) };
    if (w > 0)
        gfx_drawRect(f, w, BAT_H - 4, fill, true);

    /* The percentage (or CHG while charging) in the middle, white with dark
     * outline: reads on the fill and on the empty part alike */
    char text[5];
    if (last_state.charging)
        snprintf(text, sizeof(text), "CHG");
    else
        snprintf(text, sizeof(text), "%u", charge);
    uint16_t tw = gfx_getTextWidth(FONT_SIZE_6PT, text);
    point_t t = { (uint16_t)(body.x + (BAT_W - tw) / 2 + 1),
                  (uint16_t)(body.y + BAT_H - 3) };
    static const int8_t around[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 },
                                         { 0, 1 } };
    for (int i = 0; i < 4; i++) {
        point_t o = { (uint16_t)(t.x + around[i][0]),
                      (uint16_t)(t.y + around[i][1]) };
        gfx_print(o, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, black, "%s", text);
    }
    gfx_print(t, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, white, "%s", text);
    return body.x;
}
#endif

#if CONFIG_SCREEN_HEIGHT > 127
/*
 * Top bar parts of the 128-line screens: the battery on the right
 */
static const color_t topLow = { 240, 60, 50, 255 };

/**
 * The battery: an outline filled to the charge, red when low.
 *
 * @return the x where it starts.
 */
static uint16_t _ui_drawTopBatteryIcon(uint16_t right, uint8_t charge)
{
    uint8_t th = last_state.settings.uiTheme;
    const color_t chgCol = (color_t){ 60, 230, 180, 255 };
    const color_t fg     = (th == 2) ? (color_t){ 220, 248, 255, 255 } : color_white;
    const color_t lowCol = topLow;
    const uint16_t w = 20, h = 10, tipW = 2, tipH = 4;
    if (charge > 100)
        charge = 100;
    point_t body = { (uint16_t)(right - tipW - w),
                     (uint16_t)((layout.top_h - h) / 2) };
    color_t fill = last_state.charging ? chgCol
                 : (charge < 20)       ? lowCol
                                       : fg;

    gfx_drawRect(body, w, h, fg, false);
    point_t tip = { (uint16_t)(body.x + w),
                    (uint16_t)(body.y + (h - tipH) / 2) };
    gfx_drawRect(tip, tipW, tipH, fg, true);
    uint16_t fw = (uint16_t)(((w - 4) * charge + 50) / 100);
    if (charge > 0 && fw == 0)
        fw = 1;
    point_t f = { (uint16_t)(body.x + 2), (uint16_t)(body.y + 2) };
    if (fw > 0)
        gfx_drawRect(f, fw, h - 4, fill, true);
    return body.x;
}

/**
 * The percentage, right-aligned, in the small font of the talkgroup filter
 * beside it, on the same line. @return the x where it starts
 */
static uint16_t _ui_drawTopPercent(uint16_t right, uint8_t charge)
{
    uint8_t th = last_state.settings.uiTheme;
    const color_t chgCol = (color_t){ 60, 230, 180, 255 };
    const color_t fg     = (th == 2) ? (color_t){ 220, 248, 255, 255 } : color_white;
    const color_t lowCol = topLow;
    char text[6];
    if (last_state.charging)
        snprintf(text, sizeof(text), "CHG");
    else
        snprintf(text, sizeof(text), "%u%%", (charge > 100) ? 100 : charge);
    uint16_t w = gfx_getTextWidth(FONT_SIZE_6PT, text);
    point_t p = { (uint16_t)(right - w), (uint16_t)(layout.top_pos.y - 2) };
    color_t col = last_state.charging ? chgCol
                : (charge < 20)       ? lowCol
                                      : fg;
    gfx_print(p, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, col, "%s", text);
    return p.x;
}
#endif

void _ui_drawMainTop(ui_state_t * ui_state)
{
#if CONFIG_SCREEN_HEIGHT > 127
    /* 3 themes: 0=Classique (Icom ID-52), 1=DM32 Dark, 2=UV-K1 F4HWN */
    uint8_t th = last_state.settings.uiTheme;
    static const color_t idNavy   = { 11, 36, 68, 255 };
    static const color_t idCard   = {  9, 22, 38, 255 };
    static const color_t idSub    = {  6, 15, 26, 255 };
    static const color_t idBorder = { 40, 84, 132, 255 };
    static const color_t idIce    = { 79, 168, 255, 255 };
    static const color_t idZone   = { 128, 208, 255, 255 };

    /* DM32 Dark (radiofoundry UI_THEME_DARK exact RGB palette) */
    static const color_t dmBg     = {  0,  0,  0, 255 };
    static const color_t dmSub    = { 32, 32, 32, 255 };
    static const color_t dmLine   = { 72, 72, 72, 255 };
    static const color_t dmFocus  = { 32, 96, 200, 255 };
    static const color_t dmDim    = { 168, 168, 168, 255 };

    /* UV-K1 F4HWN (high-contrast LCD cyan/ice dark palette) */
    static const color_t uvBg     = {  8, 16, 24, 255 };
    static const color_t uvCard   = { 10, 22, 32, 255 };
    static const color_t uvSub    = { 14, 28, 40, 255 };
    static const color_t uvCyan   = { 64, 210, 240, 255 };
    static const color_t uvText   = { 235, 248, 255, 255 };

    color_t cCard   = (th == 1) ? dmBg    : (th == 2) ? uvCard : idCard;
    color_t cSub    = (th == 1) ? dmSub   : (th == 2) ? uvSub  : idSub;
    color_t cBorder = (th == 1) ? dmLine  : (th == 2) ? uvCyan : idBorder;
    color_t cHdr    = (th == 1) ? dmBg    : (th == 2) ? uvBg   : idNavy;
    color_t cRule   = (th == 1) ? dmLine  : (th == 2) ? uvCyan : idIce;
    color_t cInk    = (th == 2) ? uvText  : color_white;

    point_t cardPos = { 2, (uint16_t)(layout.top_h + 3) };
    uint16_t cardH = (uint16_t)(CONFIG_SCREEN_HEIGHT - layout.bottom_h - layout.bottom_pad - layout.top_h - 28);
    gfx_drawRect(cardPos, CONFIG_SCREEN_WIDTH - 4, cardH, cCard, true);
    gfx_drawRect(cardPos, CONFIG_SCREEN_WIDTH - 4, cardH, cBorder, false);

    point_t subPos = { 2, (uint16_t)(cardPos.y + cardH + 2) };
    uint16_t subH = (uint16_t)(CONFIG_SCREEN_HEIGHT - layout.bottom_h - layout.bottom_pad - subPos.y - 3);
    if (subH > 6) {
        gfx_drawRect(subPos, CONFIG_SCREEN_WIDTH - 4, subH, cSub, true);
        gfx_drawRect(subPos, CONFIG_SCREEN_WIDTH - 4, 1, cBorder, true);
    }

    point_t hdrPos = { 0, 0 };
    gfx_drawRect(hdrPos, CONFIG_SCREEN_WIDTH, layout.top_h, cHdr, true);
    point_t hdrRule = { 0, layout.top_h };
    gfx_drawRect(hdrRule, CONFIG_SCREEN_WIDTH, 1, cRule, true);
#endif
#ifdef CONFIG_RTC
    /* UV-K1 F4HWN: show live RX/TX timer MM:SS during activity, else clock */
    {
        bool timerIsTx = false;
        uint32_t tSec = (last_state.settings.uiTheme == 2)
                            ? ui_getRxTxTimerSec(&timerIsTx) : 0U;
        if (last_state.settings.uiTheme == 2 && (tSec > 0U || timerIsTx)) {
            color_t tc = timerIsTx ? (color_t){ 248, 60, 60, 255 }
                                   : (color_t){ 60, 240, 120, 255 };
            gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                      tc, "%s %02lu:%02lu", timerIsTx ? "TX" : "RX",
                      (unsigned long)(tSec / 60U), (unsigned long)(tSec % 60U));
        } else {
            datetime_t local_time = utcToLocalTime(last_state.time,
                                                   last_state.settings.utc_timezone);
            gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                      cInk, "%02d:%02d:%02d", local_time.hour,
                      local_time.minute, local_time.second);
        }
    }
#endif
    topFreeLeft = layout.horizontal_pad;
    topFreeRight = CONFIG_SCREEN_WIDTH - layout.horizontal_pad;

#if CONFIG_SCREEN_HEIGHT > 127
    /* Mode pill badge on left (shows FM/NFM/NFM+/AM/AUTO/DMR/TET/...) */
    {
        const char *autoStr = ui_autoModeStatus();
        const char *mTag = "FM";
        if (autoStr != NULL) {
            mTag = autoStr;
        } else {
            switch (last_state.channel.mode) {
                case OPMODE_FM:
                    mTag = (last_state.channel.bandwidth == BW_25)   ? "FM"
                         : (last_state.channel.bandwidth == BW_6_25) ? "NF+" : "NFM";
                    break;
                case OPMODE_DMR:     mTag = "DMR"; break;
                case OPMODE_M17:     mTag = "M17"; break;
                case OPMODE_TETRA:   mTag = "TET"; break;
                case OPMODE_NXDN:    mTag = "NXD"; break;
                case OPMODE_P25:     mTag = "P25"; break;
                case OPMODE_YSF:     mTag = "YSF"; break;
                case OPMODE_DSTAR:   mTag = "DST"; break;
                case OPMODE_POCSAG:   mTag = "POC"; break;
                case OPMODE_TETRAPOL: mTag = "TPL"; break;
                case OPMODE_AM:       mTag = "AM";  break;
                case OPMODE_AUTO:    mTag = "AUT"; break;
                default: break;
            }
        }
        uint16_t pw = (uint16_t)(strlen(mTag) * 6 + 6);
        point_t pill = { topFreeLeft, 2 };
        color_t pillBg = (th == 1) ? dmFocus : (th == 2) ? uvCyan : idIce;
        color_t pillFg = (th == 1) ? color_white : color_black;
        gfx_drawRect(pill, pw, (uint16_t)(layout.top_h - 4), pillBg, true);
        point_t pt = { (uint16_t)(topFreeLeft + 3), layout.top_pos.y };
        gfx_print(pt, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, pillFg, "%s", mTag);
        topFreeLeft += pw + 3;
    }
    /* Active Zone pill on left when a zone is selected (not duplicated in UV-K1 FM) */
    if (last_state.settings.activeZone != 0
        && last_state.channel.mode != OPMODE_TETRA
        && !(th == 2 && (last_state.channel.mode == OPMODE_FM
                         || last_state.channel.mode == OPMODE_AM
                         || last_state.channel.mode == OPMODE_AUTO))) {
        const char *zn = NULL;
        uint8_t z = last_state.settings.activeZone;
        uint8_t cz = zones_count();
        if (z <= cz)
            zn = zones_getName((uint8_t)(z - 1U));
        if (zn != NULL) {
            point_t zp = { topFreeLeft, layout.top_pos.y };
            gfx_print(zp, FONT_SIZE_5PT, TEXT_ALIGN_LEFT,
                      (th == 1) ? dmDim : ((th == 2) ? uvCyan : idZone),
                      "Z:%.5s", zn);
            topFreeLeft += 38;
        }
    }
    // Left: keypad lock and torch indicator
    if (ui_state->input_locked == true) {
        point_t p = { topFreeLeft, layout.top_pos.y };
        gfx_drawSymbol(p, layout.top_symbol_size, TEXT_ALIGN_LEFT,
                       cInk, SYMBOL_LOCK);
        topFreeLeft += 12;
    }
#ifdef CONFIG_TORCH
    if (ui_state->torch_on) {
        point_t b = { (uint16_t)(topFreeLeft + 1),
                      (uint16_t)((layout.top_h - 6) / 2) };
        gfx_drawRect(b, 6, 6, yellow_fab413, true);
        point_t c = { (uint16_t)(b.x + 2), (uint16_t)(b.y + 2) };
        gfx_drawRect(c, 2, 2, color_white, true);
        topFreeLeft += 10;
    }
#endif
#endif

    // Right: the battery, as set, and the signal bars left of it
    uint16_t right = CONFIG_SCREEN_WIDTH - layout.horizontal_pad;
#ifdef CONFIG_BAT_NONE
    // If the radio has no built-in battery, print input voltage
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_RIGHT,
              color_white,"%u.%uV", last_state.v_bat/1000, (last_state.v_bat % 1000) /100);
    right -= gfx_getTextWidth(layout.top_font, "00.0V");
#elif CONFIG_SCREEN_HEIGHT > 127
    uint8_t charge = last_state.charge;
    switch (last_state.settings.batteryStyle) {
        case BATTERY_ICON:
            right = _ui_drawTopBatteryIcon(right, charge);
            break;
        case BATTERY_PERCENT:
            right = _ui_drawTopPercent(right, charge);
            break;
        case BATTERY_PERCENT_IN_ICON:
#ifdef CONFIG_BATTERY_PERCENT_ICON
            right = _ui_drawBatteryPercent(right, charge);
#else
            right = _ui_drawTopBatteryIcon(right, charge);
#endif
            break;
        default:
            right = _ui_drawTopPercent(right, charge);
            right = _ui_drawTopBatteryIcon(right - 3, charge);
            break;
    }
#else
    // print battery icon on top bar, use 4 px padding
    uint16_t bat_width = CONFIG_SCREEN_WIDTH / 9;
    uint16_t bat_height = layout.top_h - (layout.status_v_pad * 2);
    point_t bat_pos = {CONFIG_SCREEN_WIDTH - bat_width - layout.horizontal_pad,
                    layout.status_v_pad};
    gfx_drawBattery(bat_pos, bat_width, bat_height, last_state.charge);
    right = bat_pos.x;
#endif
#if CONFIG_SCREEN_HEIGHT > 127
    /* VFO / MEM badge on the right, left of battery (zero overlap with clock) */
    {
        uint8_t th = last_state.settings.uiTheme;
        const char *vmTag = (last_state.ui_screen == MAIN_MEM) ? "MEM" : "VFO";
        uint16_t vw = (uint16_t)(strlen(vmTag) * 6 + 4);
        if (right > vw + 4) {
            right -= vw + 3;
            point_t vpill = { right, 2 };
            color_t vbg = (th == 1) ? (color_t){ 32, 32, 32, 255 }
                        : (th == 2) ? (color_t){ 64, 210, 240, 255 }
                                    : (color_t){ 40, 84, 132, 255 };
            color_t vfg = (th == 2) ? color_black : color_white;
            gfx_drawRect(vpill, vw, (uint16_t)(layout.top_h - 4), vbg, true);
            point_t vt = { (uint16_t)(right + 2), layout.top_pos.y };
            gfx_print(vt, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, vfg, "%s", vmTag);
            right -= 2;
        }
    }
#endif
    // T mode: the talkgroup filter, if the built-in list defines any,
    // yellow while it holds calls back; or a held talkgroup, named as in
    // the calls
#ifdef CONFIG_TETRA
    const char *tgPrefix = NULL;
    char tgName[24] = "";
    color_t tgColor = yellow_fab413;
    if ((last_state.channel.mode == OPMODE_TETRA) && (tetraIds_held() != 0)) {
        tgPrefix = "Hold ";
        _ui_tetraSsiName(tgName, sizeof(tgName), tetraIds_held(),
                         _ui_tetraIsGroup(tetraIds_held()));
    } else if ((last_state.channel.mode == OPMODE_TETRA)
               && (tetraIds_filterCount() > 1)) {
        size_t filter = tetraIds_selectedFilter();
        tgPrefix = "TG ";
        snprintf(tgName, sizeof(tgName), "%s", tetraIds_filterName(filter));
        if (filter == 0)
            tgColor = color_white;
    }
#endif

    topFreeRight = right;

#ifdef CONFIG_TETRA
    if (tgPrefix != NULL)
        _ui_tetraTopText(tgPrefix, tgName, tgColor);
#endif
#ifdef CONFIG_NXDN_RX
    if (last_state.channel.mode == OPMODE_NXDN) {
        uint8_t effRan = (last_state.channel.nxdn.ran != 0)
                             ? last_state.channel.nxdn.ran
                             : last_state.settings.nxdnRan;
        if (effRan != 0) {
            char nxdnTop[16];
            snprintf(nxdnTop, sizeof(nxdnTop), "RAN %u",
                     (unsigned)(effRan - 1u));
            uint16_t w = gfx_getTextWidth(FONT_SIZE_6PT, nxdnTop);
            int x = ((int)CONFIG_SCREEN_WIDTH - w) / 2;
            if (x + w > (int)topFreeRight - 5)
                x = (int)topFreeRight - 5 - w;
            if (x < (int)topFreeLeft + 2)
                x = (int)topFreeLeft + 2;
            point_t pos = { (uint16_t)x, (uint16_t)(layout.top_pos.y - 2) };
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, yellow_fab413,
                      "%s", nxdnTop);
        }
    }
#endif
#ifdef CONFIG_P25
    if (last_state.channel.mode == OPMODE_P25) {
        char p25Top[28] = "";
        color_t p25Col = { 110, 220, 110, 255 };
        uint16_t held = p25Status_heldTg();
        uint16_t effNac = (last_state.channel.p25.rxNac != 0)
                              ? last_state.channel.p25.rxNac
                              : last_state.settings.p25Nac;
        if (held != 0) {
            const char *alias = NULL;
#ifdef CONFIG_CHLIST
            alias = chlist_p25TgName(held, NULL);
#endif
            if (alias != NULL && alias[0] != '\0')
                snprintf(p25Top, sizeof(p25Top), "Hold %.14s", alias);
            else
                snprintf(p25Top, sizeof(p25Top), "Hold %u", (unsigned)held);
            p25Col = yellow_fab413;
        } else if (effNac != 0) {
            snprintf(p25Top, sizeof(p25Top), "NAC %03X",
                     (unsigned)((effNac - 1u) & 0x0FFFu));
        }
        if (p25Top[0] != '\0') {
            uint16_t w = gfx_getTextWidth(FONT_SIZE_6PT, p25Top);
            uint16_t maxW = (topFreeRight > topFreeLeft + 7)
                                ? (topFreeRight - topFreeLeft - 7) : 0;
            size_t len = strlen(p25Top);
            while (len > 4 && w > maxW) {
                p25Top[--len] = '\0';
                w = gfx_getTextWidth(FONT_SIZE_6PT, p25Top);
            }
            int x = ((int)CONFIG_SCREEN_WIDTH - w) / 2;
            if (x + w > (int)topFreeRight - 5)
                x = (int)topFreeRight - 5 - w;
            if (x < (int)topFreeLeft + 2)
                x = (int)topFreeLeft + 2;
            point_t pos = { (uint16_t)x, (uint16_t)(layout.top_pos.y - 2) };
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, p25Col, "%s",
                      p25Top);
        }
    }
#endif
#ifdef CONFIG_YSF
    if (last_state.channel.mode == OPMODE_YSF) {
        uint8_t effDg = (last_state.channel.ysf.rxDgId != 0)
                            ? last_state.channel.ysf.rxDgId
                            : last_state.settings.ysfDgId;
        if (effDg != 0 && effDg <= 99u) {
            char ysfTop[16];
            color_t ysfCol = { 110, 220, 110, 255 };
            snprintf(ysfTop, sizeof(ysfTop), "DG %02u", (unsigned)effDg);
            uint16_t w = gfx_getTextWidth(FONT_SIZE_6PT, ysfTop);
            int x = ((int)CONFIG_SCREEN_WIDTH - w) / 2;
            if (x + w > (int)topFreeRight - 5)
                x = (int)topFreeRight - 5 - w;
            if (x < (int)topFreeLeft + 2)
                x = (int)topFreeLeft + 2;
            point_t pos = { (uint16_t)x, (uint16_t)(layout.top_pos.y - 2) };
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, ysfCol, "%s",
                      ysfTop);
        }
    }
#endif
#ifndef CONFIG_UI_FM_SCREEN
    if ((last_state.channel.mode == OPMODE_FM)
        && last_state.settings.dwEnabled
        && (last_state.settings.dwFreq > 0)) {
        color_t dwCol = ui_state->dw_holding
                            ? (color_t){ 60, 255, 120, 255 }
                            : yellow_fab413;
        const char *dwTag = ui_state->dw_holding ? "DW RX" : "DW";
        point_t pos = { topFreeLeft, layout.top_pos.y };
        gfx_print(pos, layout.top_font, TEXT_ALIGN_LEFT, dwCol, "%s", dwTag);
        topFreeLeft += gfx_getTextWidth(layout.top_font, dwTag) + 4;
    }
#endif
#if CONFIG_SCREEN_HEIGHT <= 127
    if (ui_state->input_locked == true)
      gfx_drawSymbol(layout.top_pos, layout.top_symbol_size, TEXT_ALIGN_LEFT,
                     color_white, SYMBOL_LOCK);
#endif
}

void _ui_drawBankChannel()
{
    // Print Bank number, channel number and Channel name
    uint16_t b = (last_state.bank_enabled) ? last_state.bank : 0;
    gfx_print(layout.line1_pos, layout.line1_font, TEXT_ALIGN_CENTER,
              color_white, "%01d-%03d: %.12s",
              b, last_state.channel_number, last_state.channel.name);
}

const char* _ui_getToneEnabledString(bool tone_tx_enable, bool tone_rx_enable,
        bool use_abbreviation)
{
    const char *strings[2][4] = {
        {
            currentLanguage->None,
            currentLanguage->Encode,
            currentLanguage->Decode,
            currentLanguage->Both,
        }, {
            "N",
            "T",
            "R",
            "B"
        }
    };


    uint8_t index = (tone_rx_enable << 1) | (tone_tx_enable);
    return strings[use_abbreviation][index];
}

void _ui_drawModeInfo(ui_state_t* ui_state)
{
    char bw_str[8] = { 0 };

    switch(last_state.channel.mode)
    {
        case OPMODE_FM:

            // Get Bandwidth string
            if(last_state.channel.bandwidth == BW_12_5)
                sniprintf(bw_str, 8, "NFM");
            else if(last_state.channel.bandwidth == BW_25)
                sniprintf(bw_str, 8, "FM");

            // Get encdec string
            bool tone_tx_enable = last_state.channel.fm.txToneEn;
            bool tone_rx_enable = last_state.channel.fm.rxToneEn;
            // Print Bandwidth, Tone and encdec info
            if (tone_tx_enable || tone_rx_enable)
            {
                char toneStr[12];
                _ui_toneName(toneStr, sizeof(toneStr),
                             last_state.channel.fm.txTone,
                             last_state.channel.txDcs,
                             last_state.channel.txDcsInv);
                gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                          color_white, "%s %s %s", bw_str, toneStr,
                          _ui_getToneEnabledString(tone_tx_enable, tone_rx_enable, true));
            }
            else
            {
                gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                          color_white, "%s", bw_str );
            }
            break;

        case OPMODE_DMR:
            // Print talkgroup
            gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                    color_white, "DMR TG%s", "");
            break;

        #ifdef CONFIG_M17
        case OPMODE_M17:
        {
            // Print M17 Destination ID on line 3 of 3
            rtxStatus_t rtxStatus = rtx_getCurrentStatus();

            if(rtxStatus.lsfOk)
            {
                // Destination address
                gfx_drawSymbol(layout.line2_pos, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                               color_white, SYMBOL_CALL_RECEIVED);

                gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                          color_white, "%s", rtxStatus.M17_dst);

                // Source address
                gfx_drawSymbol(layout.line1_pos, layout.line1_symbol_size, TEXT_ALIGN_LEFT,
                               color_white, SYMBOL_CALL_MADE);

                gfx_print(layout.line1_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                          color_white, "%s", rtxStatus.M17_src);

                // RF link (if present)
                if(rtxStatus.M17_link[0] != '\0')
                {
                    gfx_drawSymbol(layout.line4_pos, layout.line3_symbol_size, TEXT_ALIGN_LEFT,
                                   color_white, SYMBOL_ACCESS_POINT);

                    gfx_print(layout.line4_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                              color_white, "%s", rtxStatus.M17_link);
                }

                // Meta text (if present)
                if(rtxStatus.M17_meta_text[0] != '\0')
                {
                    char msg[14];
                    
                    // Always display current position
                    scrollTextPeek(rtxStatus.M17_meta_text, msg, sizeof(msg),
                                   ui_state->m17_meta_text_scroll_position);
                    // Only advance scroll every 100ms
                    long long now = getTick();
                    if(now - ui_state->m17_meta_text_last_scroll_tick >= 100)
                    {
                        scrollTextAdvance(rtxStatus.M17_meta_text, sizeof(msg),
                                          &ui_state->m17_meta_text_scroll_position);
                        ui_state->m17_meta_text_last_scroll_tick = now;
                    }
                    gfx_print(layout.line3_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                              color_white, "%s", msg);
                }
                // Reflector (if present)
                else if(rtxStatus.M17_refl[0] != '\0')
                {                    
                    gfx_drawSymbol(layout.line3_pos, layout.line4_symbol_size, TEXT_ALIGN_LEFT,
                                   color_white, SYMBOL_NETWORK);

                    gfx_print(layout.line3_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                              color_white, "%s", rtxStatus.M17_refl);
                }
                
                // Reset scroll position when meta text becomes empty
                if(rtxStatus.M17_meta_text[0] == '\0')
                {
                    ui_state->m17_meta_text_scroll_position = 0;
                }
            }
            else
            {
                const char *dst = NULL;
                if(ui_state->edit_mode)
                {
                    dst = ui_state->new_callsign;
                }
                else
                {
                    if(strnlen(rtxStatus.destination_address, 10) == 0)
                        dst = currentLanguage->broadcast;
                    else
                        dst = rtxStatus.destination_address;
                }

                gfx_print(layout.line2_pos, layout.line2_font, TEXT_ALIGN_CENTER,
                          color_white, "M17 #%s", dst);
            }
            break;
        }
        #endif

        #ifdef CONFIG_TETRA
        case OPMODE_TETRA:
            // Drawn by _ui_drawTetraMain()
            break;
        #endif
    }
}

void _ui_drawFrequency()
{
    freq_t freq = platform_getPttStatus() ? last_state.channel.tx_frequency
                                          : last_state.channel.rx_frequency;
    char freq_str[16] = {0};
    sniprintf(freq_str, sizeof(freq_str), "%03lu.%05lu",
              (freq / 1000000lu), (freq % 1000000lu) / 10);

    size_t len = strlen(freq_str);
    char main_str[16] = {0};
    char small_str[3] = {0};
    strncpy(main_str, freq_str, len - 2);
    strncpy(small_str, freq_str + len - 2, 2);

    fontSize_t small_font = FONT_SIZE_5PT;
    if (layout.line3_large_font > FONT_SIZE_6PT)
    {
        small_font = (fontSize_t)(layout.line3_large_font - 2);
    }

    uint16_t main_width = gfx_getTextWidth(layout.line3_large_font, main_str);
    uint16_t small_width = gfx_getTextWidth(small_font, small_str);
    uint16_t total_width = main_width + small_width;
    int16_t start_x = (CONFIG_SCREEN_WIDTH - total_width) / 2;

    point_t main_pos = { (uint16_t)start_x, layout.line3_large_pos.y };
    gfx_print(main_pos, layout.line3_large_font, TEXT_ALIGN_LEFT,
              color_white, "%s", main_str);

    point_t small_pos = { (uint16_t)(start_x + main_width), layout.line3_large_pos.y };
    gfx_print(small_pos, small_font, TEXT_ALIGN_LEFT,
              color_white, "%s", small_str);
}

void _ui_drawVFOMiddleInput(ui_state_t* ui_state)
{
    // Add inserted number to string, skipping "Rx: "/"Tx: " and "."
    uint8_t insert_pos = ui_state->input_position + 3;
    if(ui_state->input_position > 3) insert_pos += 1;
    char input_char = ui_state->input_number + '0';

    if(ui_state->input_set == SET_RX)
    {
        if(ui_state->input_position == 0)
        {
            gfx_print(layout.line2_pos, layout.input_font, TEXT_ALIGN_CENTER,
                      color_white, ">Rx:%03lu.%04lu",
                      (unsigned long)ui_state->new_rx_frequency/1000000,
                      (unsigned long)(ui_state->new_rx_frequency%1000000)/100);
        }
        else
        {
            // Replace Rx frequency with underscorses
            if(ui_state->input_position == 1)
                strcpy(ui_state->new_rx_freq_buf, ">Rx:___.____");
            ui_state->new_rx_freq_buf[insert_pos] = input_char;
            gfx_print(layout.line2_pos, layout.input_font, TEXT_ALIGN_CENTER,
                      color_white, ui_state->new_rx_freq_buf);
        }
        gfx_print(layout.line3_large_pos, layout.input_font, TEXT_ALIGN_CENTER,
                  color_white, " Tx:%03lu.%04lu",
                  (unsigned long)last_state.channel.tx_frequency/1000000,
                  (unsigned long)(last_state.channel.tx_frequency%1000000)/100);
    }
    else if(ui_state->input_set == SET_TX)
    {
        gfx_print(layout.line2_pos, layout.input_font, TEXT_ALIGN_CENTER,
                  color_white, " Rx:%03lu.%04lu",
                  (unsigned long)ui_state->new_rx_frequency/1000000,
                  (unsigned long)(ui_state->new_rx_frequency%1000000)/100);
        // Replace Rx frequency with underscorses
        if(ui_state->input_position == 0)
        {
            gfx_print(layout.line3_large_pos, layout.input_font, TEXT_ALIGN_CENTER,
                      color_white, ">Tx:%03lu.%04lu",
                      (unsigned long)ui_state->new_rx_frequency/1000000,
                      (unsigned long)(ui_state->new_rx_frequency%1000000)/100);
        }
        else
        {
            if(ui_state->input_position == 1)
                strcpy(ui_state->new_tx_freq_buf, ">Tx:___.____");
            ui_state->new_tx_freq_buf[insert_pos] = input_char;
            gfx_print(layout.line3_large_pos, layout.input_font, TEXT_ALIGN_CENTER,
                      color_white, ui_state->new_tx_freq_buf);
        }
    }
}

void _ui_drawMainBottom()
{
    // Squelch bar
    rssi_t   rssi = last_state.rssi;
    uint8_t  squelch = last_state.settings.sqlLevel;
    uint8_t  volume = last_state.volume;
    uint16_t meter_width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
    uint16_t meter_height = layout.bottom_h;
    point_t meter_pos = { layout.horizontal_pad,
                          CONFIG_SCREEN_HEIGHT - meter_height - layout.bottom_pad};
#if CONFIG_SCREEN_HEIGHT > 127
    uint8_t th = last_state.settings.uiTheme;
    static const color_t idNavy = { 11, 36, 68, 255 };
    static const color_t idIce  = { 79, 168, 255, 255 };
    static const color_t dmBg   = {  0,  0,  0, 255 };
    static const color_t dmLine = { 72, 72, 72, 255 };
    static const color_t uvBg   = {  8, 16, 24, 255 };
    static const color_t uvCyan = { 64, 210, 240, 255 };
    point_t footBg = { 0, (uint16_t)(meter_pos.y - 2) };
    gfx_drawRect(footBg, CONFIG_SCREEN_WIDTH,
                 (uint16_t)(CONFIG_SCREEN_HEIGHT - footBg.y),
                 (th == 1) ? dmBg : ((th == 2) ? uvBg : idNavy), true);
    gfx_drawRect(footBg, CONFIG_SCREEN_WIDTH, 1,
                 (th == 1) ? dmLine : ((th == 2) ? uvCyan : idIce), true);
#endif
    uint8_t mic_level = platform_getMicLevel();
    switch(last_state.channel.mode)
    {
        case OPMODE_FM:
            gfx_drawSmeter(meter_pos,
                           meter_width,
                           meter_height,
                           rssi,
                           squelch,
                           volume,
                           true,
                           yellow_fab413);
            break;
        case OPMODE_DMR:
            gfx_drawSmeterLevel(meter_pos,
                                meter_width,
                                meter_height,
                                rssi,
                                mic_level,
                                volume,
                                true);
            break;
        #ifdef CONFIG_M17
        case OPMODE_M17:
            gfx_drawSmeterLevel(meter_pos,
                                meter_width,
                                meter_height,
                                rssi,
                                mic_level,
                                volume,
                                true);
            break;
        #endif
        #ifdef CONFIG_TETRA
        case OPMODE_TETRA:
            _ui_drawTetraMeter(meter_pos, meter_width, meter_height, rssi,
                               volume);
            (void) mic_level;
            break;
        #endif
        #if defined(CONFIG_POCSAG) || defined(CONFIG_TETRAPOL)
        #ifdef CONFIG_POCSAG
        case OPMODE_POCSAG:
        #endif
        #ifdef CONFIG_TETRAPOL
        case OPMODE_TETRAPOL:
        #endif
        {
            extern void ui_drawPocsagSmeter(point_t pos, uint16_t width,
                                            uint16_t height, rssi_t rssi);
            ui_drawPocsagSmeter(meter_pos, meter_width, meter_height, rssi);
            (void) mic_level;
            (void) volume;
            break;
        }
        #endif
    }
}

#ifdef CONFIG_UI_FM_SCREEN
extern void _ui_drawFmMain(ui_state_t *ui_state, bool memory);
#ifdef CONFIG_M17
extern void _ui_drawM17Main(ui_state_t *ui_state, bool memory);
#endif
#endif
#ifdef CONFIG_DMR_RX
extern void _ui_drawDmrMain(ui_state_t *ui_state, bool memory);
#endif
#ifdef CONFIG_NXDN_RX
extern void _ui_drawNxdnMain(ui_state_t *ui_state, bool memory);
#endif
#ifdef CONFIG_P25
extern void _ui_drawP25Main(ui_state_t *ui_state, bool memory);
#endif
#ifdef CONFIG_YSF
extern void _ui_drawYsfMain(ui_state_t *ui_state, bool memory);
#endif
#ifdef CONFIG_DSTAR
extern void _ui_drawDstarMain(ui_state_t *ui_state, bool memory);
#endif
#ifdef CONFIG_POCSAG
extern void _ui_drawPocsagMain(ui_state_t *ui_state, bool memory);
#endif
#ifdef CONFIG_TETRAPOL
extern void _ui_drawTetrapolMain(ui_state_t *ui_state, bool memory);
#endif

/**
 * Main screens drawn by ui_modes.c: FM, AM, AUTO, M17, DMR, NXDN, P25, YSF, D-STAR, POCSAG.
 *
 * @return true if drawn.
 */
static bool _ui_drawModeMain(ui_state_t *ui_state, bool memory)
{
    switch(last_state.channel.mode)
    {
        #ifdef CONFIG_UI_FM_SCREEN
        case OPMODE_FM:
        case OPMODE_AM:
        case OPMODE_AUTO:
            _ui_drawFmMain(ui_state, memory);
            return true;
        #endif
        #ifdef CONFIG_DMR_RX
        case OPMODE_DMR:
            _ui_drawDmrMain(ui_state, memory);
            return true;
        #endif
        #ifdef CONFIG_NXDN_RX
        case OPMODE_NXDN:
            _ui_drawNxdnMain(ui_state, memory);
            return true;
        #endif
        #ifdef CONFIG_P25
        case OPMODE_P25:
            _ui_drawP25Main(ui_state, memory);
            return true;
        #endif
        #ifdef CONFIG_YSF
        case OPMODE_YSF:
            _ui_drawYsfMain(ui_state, memory);
            return true;
        #endif
        #ifdef CONFIG_DSTAR
        case OPMODE_DSTAR:
            _ui_drawDstarMain(ui_state, memory);
            return true;
        #endif
        #ifdef CONFIG_POCSAG
        case OPMODE_POCSAG:
            _ui_drawPocsagMain(ui_state, memory);
            return true;
        #endif
        #ifdef CONFIG_TETRAPOL
        case OPMODE_TETRAPOL:
            _ui_drawTetrapolMain(ui_state, memory);
            return true;
        #endif
        #if defined(CONFIG_UI_FM_SCREEN) && defined(CONFIG_M17)
        case OPMODE_M17:
            _ui_drawM17Main(ui_state, memory);
            return true;
        #endif
        default:
            (void) ui_state;
            (void) memory;
            return false;
    }
}

void _ui_drawMainVFO(ui_state_t* ui_state)
{
    gfx_clearScreen();
    if (last_state.settings.uiTheme == 2) {
        static const color_t uvBg = { 8, 16, 24, 255 };
        point_t o = { 0, 0 };
        gfx_drawRect(o, CONFIG_SCREEN_WIDTH, CONFIG_SCREEN_HEIGHT, uvBg, true);
    }
    #ifdef CONFIG_TETRA
    _ui_drawTetraAlarm();
    #endif
    _ui_drawMainTop(ui_state);
    #ifdef CONFIG_TETRA
    if(last_state.channel.mode == OPMODE_TETRA)
    {
        _ui_drawTetraMain(ui_state, false);
        _ui_drawMainBottom();
        return;
    }
    #endif
    if(_ui_drawModeMain(ui_state, false))
        return;
    _ui_drawModeInfo(ui_state);

    // Show VFO frequency unless the mode shows a call (M17 LSF)
    if(_ui_callShown() == false)
        _ui_drawFrequency();

    _ui_drawMainBottom();
}

#ifdef CONFIG_UI_FM_SCREEN
/**
 * The frequency being typed, in place of the big line of the VFO screen:
 * the digits typed so far, a dash under each one still to type.
 */
static void _ui_drawFreqEntry(const ui_state_t *ui_state)
{
    const fontSize_t font = FONT_SIZE_16PT;
    point_t pos = layout.line3_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    pos.y -= 6; /* As the big line of the FM and T screens */
#endif
    uint16_t h = gfx_getFontHeight(font);
    uint16_t wd = gfx_getTextWidth(font, "0");
    uint16_t wp = gfx_getTextWidth(font, ".");

    point_t box = { 0, (int16_t)(pos.y - h + 4) };
    gfx_drawRect(box, CONFIG_SCREEN_WIDTH, h, color_black, true);

    uint32_t place = 100;
    for (uint8_t i = 1; i < FREQ_DIGITS; i++)
        place *= 10;

    int x = ((int)CONFIG_SCREEN_WIDTH - FREQ_DIGITS * wd - wp) / 2;
    pos.x = (uint16_t)(x < 0 ? 0 : x);
    for (uint8_t i = 1; i <= FREQ_DIGITS; i++) {
        if (i == 4) {
            gfx_print(pos, font, TEXT_ALIGN_LEFT, yellow_fab413, ".");
            pos.x += wp;
        }
        if (i <= ui_state->input_position) {
            gfx_print(pos, font, TEXT_ALIGN_LEFT, yellow_fab413, "%u",
                      (unsigned)(ui_state->new_rx_frequency / place % 10));
        } else {
            point_t dash = { (uint16_t)(pos.x + 2), (uint16_t)(pos.y + 1) };
            gfx_drawRect(dash, wd - 4, 3, yellow_fab413, true);
        }
        pos.x += wd;
        place /= 10;
    }
}
#endif

void _ui_drawMainVFOInput(ui_state_t* ui_state)
{
#ifdef CONFIG_UI_FM_SCREEN
    // The VFO screen as it is, the frequency being typed over it
    _ui_drawMainVFO(ui_state);
    _ui_drawFreqEntry(ui_state);
    return;
#endif
    gfx_clearScreen();
    _ui_drawMainTop(ui_state);
    _ui_drawVFOMiddleInput(ui_state);
    _ui_drawMainBottom();
}

/**
 * The memory channel number being typed, over the middle of the screen.
 */
static void _ui_drawChannelEntry(const ui_state_t *ui_state)
{
    if (ui_state->ch_entry_digits == 0)
        return;

    uint16_t h = gfx_getFontHeight(layout.line3_large_font);
    point_t box = { 0, (int16_t)(layout.line3_large_pos.y - h - 8) };

    gfx_drawRect(box, CONFIG_SCREEN_WIDTH, h + 10, color_black, true);
    gfx_print(layout.line3_large_pos, layout.line3_large_font,
              TEXT_ALIGN_CENTER, yellow_fab413, "Ch %u", ui_state->ch_entry);
}

void _ui_drawMainMEM(ui_state_t* ui_state)
{
    gfx_clearScreen();
    if (last_state.settings.uiTheme == 2) {
        static const color_t uvBg = { 8, 16, 24, 255 };
        point_t o = { 0, 0 };
        gfx_drawRect(o, CONFIG_SCREEN_WIDTH, CONFIG_SCREEN_HEIGHT, uvBg, true);
    }
    #ifdef CONFIG_TETRA
    _ui_drawTetraAlarm();
    #endif
    _ui_drawMainTop(ui_state);
    #ifdef CONFIG_TETRA
    if(last_state.channel.mode == OPMODE_TETRA)
    {
        _ui_drawTetraMain(ui_state, true);
        _ui_drawMainBottom();
        _ui_drawChannelEntry(ui_state);
        return;
    }
    #endif
    if(_ui_drawModeMain(ui_state, true))
    {
        _ui_drawChannelEntry(ui_state);
        return;
    }
    _ui_drawModeInfo(ui_state);

    // Show channel data unless the mode shows a call (M17 LSF)
    if(_ui_callShown() == false)
    {
        _ui_drawBankChannel();
        _ui_drawFrequency();
    }

    _ui_drawMainBottom();
    _ui_drawChannelEntry(ui_state);
}
