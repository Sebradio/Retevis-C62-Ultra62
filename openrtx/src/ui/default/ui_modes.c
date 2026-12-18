/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Main screens of FM (CONFIG_UI_FM_SCREEN) and of DMR receive
 * (CONFIG_DMR_RX), drawn like the TETRA ones: the station large, what is
 * heard above it, and a meter of labelled bars at the bottom. For colour
 * screens of 128 lines or more.
 */

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "ui/ui_default.h"
#include "ui/utils.h"
#include "ui/ui_strings.h"

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX) \
    || defined(CONFIG_P25) || defined(CONFIG_YSF) || defined(CONFIG_DSTAR) \
    || defined(CONFIG_SCAN)

#include "core/utils.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "rtx/rtx.h"
#include "interfaces/audio.h"
#include "core/bcast.h"
#include "core/dtmf.h"
#include "core/replay.h"
#ifdef CONFIG_FAST_COPY
#include "core/fast_copy.h"
#endif
#ifdef CONFIG_SPECTRUM
#include "core/spectrum.h"
#endif
#ifdef CONFIG_APRS
#include "core/aprs.h"
#endif
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#endif
#ifdef CONFIG_DMR_RX
#include "protocols/DMR/DmrStatus.h"
#ifdef CONFIG_DMR_TX
#include "protocols/DMR/DmrTx.h"
#endif
#ifdef CONFIG_NXDN_TX
#include "protocols/NXDN/NxdnTx.h"
#endif
#ifdef CONFIG_NXDN_RX
#include "protocols/NXDN/NxdnStatus.h"
#endif
#endif
#ifdef CONFIG_P25
#include "protocols/P25/P25Status.h"
#ifdef CONFIG_P25_TX
#include "protocols/P25/P25Tx.h"
#endif
#endif
#ifdef CONFIG_YSF
#include "protocols/YSF/YsfStatus.h"
#ifdef CONFIG_YSF_TX
#include "protocols/YSF/YsfTx.h"
#endif
#endif
#ifdef CONFIG_DSTAR
#include "protocols/DSTAR/DstarStatus.h"
#ifdef CONFIG_DSTAR_TX
#include "protocols/DSTAR/DstarTx.h"
#endif
#endif
#ifdef CONFIG_POCSAG
#include "protocols/POCSAG/Pocsag.h"
#endif
#ifdef CONFIG_TETRAPOL
#include "protocols/TETRAPOL/Tetrapol.h"
#endif
#include "core/zones.h"
#ifdef UI_CALL_HISTORY
#include "protocols/TETRA/TetraCallStore.h"
#endif

/* Colours, as on the TETRA screens */
static const color_t mdGroup = { 90, 200, 255, 255 };  /* Sky blue */
static const color_t mdPlace = { 110, 220, 110, 255 }; /* Green */
static const color_t mdVoice = { 60, 255, 120, 255 };  /* Bright green */
static const color_t mdTalk = { 255, 191, 0, 255 };    /* Amber */
static const color_t mdMuted = { 150, 150, 150, 255 }; /* Grey */
static const color_t mdWarn = { 255, 150, 30, 255 };   /* Orange */
static const color_t mdTx = { 240, 60, 50, 255 };      /* Red */
static const color_t mdTrack = { 45, 45, 45, 255 };
static const color_t mdGood = { 60, 230, 90, 255 };
static const color_t mdFair = { 250, 200, 40, 255 };
static const color_t mdPoor = { 240, 60, 50, 255 };

/** Adapt accent colours to active theme (0=Classique, 1=DM32 Dark, 2=UV-K1 F4HWN) */
static color_t _ui_mdInk(color_t c)
{
    uint8_t th = last_state.settings.uiTheme;
    if (th == 0)
        return c;
    if (th == 1) {
        /* DM32 Dark (radiofoundry UI_THEME_DARK exact RGB palette) */
        if (c.r == mdTx.r && c.g == mdTx.g)       return (color_t){ 224,  32,  32, 255 };
        if (c.r == mdVoice.r && c.g == mdVoice.g) return (color_t){  40, 184,  72, 255 };
        if (c.r == mdGroup.r && c.g == mdGroup.g) return (color_t){  64, 140, 255, 255 };
        if (c.r == mdMuted.r && c.g == mdMuted.g) return (color_t){ 168, 168, 168, 255 };
        if (c.r == mdWarn.r && c.g == mdWarn.g)   return (color_t){ 240, 168,   0, 255 };
        return c;
    }
    /* UV-K1 F4HWN (high-contrast LCD cyan/ice palette) */
    if (c.r == mdGroup.r && c.g == mdGroup.g) return (color_t){  64, 210, 240, 255 };
    if (c.r == mdMuted.r && c.g == mdMuted.g) return (color_t){ 150, 185, 205, 255 };
    return c;
}

/** Traffic light colour of a reading */
static color_t _ui_mdTraffic(unsigned value, unsigned good, unsigned fair)
{
    if (value >= good)
        return mdGood;
    if (value >= fair)
        return mdFair;
    return mdPoor;
}

/**
 * Width of a text in pixels, measured a few letters at a time:
 * gfx_getTextWidth() stops counting at the screen width.
 */
static uint16_t _ui_mdTextWidth(fontSize_t font, const char *text)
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

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX) \
    || defined(CONFIG_P25) || defined(CONFIG_YSF) || defined(CONFIG_DSTAR)
/** Shorten a text, in place, until it fits in width pixels */
static void _ui_mdFit(char *text, fontSize_t font, uint16_t width)
{
    size_t n = strlen(text);

    while (n > 0 && _ui_mdTextWidth(font, text) > width)
        text[--n] = '\0';
}

/**
 * A large line, centred: an optional prefix in its colour, then the text,
 * in the largest font up to the given one that fits the screen, less a
 * margin on each side (for a symbol).
 */
/* Columns a shrunken large line is drawn in, to look bold (_ui_mdBigLine) */
#define BIG_BOLD_WIDTH 2

static void _ui_mdBigLine(point_t pos, fontSize_t largest, uint16_t margin,
                          const char *prefix, color_t cp, const char *text,
                          color_t ct)
{
    static const fontSize_t fonts[] = { FONT_SIZE_16PT, FONT_SIZE_12PT,
                                        FONT_SIZE_10PT, FONT_SIZE_8PT };
    uint16_t room = CONFIG_SCREEN_WIDTH - 2 * (layout.horizontal_pad + margin);
    fontSize_t font = FONT_SIZE_8PT;
    uint16_t wp = 0, wt = 0;
    char fitted[40];

    /*
     * A text that does not fit the largest font takes a smaller one, drawn
     * a few times a pixel apart: as heavy as the largest (the fonts have no
     * bold), a pixel wider
     */
    uint16_t bold = 0;
    snprintf(fitted, sizeof(fitted), "%s", text);
    for (size_t i = 0; i < sizeof(fonts) / sizeof(fonts[0]); i++) {
        if (fonts[i] > largest)
            continue;
        font = fonts[i];
        bold = (font < largest) ? BIG_BOLD_WIDTH - 1 : 0;
        wp = (prefix != NULL) ? _ui_mdTextWidth(font, prefix) : 0;
        wt = _ui_mdTextWidth(font, fitted) + bold;
        if (wp + wt <= room)
            break;
    }
    if (wp + wt > room) {
        _ui_mdFit(fitted, font, room - wp - bold);
        wt = _ui_mdTextWidth(font, fitted) + bold;
    }

    int x = ((int)CONFIG_SCREEN_WIDTH - wp - wt) / 2;
    pos.x = (uint16_t)(x < 0 ? 0 : x);
    color_t cpi = _ui_mdInk(cp);
    color_t cti = _ui_mdInk(ct);
    if (prefix != NULL)
        gfx_print(pos, font, TEXT_ALIGN_LEFT, cpi, "%s", prefix);
    pos.x += wp;
    gfx_print(pos, font, TEXT_ALIGN_LEFT, cti, "%s", fitted);
    if (bold) {
        /* Two columns, two rows: strokes about as thick as the largest font's */
        point_t at = pos;
        for (uint16_t dy = 0; dy <= 1; dy++) {
            for (uint16_t dx = 0; dx < BIG_BOLD_WIDTH; dx++) {
                if (dx == 0 && dy == 0)
                    continue;
                at.x = (uint16_t)(pos.x + dx);
                at.y = (uint16_t)(pos.y + dy);
                gfx_print(at, font, TEXT_ALIGN_LEFT, cti, "%s", fitted);
            }
        }
    }
}

/** Pieces of a line of text, each in its colour */
struct mdPiece {
    char text[24];
    color_t color;
};

/** Print pieces centred on a line, two spaces apart */
static void _ui_mdPieces(point_t pos, fontSize_t font, const struct mdPiece *p,
                         size_t n)
{
    uint16_t gap = _ui_mdTextWidth(font, "  ");
    uint16_t total = 0;

    for (size_t i = 0; i < n; i++)
        total += _ui_mdTextWidth(font, p[i].text) + ((i > 0) ? gap : 0);

    int x = ((int)CONFIG_SCREEN_WIDTH - total) / 2;
    pos.x = (uint16_t)(x < 0 ? 0 : x);
    for (size_t i = 0; i < n; i++) {
        if (i > 0)
            pos.x += gap;
        gfx_print(pos, font, TEXT_ALIGN_LEFT, _ui_mdInk(p[i].color), "%s",
                  p[i].text);
        pos.x += _ui_mdTextWidth(font, p[i].text);
    }
}
#endif

#if defined(CONFIG_DMR_RX) || defined(CONFIG_NXDN_RX) \
    || defined(CONFIG_P25) || defined(CONFIG_YSF) || defined(CONFIG_DSTAR)
/**
 * The DMR, NXDN, P25 and YSF "last heard" line, too wide for the screen
 * (a long name): "ago" goes first, then the mode, then the colour code,
 * RAN, NAC or DG-ID; the caller stays.
 *
 * @return the pieces left.
 */
static size_t _ui_mdFitHeard(struct mdPiece *p, size_t n)
{
    for (int step = 0; step < 3; step++) {
        uint16_t gap = _ui_mdTextWidth(FONT_SIZE_6PT, "  ");
        uint16_t total = 0;
        for (size_t i = 0; i < n; i++)
            total += _ui_mdTextWidth(FONT_SIZE_6PT, p[i].text)
                   + ((i > 0) ? gap : 0);
        if (total <= CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad)
            break;
        if (step == 0) {
            for (size_t i = 0; i < n; i++) {
                char *ago = strstr(p[i].text, " ago");
                if (ago != NULL)
                    *ago = '\0';
            }
        } else if (step == 1 && n > 1) {
            memmove(&p[0], &p[1], (n - 1) * sizeof(p[0]));
            n--;
        } else if (step == 2 && n > 1
                   && (strncmp(p[n - 1].text, "CC", 2) == 0
                       || strncmp(p[n - 1].text, "RAN", 3) == 0
                       || strncmp(p[n - 1].text, "NAC", 3) == 0
                       || strncmp(p[n - 1].text, "DG", 2) == 0)) {
            n--;
        }
    }
    return n;
}
#endif

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX) \
    || defined(CONFIG_P25) || defined(CONFIG_YSF) || defined(CONFIG_DSTAR)
/** Format compact power string ("5W" / "2.5W" / "RX only") */
static void _ui_mdPowerStr(char *buf, size_t len, const channel_t *ch)
{
    if (ch->rx_only) {
        snprintf(buf, len, "RX only");
        return;
    }
    uint32_t mw = ch->power;
    if (mw % 1000u == 0)
        snprintf(buf, len, "%luW", (unsigned long)(mw / 1000u));
    else
        snprintf(buf, len, "%lu.%luW", (unsigned long)(mw / 1000u),
                 (unsigned long)(mw % 1000u / 100u));
}
#endif

/**
 * One labelled bar of the meter: the label on the left, then a track
 * filled to value / max.
 */
static void _ui_mdDrawGradSigBar(point_t pos, uint16_t width, uint16_t height,
                                 uint16_t labelWidth, unsigned value,
                                 unsigned max)
{
    static const color_t colLow  = {  56, 189, 248, 255 }; /* Cyan S1..S4 */
    static const color_t colMid  = {  74, 222, 128, 255 }; /* Vert S5..S8 */
    static const color_t colS9   = { 250, 180,  19, 255 }; /* Ambre S9 */
    static const color_t colHigh = { 248,  90,  90, 255 }; /* Rouge +10/+20 */

    point_t text = { pos.x, (uint16_t)(pos.y + height) };
    point_t bar  = { (uint16_t)(pos.x + labelWidth), pos.y };
    uint16_t barWidth = width - labelWidth;
    unsigned segs = (max > 0) ? max : 11u;

    uint8_t th = last_state.settings.uiTheme;

    if (th == 2) {
        /* UV-K1 F4HWN S-meter aligned with C62 rssiToSlevel() + real dBm readout */
        int rssi = (int)last_state.rssi;
        int sl = (int)rssiToSlevel(last_state.rssi);
        int sUnit = (sl > 9) ? 9 : sl;
        int overDb = (rssi > -73) ? (rssi + 73) : 0;
        if (overDb > 40) overDb = 40;
        int overBars = overDb / 10;
        int totalBars = sUnit + overBars; /* 0..13 */

        char sBuf[16];
        if (overBars == 0)
            snprintf(sBuf, sizeof(sBuf), "%ddBm S%d", rssi, sUnit);
        else
            snprintf(sBuf, sizeof(sBuf), "%ddBm+%02d", rssi, overDb);
        color_t txtCol = (overBars > 0) ? (color_t){ 248, 70, 70, 255 }
                                        : (color_t){ 220, 248, 255, 255 };
        point_t tp = { pos.x, (uint16_t)(pos.y + height) };
        gfx_print(tp, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, txtCol, "%s", sBuf);

        uint16_t bx = (uint16_t)(pos.x + 68);
        uint16_t bw = (width > 68) ? (uint16_t)(width - 68) : 40;
        const int nBars = 13;
        for (int i = 0; i < nBars; i++) {
            uint16_t x0 = (uint16_t)(bx + (uint32_t)i * bw / nBars);
            uint16_t x1 = (uint16_t)(bx + (uint32_t)(i + 1) * bw / nBars);
            uint16_t sw = (x1 > x0 + 1u) ? (uint16_t)(x1 - x0 - 1u) : 1u;
            uint16_t bh = (i < 9) ? (uint16_t)(2 + ((height > 2 ? height - 2 : 1) * (i + 1)) / 9)
                                  : height;
            if (bh > height) bh = height;
            uint16_t by = (uint16_t)(pos.y + height - bh);
            point_t bp = { x0, by };
            if (i < totalBars) {
                if (i < 9) {
                    color_t c = (i < 4) ? (color_t){ 64, 210, 240, 255 }
                                        : (color_t){ 60, 235, 130, 255 };
                    gfx_drawRect(bp, sw, bh, c, true);
                } else {
                    /* Iconic F4HWN hollow framed bar for +10..+40 over S9 */
                    gfx_drawRect(bp, sw, bh, (color_t){ 248, 60, 60, 255 }, false);
                }
            } else {
                point_t base = { x0, (uint16_t)(pos.y + height - 1) };
                gfx_drawRect(base, sw, 1, (color_t){ 36, 58, 72, 255 }, true);
            }
        }
        return;
    }

    color_t trackCol = (th == 1) ? (color_t){ 32, 32, 32, 255 } : mdTrack;
    color_t lblCol   = _ui_mdInk(mdMuted);
    gfx_print(text, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, lblCol, "SIG");
    if (value > segs)
        value = segs;

    for (unsigned i = 0; i < segs; i++) {
        uint16_t x0 = (uint16_t)(bar.x + (uint32_t)i * barWidth / segs);
        uint16_t x1 = (uint16_t)(bar.x + (uint32_t)(i + 1u) * barWidth / segs);
        uint16_t sw = (x1 > x0 + 1u) ? (uint16_t)(x1 - x0 - 1u) : 1u;
        color_t c = trackCol;
        if (i < value) {
            if (th == 1) {
                /* DM32 Dark clean RX green -> amber -> red */
                c = (i < 8u) ? (color_t){ 40, 184, 72, 255 }
                  : (i == 8u) ? (color_t){ 240, 168, 0, 255 }
                              : (color_t){ 224, 32, 32, 255 };
            } else {
                c = (i < 4u) ? colLow
                  : (i < 8u) ? colMid
                  : (i == 8u) ? colS9 : colHigh;
            }
        }
        point_t sp = { x0, bar.y };
        gfx_drawRect(sp, sw, height, c, true);
        /* Graduation tick on S1, S3, S5, S7, S9, +20 */
        if ((i % 2u == 0u) || (i == segs - 1u)) {
            point_t t0 = { x0, (uint16_t)(bar.y + height) };
            point_t t1 = { x0, (uint16_t)(bar.y + height + 1u) };
            gfx_drawLine(t0, t1, lblCol);
        }
    }
}

void ui_drawVintageSmeter(point_t pos, uint16_t width, uint16_t height,
                          unsigned slevel, unsigned maxS, unsigned mark,
                          bool tx)
{
    uint8_t th = last_state.settings.uiTheme;
    color_t dialBg     = (th == 1) ? (color_t){  12,  12,  12, 255 }
                       : (th == 2) ? (color_t){   8,  18,  28, 255 }
                                   : (color_t){  18,  22,  30, 255 };
    color_t dialBorder = (th == 1) ? (color_t){  72,  72,  72, 255 }
                       : (th == 2) ? (color_t){  64, 210, 240, 255 }
                                   : (color_t){ 195, 170, 110, 255 };
    color_t arcNorm    = (th == 1) ? (color_t){  40, 184,  72, 255 }
                       : (th == 2) ? (color_t){  64, 210, 240, 255 }
                                   : (color_t){  74, 222, 128, 255 };
    color_t arcOver    = (color_t){ 240,  55,  55, 255 };
    color_t needleCol  = (slevel >= 9u) ? arcOver : (color_t){ 255, 150, 45, 255 };

    /* Slightly taller dial (+5 px upwards) for sharper scale & labels */
    if (pos.y > 5u) {
        pos.y -= 5u;
        height += 5u;
    }

    if (maxS == 0u)
        maxS = 11u;
    if (slevel > maxS)
        slevel = maxS;

    gfx_drawRect(pos, width, height, dialBg, true);
    gfx_drawRect(pos, width, height, dialBorder, false);

    float cx  = (float)pos.x + (float)width * 0.5f;
    float cy  = (float)pos.y + (float)height + 14.0f;
    float r   = (float)height + 10.0f;
    float rIn = r - ((float)height - 5.0f);
    if (rIn < 6.0f)
        rIn = 6.0f;

    const float aMin = -0.92f;
    const float aMax =  0.92f;

    /* Continuous fine arc + 33 graduated ticks */
    for (unsigned i = 0; i <= 33u; i++) {
        float a  = aMin + (aMax - aMin) * ((float)i / 33.0f);
        float sa = sinf(a);
        float ca = cosf(a);
        color_t ac = (i >= 27u) ? arcOver : arcNorm;
        bool major = (i % 6u == 0u) || (i == 27u) || (i == 33u);
        float tickLen = major ? 5.0f : 2.5f;
        point_t p0 = { (uint16_t)(cx + r * sa), (uint16_t)(cy - r * ca) };
        point_t p1 = { (uint16_t)(cx + (r - tickLen) * sa),
                       (uint16_t)(cy - (r - tickLen) * ca) };
        gfx_drawLine(p0, p1, ac);
    }

    /* Numeric scale graduations (1 3 5 7 9 +) */
    static const struct { unsigned idx; const char *lbl; bool red; } sc[] = {
        {  3u, "1", false }, {  9u, "3", false }, { 15u, "5", false },
        { 21u, "7", false }, { 27u, "9", true  }, { 33u, "+", true  },
    };
    for (size_t k = 0; k < sizeof(sc) / sizeof(sc[0]); k++) {
        float a = aMin + (aMax - aMin) * ((float)sc[k].idx / 33.0f);
        float rLbl = r - 10.5f;
        point_t lp = { (uint16_t)(cx + rLbl * sinf(a)),
                       (uint16_t)(cy - rLbl * cosf(a) + 3.0f) };
        gfx_print(lp, FONT_SIZE_5PT, TEXT_ALIGN_CENTER,
                  sc[k].red ? arcOver : arcNorm, "%s", sc[k].lbl);
    }

    /* Squelch marker on arc */
    if (mark > 0u && mark <= maxS) {
        float ma = aMin + (aMax - aMin) * ((float)mark / (float)maxS);
        color_t sqlCol = yellow_fab413;
        point_t m0 = { (uint16_t)(cx + (r + 1.0f) * sinf(ma)),
                       (uint16_t)(cy - (r + 1.0f) * cosf(ma)) };
        point_t m1 = { (uint16_t)(cx + (r - 6.0f) * sinf(ma)),
                       (uint16_t)(cy - (r - 6.0f) * cosf(ma)) };
        gfx_drawLine(m0, m1, sqlCol);
    }

    /* Sharp pivoting needle */
    float na  = aMin + (aMax - aMin) * ((float)slevel / (float)maxS);
    float nsa = sinf(na);
    float nca = cosf(na);
    point_t nb = { (uint16_t)(cx + rIn * nsa), (uint16_t)(cy - rIn * nca) };
    point_t nt = { (uint16_t)(cx + (r - 1.5f) * nsa),
                   (uint16_t)(cy - (r - 1.5f) * nca) };
    gfx_drawLine(nb, nt, needleCol);
    nb.x++;
    nt.x++;
    gfx_drawLine(nb, nt, needleCol);

    /* Larger corner readouts (red at strong signal >= S9) */
    point_t lPos = { (uint16_t)(pos.x + 3u), (uint16_t)(pos.y + 9u) };
    gfx_print(lPos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, dialBorder,
              tx ? "TX" : "SIG");
    point_t sPos = { (uint16_t)(pos.x + 3u), (uint16_t)(pos.y + height - 3u) };
    if (slevel <= 9u)
        gfx_print(sPos, FONT_SIZE_8PT, TEXT_ALIGN_LEFT,
                  (slevel >= 9u) ? arcOver : arcNorm, "S%u", slevel);
    else
        gfx_print(sPos, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, arcOver,
                  "+%u", (slevel - 9u) * 10u);
    point_t rPos = { (uint16_t)(pos.x + width - 3u),
                     (uint16_t)(pos.y + height - 3u) };
    gfx_print(rPos, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT, arcOver, "+20");
}

void ui_drawPocsagSmeter(point_t pos, uint16_t width, uint16_t height,
                         rssi_t rssi)
{
    unsigned slevel = rssiToSlevel(rssi);
    if (last_state.settings.smeterStyle) {
        ui_drawVintageSmeter(pos, width, height, slevel, 11, 0, false);
        return;
    }
    uint16_t label = gfx_getTextWidth(FONT_SIZE_6PT, "S9+") + 3u;
    uint16_t barH  = (height > 6u) ? (uint16_t)(height - 4u) : height;
    point_t bp = { pos.x, (uint16_t)(pos.y + 2u) };
    _ui_mdDrawGradSigBar(bp, width, barH, label, slevel, 11u);
    /* Red readout on the left when strong signal >= S9 */
    uint8_t th = last_state.settings.uiTheme;
    color_t sc = (slevel >= 9u) ? (color_t){ 248, 50, 50, 255 } : color_white;
    color_t bg = (th == 1) ? (color_t){ 0, 0, 0, 255 }
               : (th == 2) ? (color_t){ 8, 16, 24, 255 }
                           : (color_t){ 11, 36, 68, 255 };
    point_t sp = { pos.x, (uint16_t)(bp.y + barH - 1u) };
    point_t clr = { pos.x, bp.y };
    gfx_drawRect(clr, (uint16_t)(label - 1u), (uint16_t)(barH + 1u), bg, true);
    if (slevel <= 9u)
        gfx_print(sp, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, sc, "S%u", slevel);
    else
        gfx_print(sp, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, sc, "+%u",
                  (slevel - 9u) * 10u);
}

static void _ui_mdBar(point_t pos, uint16_t width, uint16_t height,
                      uint16_t labelWidth, const char *label, unsigned value,
                      unsigned max, color_t color)
{
    if (strcmp(label, "SIG") == 0) {
        _ui_mdDrawGradSigBar(pos, width, height, labelWidth, value, max);
        return;
    }
    point_t text = { pos.x, (uint16_t)(pos.y + height) };
    point_t bar = { (uint16_t)(pos.x + labelWidth), pos.y };
    uint16_t barWidth = width - labelWidth;

    uint8_t th = last_state.settings.uiTheme;
    gfx_print(text, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, _ui_mdInk(mdMuted), "%s",
              label);
    gfx_drawRect(bar, barWidth, height,
                 (th == 1) ? (color_t){ 32, 32, 32, 255 } : mdTrack, true);
    if (value > max)
        value = max;
    if (value != 0)
        gfx_drawRect(bar, (uint16_t)(barWidth * value / max), height,
                     _ui_mdInk(color), true);
}

/** Where the meter goes: as the S-meter of the other modes */
static void _ui_mdMeterArea(point_t *pos, uint16_t *width, uint16_t *height)
{
    *width = CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad;
    *height = layout.bottom_h;
    pos->x = layout.horizontal_pad;
    pos->y = CONFIG_SCREEN_HEIGHT - *height - layout.bottom_pad;
}

/*
 * The microphone's level for its bar, in decibels as a recording meter:
 * speech sits far below full scale (peaks of 1500 to 5000 of 32767 logged,
 * -27 to -16 dB), and on a straight scale the bar barely moved. Empty at
 * MIC_BAR_FLOOR_DB, full at MIC_BAR_TOP_DB below full scale: normal speech
 * fills it about half to nine tenths.
 */
#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_TX) \
    || defined(CONFIG_NXDN_TX) || defined(CONFIG_P25_TX) \
    || defined(CONFIG_YSF_TX) || defined(CONFIG_DSTAR_TX)
#define MIC_BAR_FLOOR_DB 44.0f
#define MIC_BAR_TOP_DB 14.0f

static unsigned _ui_micBar(void)
{
    unsigned level = platform_getMicLevel(); /* Peak / 128, 0 to 255 */
    if (level == 0)
        return 0;
    float db = 20.0f * log10f((float)level / 255.0f);
    float bar = (db + MIC_BAR_FLOOR_DB) / (MIC_BAR_FLOOR_DB - MIC_BAR_TOP_DB)
              * 255.0f;
    return (bar <= 0.0f) ? 0 : (bar >= 255.0f) ? 255 : (unsigned)bar;
}
#endif

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX) \
    || defined(CONFIG_P25) || defined(CONFIG_YSF) || defined(CONFIG_DSTAR)
static void _ui_mdDrawTxMeter(point_t pos, uint16_t width, uint16_t height,
                              unsigned micVal, unsigned micMax)
{
    static const color_t colGreen = {  60, 235, 130, 255 };
    static const color_t colAmber = { 250, 180,  19, 255 };
    static const color_t colRed   = { 244,  62,  62, 255 };
    const uint16_t gap = 3;
    uint16_t barH = (height > gap) ? (uint16_t)((height - gap) / 2) : 6;
    if (barH < 5)
        barH = 5;

    uint8_t th = last_state.settings.uiTheme;
    color_t trackCol = (th == 1) ? (color_t){ 32, 32, 32, 255 } : mdTrack;

    /* Label column width ("TX 5W" or "2.5W") */
    uint16_t labelW = gfx_getTextWidth(FONT_SIZE_5PT, "2.5W") + 5;
    uint16_t barW = (width > labelW) ? (uint16_t)(width - labelW) : 40;
    const unsigned segs = 12u;

    /* Bar 1: TX Power bargraph (1W -> 4/12, 2.5W -> 8/12, 5W -> 12/12) */
    uint32_t mw = last_state.channel.power;
    char pwrLbl[8];
    if (mw >= 4500u)
        snprintf(pwrLbl, sizeof(pwrLbl), "TX5W");
    else if (mw >= 2000u)
        snprintf(pwrLbl, sizeof(pwrLbl), "2.5W");
    else
        snprintf(pwrLbl, sizeof(pwrLbl), "TX1W");
    unsigned pwrSegs = (mw >= 4500u) ? 12u : ((mw >= 2000u) ? 8u : 4u);

    point_t t1 = { pos.x, (uint16_t)(pos.y + barH) };
    gfx_print(t1, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, colRed, "%s", pwrLbl);
    for (unsigned i = 0; i < segs; i++) {
        uint16_t x0 = (uint16_t)(pos.x + labelW + (uint32_t)i * barW / segs);
        uint16_t x1 = (uint16_t)(pos.x + labelW + (uint32_t)(i + 1u) * barW / segs);
        uint16_t sw = (x1 > x0 + 1u) ? (uint16_t)(x1 - x0 - 1u) : 1u;
        color_t c = trackCol;
        if (i < pwrSegs)
            c = (i < 4u) ? colAmber : colRed;
        point_t sp = { x0, pos.y };
        gfx_drawRect(sp, sw, barH, c, true);
    }

    /* Bar 2: Live Microphone modulation VU-meter */
    uint16_t y2 = (uint16_t)(pos.y + barH + gap);
    point_t t2 = { pos.x, (uint16_t)(y2 + barH) };
    gfx_print(t2, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, _ui_mdInk(color_white), "MIC");
    unsigned micSegs = (micMax > 0u) ? ((micVal * segs + micMax / 2u) / micMax) : 0u;
    if (micSegs > segs)
        micSegs = segs;
    for (unsigned i = 0; i < segs; i++) {
        uint16_t x0 = (uint16_t)(pos.x + labelW + (uint32_t)i * barW / segs);
        uint16_t x1 = (uint16_t)(pos.x + labelW + (uint32_t)(i + 1u) * barW / segs);
        uint16_t sw = (x1 > x0 + 1u) ? (uint16_t)(x1 - x0 - 1u) : 1u;
        color_t c = trackCol;
        if (i < micSegs)
            c = (i < 7u) ? colGreen : ((i < 10u) ? colAmber : colRed);
        point_t sp = { x0, y2 };
        gfx_drawRect(sp, sw, barH, c, true);
    }
}

/**
 * The meter: a thin volume bar, then two readings.
 *
 * @param mark: on the first reading, a tick at this value (0: none).
 */
static void _ui_mdMeter(const char *l1, unsigned v1, unsigned max1, color_t c1,
                        unsigned mark, const char *l2, unsigned v2,
                        unsigned max2, color_t c2)
{
    point_t pos;
    uint16_t width, height;
    const uint16_t gap = 3;

    _ui_mdMeterArea(&pos, &width, &height);
    if (strcmp(l2, "MIC") == 0) {
        _ui_mdDrawTxMeter(pos, width, height, v2, max2);
        return;
    }
    if (last_state.settings.smeterStyle && (strcmp(l1, "SIG") == 0)) {
        ui_drawVintageSmeter(pos, width, height, v1, max1, mark, false);
        return;
    }
    uint16_t label = gfx_getTextWidth(FONT_SIZE_5PT, "VOL") + 4;
#ifdef CONFIG_VOLUME_NOT_READ
    /* The knob sets the volume in hardware: nothing to show */
    uint16_t bar = (height - gap) / 2;
#else
    uint16_t vol = height / 8;
    uint16_t bar = (height - vol - 2 * gap) / 2;

    _ui_mdBar(pos, width, vol, label, "VOL", last_state.volume, 255, mdMuted);
    pos.y += vol + gap;
#endif
    _ui_mdBar(pos, width, bar, label, l1, v1, max1, c1);
    if (mark > 0 && mark <= max1 && last_state.settings.uiTheme != 2) {
        color_t tickCol = yellow_fab413;
        uint16_t x = pos.x + label + (width - label - 1) * mark / max1;
        point_t top = { x, (uint16_t)(pos.y - 1) };
        point_t bottom = { x, (uint16_t)(pos.y + bar) };
        gfx_drawLine(top, bottom, tickCol);
        top.x++;
        bottom.x++;
        gfx_drawLine(top, bottom, tickCol);
    }
    pos.y += bar + gap;
    _ui_mdBar(pos, width, bar, label, l2, v2, max2, c2);
}
#endif

/** A frequency as text, MHz with 5 decimals */
static void _ui_mdFreq(char *buf, size_t len, uint32_t hz)
{
    snprintf(buf, len, "%lu.%05lu", (unsigned long)(hz / 1000000),
             (unsigned long)(hz % 1000000 / 10));
}

/**
 * A frequency on the big line as on a Motorola: MHz with 3 decimals in the
 * big font, the last 2 (10 Hz) smaller after them, all centred.
 */
static void _ui_mdBigFreq(point_t pos, uint32_t hz, color_t color)
{
    char big[12], small[4];
    snprintf(big, sizeof(big), "%lu.%03lu", (unsigned long)(hz / 1000000),
             (unsigned long)(hz % 1000000 / 1000));
    snprintf(small, sizeof(small), "%02lu", (unsigned long)(hz % 1000 / 10));

    uint16_t wb = _ui_mdTextWidth(FONT_SIZE_16PT, big);
    uint16_t ws = _ui_mdTextWidth(FONT_SIZE_10PT, small);
    int x = ((int)CONFIG_SCREEN_WIDTH - wb - ws - 2) / 2;
    pos.x = (uint16_t)(x < 0 ? 0 : x);
    color_t ci = _ui_mdInk(color);
    gfx_print(pos, FONT_SIZE_16PT, TEXT_ALIGN_LEFT, ci, "%s", big);
    pos.x += wb + 2;
    gfx_print(pos, FONT_SIZE_10PT, TEXT_ALIGN_LEFT, ci, "%s", small);
}

#if defined(CONFIG_UI_FM_SCREEN) || defined(CONFIG_DMR_RX) \
    || defined(CONFIG_P25) || defined(CONFIG_YSF) || defined(CONFIG_DSTAR)
/**
 * The line below the big one, centred. When it ends with a frequency (MHz
 * with 5 decimals, "Ch 3  146.52000"), its last 2 digits are smaller, as on
 * the big line in VFO mode.
 */
static void _ui_mdSmallLine(point_t pos, color_t color, const char *text)
{
    const fontSize_t font = layout.line4_font;
    const fontSize_t tail = FONT_SIZE_6PT;
    size_t n = strlen(text);
    bool freq = (n >= 9) && (text[n - 6] == '.');
    for (size_t i = n - 5; freq && i < n; i++)
        freq = (text[i] >= '0') && (text[i] <= '9');
    if (!freq) {
        gfx_print(pos, font, TEXT_ALIGN_CENTER, _ui_mdInk(color), "%s", text);
        return;
    }

    char head[64];
    snprintf(head, sizeof(head), "%.*s", (int)(n - 2), text);
    uint16_t wh = _ui_mdTextWidth(font, head);
    uint16_t wt = _ui_mdTextWidth(tail, text + n - 2);
    int x = ((int)CONFIG_SCREEN_WIDTH - wh - wt - 1) / 2;
    pos.x = (uint16_t)(x < 0 ? 0 : x);
    color_t ci = _ui_mdInk(color);
    gfx_print(pos, font, TEXT_ALIGN_LEFT, ci, "%s", head);
    pos.x += wh + 1;
    gfx_print(pos, tail, TEXT_ALIGN_LEFT, ci, "%s", text + n - 2);
}

/**
 * While scanning: "Scan up  Ch 3" (memory mode) for the line below the big
 * one, in yellow.
 *
 * @return false when not scanning.
 */
static bool _ui_mdScanText(const ui_state_t *ui_state, bool memory, char *text,
                           size_t len)
{
#ifdef CONFIG_SCAN
    if (!ui_state->scan_on)
        return false;
    const char *what = ui_state->scan_stopped   ? "Paused" :
                       (ui_state->scan_dir > 0) ? "Scan up" :
                                                  "Scan down";
    if (memory)
        snprintf(text, len, "%s  Ch %u", what, last_state.channel_number);
    else
        snprintf(text, len, "%s", what);
    return true;
#else
    (void)ui_state;
    (void)memory;
    (void)text;
    (void)len;
    return false;
#endif
}
#endif

/** Big and small line positions, a little apart on a 128-line screen */
static void _ui_mdLines(point_t *big, point_t *small)
{
    *big = layout.line3_pos;
    *small = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    big->y -= 7;
#endif
}

static void _ui_mdDrawMemTitle(point_t big, color_t color,
                               const char *name, const char *freq)
{
    uint8_t th = last_state.settings.uiTheme;
    color_t memFreqCol = (th == 1) ? (color_t){ 168, 168, 168, 255 }
                       : (th == 2) ? (color_t){  64, 210, 240, 255 }
                                   : (color_t){ 110, 210, 255, 255 };
    point_t namePos = { big.x, (uint16_t)(big.y - 7) };
    _ui_mdBigLine(namePos, FONT_SIZE_12PT, 0, NULL, color, name, color);
    if (freq != NULL && freq[0] != '\0') {
        point_t freqPos = { (uint16_t)(CONFIG_SCREEN_WIDTH / 2),
                            (uint16_t)(big.y + 1) };
        gfx_print(freqPos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  memFreqCol, "%s MHz", freq);
    }
}

#if defined(CONFIG_DMR_RX) || defined(CONFIG_APRS) \
    || defined(CONFIG_P25) || defined(CONFIG_YSF) || defined(CONFIG_DSTAR)
/** How long ago, short: 12s, 4m, 2h */
static void _ui_mdAge(char *buf, size_t len, long long ms)
{
    long long s = ms / 1000;
    if (s < 60)
        snprintf(buf, len, "%llds", s);
    else if (s < 3600)
        snprintf(buf, len, "%lldm", s / 60);
    else
        snprintf(buf, len, "%lldh", s / 3600);
}
#endif

#if defined(CONFIG_SPECTRUM) || defined(CONFIG_APRS) || defined(CONFIG_SCAN)
extern void _ui_drawMenuListValue(
    ui_state_t *ui_state, uint8_t selected,
    int (*getCurrentEntry)(char *buf, uint8_t max_len, uint8_t index),
    int (*getCurrentValue)(char *buf, uint8_t max_len, uint8_t index));
extern void _ui_drawMenuListValueMax(
    ui_state_t *ui_state, uint8_t selected, uint8_t max_rows,
    int (*getCurrentEntry)(char *buf, uint8_t max_len, uint8_t index),
    int (*getCurrentValue)(char *buf, uint8_t max_len, uint8_t index));
#endif

#ifdef CONFIG_UI_FM_SCREEN

/** Tone index as text, e.g. 67.0 */
static void _ui_mdTone(char *buf, size_t len, uint8_t index)
{
    uint16_t tone = ctcss_tone[(index < CTCSS_FREQ_NUM) ? index : 0];
    snprintf(buf, len, "%u.%u", tone / 10, tone % 10);
}

/**
 * The FM settings in effect, small, on line 1: channel width, tones,
 * repeater shift and power.
 */
static void _ui_drawFmInfo(void)
{
    const channel_t *ch = &last_state.channel;
    struct mdPiece p[5];
    size_t n = 0;
    char t[10], r[10];

    const char *mLbl = (ch->mode == OPMODE_AM)   ? "AM"
                     : (ch->mode == OPMODE_AUTO) ? "AUTO"
                     : (ch->bandwidth == BW_25)  ? "FM"
                     : (ch->bandwidth == BW_6_25) ? "NFM+" : "NFM";
    snprintf(p[n].text, sizeof(p[n].text), "%s", mLbl);
    p[n++].color = color_white;

    snprintf(p[n].text, sizeof(p[n].text), "%s",
             (ch->bandwidth == BW_25)   ? "25k" :
             (ch->bandwidth == BW_6_25) ? "6.25k" : "12.5k");
    p[n++].color = mdMuted;

    _ui_toneName(t, sizeof(t), ch->fm.txTone, ch->txDcs, ch->txDcsInv);
    _ui_toneName(r, sizeof(r), ch->fm.rxTone, ch->rxDcs, ch->rxDcsInv);
    bool same = (ch->fm.txTone == ch->fm.rxTone) && (ch->txDcs == ch->rxDcs)
             && (!ch->txDcs || ch->txDcsInv == ch->rxDcsInv);
    if (ch->fm.txToneEn && ch->fm.rxToneEn && same)
        snprintf(p[n].text, sizeof(p[n].text), "%s%s", ch->txDcs ? "" : "TSQ ",
                 t);
    else if (ch->fm.txToneEn && ch->fm.rxToneEn)
        snprintf(p[n].text, sizeof(p[n].text), "T%s R%s", t, r);
    else if (ch->fm.txToneEn)
        snprintf(p[n].text, sizeof(p[n].text), "T %s", t);
    else if (ch->fm.rxToneEn)
        snprintf(p[n].text, sizeof(p[n].text), "R %s", r);
    else
        p[n].text[0] = '\0';
    if (p[n].text[0] != '\0')
        p[n++].color = mdGroup;

    /* Repeater shift, in MHz, or kHz under 1 MHz */
    int32_t shift = (int32_t)(ch->tx_frequency - ch->rx_frequency);
    if (shift != 0) {
        int32_t a = (shift < 0) ? -shift : shift;
        char sign = (shift < 0) ? '-' : '+';
        if (a >= 1000000)
            snprintf(p[n].text, sizeof(p[n].text), "%c%ld.%ldM", sign,
                     (long)(a / 1000000), (long)(a % 1000000 / 100000));
        else
            snprintf(p[n].text, sizeof(p[n].text), "%c%ldk", sign,
                     (long)(a / 1000));
        p[n++].color = yellow_fab413;
    }

    uint32_t mw = ch->power;
    if (ch->rx_only) {
        snprintf(p[n].text, sizeof(p[n].text), "RX only");
        p[n++].color = mdMuted;
    } else if (!callsign_isSet(last_state.settings.callsign)) {
        snprintf(p[n].text, sizeof(p[n].text), "Set call");
        p[n++].color = mdWarn;
    } else if (mw % 1000 == 0) {
        snprintf(p[n].text, sizeof(p[n].text), "%luW",
                 (unsigned long)(mw / 1000));
        p[n++].color = mdMuted;
    } else {
        snprintf(p[n].text, sizeof(p[n].text), "%lu.%luW",
                 (unsigned long)(mw / 1000), (unsigned long)(mw % 1000 / 100));
        p[n++].color = mdMuted;
    }

    point_t pos = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    pos.y += 2;
#endif
    _ui_mdPieces(pos, FONT_SIZE_6PT, p, n);
}

/**
 * FM main screen: the settings in effect, then the channel name (memory
 * mode) or the frequency (VFO) large, green while receiving and red while
 * transmitting, and below it the frequency or channel; the meter shows the
 * signal against the squelch level, and the microphone when transmitting.
 */
void _ui_drawFmMain(ui_state_t *ui_state, bool memory)
{
    const channel_t *ch = &last_state.channel;
    rtxStatus_t rtx = rtx_getCurrentStatus();
    /* PTT, or VOX */
    bool tx = (rtx.opStatus == TX);
    bool rx = !tx && rtx_rxSquelchOpen();

    if (last_state.settings.uiTheme == 2) {
        /* ---------- UV-K1 F4HWN High-Density Main Display ---------- */
        const color_t uvCyan  = {  64, 210, 240, 255 };
        const color_t uvGreen = {  60, 240, 120, 255 };
        const color_t uvRed   = { 248,  60,  60, 255 };
        const color_t uvDim   = { 150, 185, 205, 255 };
        const color_t uvFg    = tx ? uvRed : (rx ? uvGreen : (color_t){ 235, 248, 255, 255 });

        bool rev = last_state.reverse && (ch->tx_frequency != ch->rx_frequency);
        freq_t rxShow = ui_state->dw_holding ? last_state.settings.dwFreq
                      : rev                  ? ch->tx_frequency
                                             : ch->rx_frequency;
        freq_t txShow = rev ? ch->rx_frequency : ch->tx_frequency;
        freq_t fShow  = tx ? txShow : rxShow;

        /* Row 1 inside card: inverted channel/VFO pill (left) + RX/TX state + Zone/EX pill (right) */
        char leftPill[10];
        if (memory)
            snprintf(leftPill, sizeof(leftPill), "%04u", (unsigned)last_state.channel_number);
        else
            snprintf(leftPill, sizeof(leftPill), "VFO");
        uint16_t lpw = (uint16_t)(strlen(leftPill) * 6 + 6);
        point_t lpBox = { 6, (uint16_t)(layout.top_h + 6) };
        gfx_drawRect(lpBox, lpw, 11, uvCyan, true);
        point_t lpTxt = { (uint16_t)(lpBox.x + 3), (uint16_t)(lpBox.y + 9) };
        gfx_print(lpTxt, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, color_black, "%s", leftPill);

        /* Live RX / TX / AIR / AUTO tag right of left pill */
        const char *stTag = tx ? "TX"
                          : rx ? ((ch->mode == OPMODE_AM) ? "AIR" : "RX")
                          : (ui_autoModeStatus() != NULL) ? ui_autoModeStatus()
                          : (ch->mode == OPMODE_AM) ? "AIR" : "";
        if (stTag[0] != '\0') {
            point_t stP = { (uint16_t)(lpBox.x + lpw + 4), lpTxt.y };
            color_t stC = tx ? uvRed : (rx ? uvGreen : yellow_fab413);
            gfx_print(stP, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, stC, "%s", stTag);
        }

        /* Right top inverted pill: EX if scan_skip, else Zone name or ALL */
        char rightPill[10] = "ALL";
        if (memory && ch->scan_skip) {
            snprintf(rightPill, sizeof(rightPill), "EX");
        } else if (last_state.settings.activeZone != 0) {
            uint8_t z = last_state.settings.activeZone;
            uint8_t cz = zones_count();
            const char *zn = (z <= cz) ? zones_getName((uint8_t)(z - 1U)) : NULL;
            if (zn != NULL)
                snprintf(rightPill, sizeof(rightPill), "%.4s", zn);
            else
                snprintf(rightPill, sizeof(rightPill), "Z%02u", (unsigned)z);
        }
        uint16_t rpw = (uint16_t)(strlen(rightPill) * 6 + 6);
        point_t rpBox = { (uint16_t)(CONFIG_SCREEN_WIDTH - 6 - rpw), lpBox.y };
        gfx_drawRect(rpBox, rpw, 11, (memory && ch->scan_skip) ? uvRed : uvCyan, true);
        point_t rpTxt = { (uint16_t)(rpBox.x + 3), lpTxt.y };
        gfx_print(rpTxt, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, color_black, "%s", rightPill);

        /* Center: BIG_FREQ (145.500 large + 00 small) in VFO, or Name + full freq in MEM */
        uint32_t mhz = (uint32_t)(fShow / 1000000U);
        uint32_t khz = (uint32_t)((fShow % 1000000U) / 1000U);
        uint32_t d10 = (uint32_t)((fShow % 1000U) / 10U);
        if (memory) {
            point_t nmP = { 0, (uint16_t)(layout.top_h + 36) };
            gfx_print(nmP, FONT_SIZE_12PT, TEXT_ALIGN_CENTER, uvFg, "%.12s", ch->name);
            point_t frP = { 0, (uint16_t)(layout.top_h + 52) };
            gfx_print(frP, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, uvCyan,
                      "%lu.%03lu%02lu MHz", (unsigned long)mhz,
                      (unsigned long)khz, (unsigned long)d10);
        } else {
            char bigStr[12], smallStr[4];
            snprintf(bigStr, sizeof(bigStr), "%lu.%03lu",
                     (unsigned long)mhz, (unsigned long)khz);
            snprintf(smallStr, sizeof(smallStr), "%02lu", (unsigned long)d10);
            uint16_t bwBig = _ui_mdTextWidth(FONT_SIZE_16PT, bigStr);
            uint16_t bwSml = _ui_mdTextWidth(FONT_SIZE_8PT, smallStr);
            int x0 = ((int)CONFIG_SCREEN_WIDTH - (int)(bwBig + bwSml + 2)) / 2;
            if (x0 < 6) x0 = 6;
            point_t pBig = { (uint16_t)x0, (uint16_t)(layout.top_h + 44) };
            point_t pSml = { (uint16_t)(x0 + bwBig + 2), (uint16_t)(layout.top_h + 44) };
            gfx_print(pBig, FONT_SIZE_16PT, TEXT_ALIGN_LEFT, uvFg, "%s", bigStr);
            gfx_print(pSml, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, uvCyan, "%s", smallStr);
        }

        /* Full F4HWN radio parameter bar inside sub-strip */
        const char *mStr = (ch->mode == OPMODE_AM)   ? "AM"
                         : (ch->mode == OPMODE_AUTO) ? "AUT"
                         : (ch->bandwidth == BW_25)  ? "FM"
                         : (ch->bandwidth == BW_6_25) ? "NFM+" : "NFM";
        const char *bwStr = (ch->bandwidth == BW_25)   ? "W"
                          : (ch->bandwidth == BW_6_25) ? "N+" : "N";
        const char *shStr = (ch->tx_frequency > ch->rx_frequency) ? "+"
                          : (ch->tx_frequency < ch->rx_frequency) ? "-" : "";
        char toneStr[10] = "";
        if (ch->fm.txToneEn || ch->fm.rxToneEn) {
            char tn[8];
            bool useTx = ch->fm.txToneEn;
            _ui_toneName(tn, sizeof(tn), useTx ? ch->fm.txTone : ch->fm.rxTone,
                         useTx ? ch->txDcs : ch->rxDcs,
                         useTx ? ch->txDcsInv : ch->rxDcsInv);
            snprintf(toneStr, sizeof(toneStr), "%s%s",
                     (useTx ? ch->txDcs : ch->rxDcs) ? "" : "CT", tn);
        }
        uint32_t stp = freq_steps[last_state.step_index];
        char stpStr[10];
        if (stp % 1000U == 0)
            snprintf(stpStr, sizeof(stpStr), "%luK", (unsigned long)(stp / 1000U));
        else
            snprintf(stpStr, sizeof(stpStr), "%lu.%02luK",
                     (unsigned long)(stp / 1000U), (unsigned long)((stp % 1000U) / 10U));

        char paramRow[42];
        if (toneStr[0] != '\0')
            snprintf(paramRow, sizeof(paramRow), "%s %s%s %s %s SQ%u",
                     mStr, bwStr, shStr, toneStr, stpStr, (unsigned)last_state.settings.sqlLevel);
        else
            snprintf(paramRow, sizeof(paramRow), "%s %s%s %luW %s SQ%u",
                     mStr, bwStr, shStr, (unsigned long)(ch->power / 1000U),
                     stpStr, (unsigned)last_state.settings.sqlLevel);

        point_t pRow = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - layout.bottom_h - layout.bottom_pad - 6) };
        gfx_print(pRow, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, uvDim, "%s", paramRow);

        unsigned slevel = rssiToSlevel(last_state.rssi);
        unsigned sql = last_state.settings.sqlLevel * 11 / 15;
        if (tx)
            _ui_mdMeter("SIG", slevel, 11, uvRed, 0, "MIC", _ui_micBar(), 255, uvGreen);
        else
            _ui_mdMeter("SIG", slevel, 11, uvCyan, sql, "SQL", sql, 11, uvDim);
        return;
    }

    color_t color = tx ? mdTx : (rx ? mdVoice : color_white);
    point_t big, small;
    char text[40], freq[16];

    _ui_mdLines(&big, &small);
    _ui_drawFmInfo();
    /* VOX / Dual-Watch / Reverse badges: top left, right of lock & torch */
    uint16_t leftPad = layout.horizontal_pad
                     + (ui_state->input_locked ? 12 : 0)
#ifdef CONFIG_TORCH
                     + (ui_state->torch_on ? 10 : 0)
#endif
                     ;
    point_t flag = { leftPad, layout.top_pos.y };
    (void)flag;
    if (last_state.reverse && (ch->tx_frequency != ch->rx_frequency)) {
        gfx_print(flag, layout.top_font, TEXT_ALIGN_LEFT, yellow_fab413, "R ");
        flag.x += _ui_mdTextWidth(layout.top_font, "R ");
    }
#ifdef CONFIG_VOX
    if (last_state.settings.voxLevel != 0) {
        gfx_print(flag, layout.top_font, TEXT_ALIGN_LEFT, yellow_fab413,
                  "VOX ");
        flag.x += _ui_mdTextWidth(layout.top_font, "VOX ");
    }
#endif
    if (last_state.settings.dwEnabled && last_state.settings.dwFreq > 0) {
        if (ui_state->dw_holding) {
            gfx_print(flag, layout.top_font, TEXT_ALIGN_LEFT, mdVoice,
                      "DW RX ");
            flag.x += _ui_mdTextWidth(layout.top_font, "DW RX ");
        } else {
            gfx_print(flag, layout.top_font, TEXT_ALIGN_LEFT, yellow_fab413,
                      "DW ");
            flag.x += _ui_mdTextWidth(layout.top_font, "DW ");
        }
    }

    bool rev = last_state.reverse && (ch->tx_frequency != ch->rx_frequency);
    freq_t rxShow = ui_state->dw_holding ? last_state.settings.dwFreq
                  : rev                  ? ch->tx_frequency
                                         : ch->rx_frequency;
    freq_t txShow = rev ? ch->rx_frequency : ch->tx_frequency;
    _ui_mdFreq(freq, sizeof(freq), tx ? txShow : rxShow);
    if (memory) {
        _ui_mdDrawMemTitle(big, color, ch->name, freq);
        snprintf(text, sizeof(text), "Ch %u  %s", last_state.channel_number,
                 freq);
    } else {
        _ui_mdBigFreq(big, tx ? txShow : rxShow, color);
        if (ch->tx_frequency != ch->rx_frequency) {
            char other[16];
            _ui_mdFreq(other, sizeof(other), tx ? rxShow : txShow);
            snprintf(text, sizeof(text), "%s %s", tx ? "RX" : "TX", other);
        } else {
            uint32_t step = freq_steps[last_state.step_index];
            if (step % 1000 == 0)
                snprintf(text, sizeof(text), "VFO  step %luk",
                         (unsigned long)(step / 1000));
            else
                snprintf(text, sizeof(text), "VFO  step %lu.%02luk",
                         (unsigned long)(step / 1000),
                         (unsigned long)(step % 1000 / 10));
        }
    }
    /* What the radio is doing, in place of the line below the station */
    if (tx && memory)
        snprintf(text, sizeof(text), "TX %s", freq);
    else if (tx)
        snprintf(text, sizeof(text), "Transmitting");
#ifdef CONFIG_DTMF
    /* DTMF keys sent in this transmission, the last ones that fit */
    if (tx && dtmf_sent()[0] != '\0') {
        const char *keys = dtmf_sent();
        size_t n = strlen(keys);
        snprintf(text, sizeof(text), "DTMF %s",
                 (n > 10) ? keys + n - 10 : keys);
    }
#endif
    else if (rx)
        snprintf(text, sizeof(text), "Receiving  S%u",
                 rssiToSlevel(last_state.rssi));
    color_t smallColor = tx ? mdTx : (rx ? mdVoice : mdMuted);
#ifdef CONFIG_SCAN
    if (!tx && !rx && ui_state->scan_on) {
        const char *what = ui_state->scan_stopped   ? "Paused" :
                           (ui_state->scan_dir > 0) ? "Scan up" :
                                                      "Scan down";
        if (memory)
            snprintf(text, sizeof(text), "%s  Ch %u", what,
                     last_state.channel_number);
        else
            snprintf(text, sizeof(text), "%s", what);
        smallColor = yellow_fab413;
    }
#endif
    _ui_mdSmallLine(small, smallColor, text);

    /* Signal, with the squelch level as a tick */
    uint8_t sql = last_state.settings.sqlLevel;
    unsigned slevel = rssiToSlevel(last_state.rssi);
    unsigned mark = (sql == 0) ? 0 : rssiToSlevel(sql_levelToDbm(sql));
    if (tx)
        _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), mark, "MIC",
                    _ui_micBar(), 255, mdTx);
    else
        _ui_mdMeter("SIG", slevel, 11,
                    rx ? mdVoice : _ui_mdTraffic(slevel, 7, 4), mark, "SQL",
                    sql, 15, yellow_fab413);
}

#ifdef CONFIG_M17
/**
 * M17 main screen, laid out as the FM one: the settings in effect (CAN,
 * destination, power), then large the frequency or channel name, or while
 * receiving the caller's callsign in green, red while transmitting; below
 * it who the call is to, the relay or reflector and the text sent with it.
 * The meter shows the signal, and the microphone when transmitting.
 */
void _ui_drawM17Main(ui_state_t *ui_state, bool memory)
{
    const channel_t *ch = &last_state.channel;
    rtxStatus_t rtx = rtx_getCurrentStatus();
    bool tx = (rtx.opStatus == TX);
    bool call = !tx && rtx.lsfOk;
    point_t big, small;
    char text[64], freq[16];
    const char *dst = (strnlen(rtx.destination_address, 10) == 0) ?
                          currentLanguage->broadcast :
                          rtx.destination_address;

    _ui_mdLines(&big, &small);

    /* Line 1: the mode, CAN, destination, power */
    struct mdPiece p[4];
    size_t n = 0;
    snprintf(p[n].text, sizeof(p[n].text), "M17");
    p[n++].color = color_white;
    snprintf(p[n].text, sizeof(p[n].text), "CAN %u",
             last_state.settings.m17_can);
    p[n++].color = mdMuted;
    snprintf(p[n].text, sizeof(p[n].text), "to %s", dst);
    p[n++].color = mdGroup;
    uint32_t mw = ch->power;
    if (ch->rx_only) {
        snprintf(p[n].text, sizeof(p[n].text), "RX only");
        p[n++].color = mdMuted;
    } else if (!callsign_isSet(last_state.settings.callsign)) {
        snprintf(p[n].text, sizeof(p[n].text), "Set call");
        p[n++].color = mdWarn;
    } else if (mw % 1000 == 0) {
        snprintf(p[n].text, sizeof(p[n].text), "%luW",
                 (unsigned long)(mw / 1000));
        p[n++].color = mdMuted;
    } else {
        snprintf(p[n].text, sizeof(p[n].text), "%lu.%luW",
                 (unsigned long)(mw / 1000), (unsigned long)(mw % 1000 / 100));
        p[n++].color = mdMuted;
    }
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif
    _ui_mdPieces(l1, FONT_SIZE_6PT, p, n);

    _ui_mdFreq(freq, sizeof(freq), tx ? ch->tx_frequency : ch->rx_frequency);
    color_t smallColor = mdMuted;

    if (ui_state->edit_mode) {
        /* # : the destination being typed */
        snprintf(text, sizeof(text), "%s_", ui_state->new_callsign);
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, "To ", mdMuted, text,
                      yellow_fab413);
        snprintf(text, sizeof(text), "green sets, red cancels");
    } else if (call) {
        bool enc = (rtx.opStatus == RX) && (rtx.m17Enc != 0);
        color_t callCol = enc ? mdWarn : mdVoice;
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, callCol, rtx.M17_src,
                      callCol);
        smallColor = callCol;
        if (enc) {
            snprintf(text, sizeof(text), "Encrypted");
        } else if (rtx.M17_meta_text[0] != '\0') {
            /* The text sent with the call, scrolling */
            char msg[22];
            scrollTextPeek(rtx.M17_meta_text, msg, sizeof(msg),
                           ui_state->m17_meta_text_scroll_position);
            long long now = getTick();
            if (now - ui_state->m17_meta_text_last_scroll_tick >= 150) {
                scrollTextAdvance(rtx.M17_meta_text, sizeof(msg),
                                  &ui_state->m17_meta_text_scroll_position);
                ui_state->m17_meta_text_last_scroll_tick = now;
            }
            snprintf(text, sizeof(text), "%s", msg);
            smallColor = mdGroup;
        } else if (rtx.M17_link[0] != '\0') {
            snprintf(text, sizeof(text), "to %s via %s", rtx.M17_dst,
                     rtx.M17_link);
        } else if (rtx.M17_refl[0] != '\0') {
            snprintf(text, sizeof(text), "to %s  %s", rtx.M17_dst,
                     rtx.M17_refl);
        } else {
            snprintf(text, sizeof(text), "to %s  S%u", rtx.M17_dst,
                     rssiToSlevel(last_state.rssi));
        }
    } else {
        if (rtx.M17_meta_text[0] == '\0')
            ui_state->m17_meta_text_scroll_position = 0;
        color_t color = tx ? mdTx : color_white;
        if (memory) {
            _ui_mdDrawMemTitle(big, color, ch->name, freq);
            snprintf(text, sizeof(text), "Ch %u  %s", last_state.channel_number,
                     freq);
        } else {
            _ui_mdBigFreq(big, tx ? ch->tx_frequency : ch->rx_frequency, color);
            uint32_t step = freq_steps[last_state.step_index];
            if (step % 1000 == 0)
                snprintf(text, sizeof(text), "VFO  step %luk",
                         (unsigned long)(step / 1000));
            else
                snprintf(text, sizeof(text), "VFO  step %lu.%02luk",
                         (unsigned long)(step / 1000),
                         (unsigned long)(step % 1000 / 10));
        }
        if (tx) {
            snprintf(text, sizeof(text), "TX to %s", dst);
            smallColor = mdTx;
        }
    }
    if (!tx && !call && _ui_mdScanText(ui_state, memory, text, sizeof(text)))
        smallColor = yellow_fab413;
    char fitted[64];
    snprintf(fitted, sizeof(fitted), "%s", text);
    _ui_mdFit(fitted, layout.line4_font,
              CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad);
    _ui_mdSmallLine(small, smallColor, fitted);

    unsigned slevel = rssiToSlevel(last_state.rssi);
    if (tx) {
        _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "MIC",
                    _ui_micBar(), 255, mdTx);
    } else {
        unsigned dec = 0;
        if (call)
            dec = (rtx.m17BitErr >= 64u) ? 0u
                                         : (255u - (unsigned)rtx.m17BitErr * 4u);
        _ui_mdMeter("SIG", slevel, 11,
                    call ? mdVoice : _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                    dec, 255, _ui_mdTraffic(dec, 170, 90));
    }
}
#endif

#endif /* CONFIG_UI_FM_SCREEN */

#ifdef CONFIG_FAST_COPY
/**
 * Fast copy: what it is doing, and what it found. A screen of its own, from
 * a long * in FM.
 */
void _ui_drawFastCopy(ui_state_t *ui_state)
{
    (void)ui_state;
    struct fastCopyResult r;
    point_t big, small;
    char text[24], freq[16];

    fastCopy_get(&r);
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "Fast copy");
    _ui_mdLines(&big, &small);
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif

    if (r.state == FAST_COPY_FREQ || r.state == FAST_COPY_OFF) {
        gfx_print(l1, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdMuted,
                  "key the other radio nearby");
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, mdMuted, "listening",
                      mdMuted);
        if (r.timedOut)
            gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, mdTx,
                      "nothing heard yet");
        else
            gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, mdMuted,
                      "red to stop");
        return;
    }

    _ui_mdFreq(freq, sizeof(freq), fastCopy_channel(r.hz));

    if (r.state == FAST_COPY_TONE) {
        gfx_print(l1, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdMuted,
                  "frequency found");
        _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, color_white, freq,
                      color_white);
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, mdMuted,
                  "reading the tone...");
        return;
    }

    if (!r.toneFound)
        snprintf(text, sizeof(text), "no tone");
    else if (r.tone & RTX_TONE_DCS)
        snprintf(text, sizeof(text), "DCS D%03o%c", r.tone & 0x1ff,
                 (r.tone & RTX_TONE_DCS_INV) ? 'I' : 'N');
    else
        snprintf(text, sizeof(text), "CTCSS %u.%u", r.tone / 10, r.tone % 10);
    gfx_print(l1, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              r.toneFound ? mdGroup : mdMuted, "%s", text);
    _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, mdVoice, freq, mdVoice);
    gfx_print(small, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdMuted,
              "OK:VFO  #:Save  ESC:Exit");
}

#endif

#ifdef CONFIG_SPECTRUM
/* Distance between the points of the spectrum view at each zoom, Hz: the
 * view is SPECTRUM_BINS of them wide */
static const uint32_t spectrumSteps[SPECTRUM_ZOOMS] = {
    2500, 5000, 6250, 12500, 25000, 50000, 100000, 250000,
};

uint32_t _ui_spectrumStep(uint8_t zoom)
{
    return spectrumSteps[(zoom < SPECTRUM_ZOOMS) ? zoom : SPECTRUM_ZOOM_START];
}

int _ui_spectrumPeak(const struct spectrumSweep *s)
{
    int best = -1;

    if (s->count == 0)
        return -1;
    for (int i = 0; i < SPECTRUM_BINS; i++) {
        if (s->rssi[i] == SPECTRUM_NONE)
            continue;
        if (best < 0 || s->rssi[i] > s->rssi[best])
            best = i;
    }
    return best;
}

/** A distance in Hz as text: 12.5k, 1M, 2.5M */
static void _ui_specHz(char *buf, size_t len, uint32_t hz)
{
    if (hz >= 1000000 && hz % 1000000 == 0)
        snprintf(buf, len, "%luM", (unsigned long)(hz / 1000000));
    else if (hz >= 1000000)
        snprintf(buf, len, "%lu.%luM", (unsigned long)(hz / 1000000),
                 (unsigned long)(hz % 1000000 / 100000));
    else if (hz % 1000 == 0)
        snprintf(buf, len, "%luk", (unsigned long)(hz / 1000));
    else if (hz % 100 == 0)
        snprintf(buf, len, "%lu.%luk", (unsigned long)(hz / 1000),
                 (unsigned long)(hz % 1000 / 100));
    else
        snprintf(buf, len, "%lu.%02luk", (unsigned long)(hz / 1000),
                 (unsigned long)(hz % 1000 / 10));
}

/*
 * Scale of the graph and the waterfall, tracked across sweeps so it holds
 * still: the noise floor (a low percentile of each sweep) drops fast and
 * rises slowly, the top jumps up to a new peak and sinks slowly. Levels
 * within SPEC_GATE of the floor are noise: the background in the waterfall.
 */
#define SPEC_SPAN 30 /* Least dB from the floor to the top */
#define SPEC_GATE 6  /* dB above the floor still drawn as background */
#define SPEC_LONE 6  /* dB above the gate a lone waterfall pixel needs */
#define SPEC_BASE 2  /* dB under the floor at the bottom of the graph */
#define SPEC_RISE 16 /* Floor rise and top fall: 1/n of the way a sweep */
#define SPEC_DROP 2  /* Floor drop: 1/n of the way a sweep */

static int32_t specFloor = -125 * 16;             /* dBm * 16 */
static int32_t specTop = (-125 + SPEC_SPAN) * 16; /* dBm * 16 */
static int16_t specBar[SPECTRUM_BINS];            /* Graph levels, dBm * 4 */
#ifdef CONFIG_SPECTRUM_SECTION
static int16_t specPeakHold[SPECTRUM_BINS]
    __attribute__((section(CONFIG_SPECTRUM_SECTION)));
#else
static int16_t specPeakHold[SPECTRUM_BINS];
#endif

void _ui_spectrumPeakClear(void)
{
    for (int i = 0; i < SPECTRUM_BINS; i++)
        specPeakHold[i] = SPECTRUM_NONE;
}

/** Follow a new sweep: the scale, and the graph (reset: a new view) */
static void _ui_specTrack(const int16_t *v, bool reset)
{
    int16_t sorted[SPECTRUM_BINS];
    int n = 0;

    for (int i = 0; i < SPECTRUM_BINS; i++) {
        if (v[i] == SPECTRUM_NONE)
            continue;
        int j = n++;
        for (; j > 0 && sorted[j - 1] > v[i]; j--)
            sorted[j] = sorted[j - 1];
        sorted[j] = v[i];
    }
    if (n == 0)
        return;

    int32_t f = sorted[n / 3] * 16;
    if (reset)
        specFloor = f;
    else
        specFloor += (f - specFloor)
                   / ((f < specFloor) ? SPEC_DROP : SPEC_RISE);

    int32_t t = sorted[n - 1] * 16;
    if (t < specFloor + SPEC_SPAN * 16)
        t = specFloor + SPEC_SPAN * 16;
    if (reset || t > specTop)
        specTop = t;
    else
        specTop += (t - specTop) / SPEC_RISE;

    /* The graph: up at once to a signal, otherwise halfway a sweep, which
     * also averages the noise into an even low field */
    int16_t gate = (int16_t)(specFloor / 16 + SPEC_GATE);
    for (int i = 0; i < SPECTRUM_BINS; i++) {
        int16_t x = (int16_t)(((v[i] == SPECTRUM_NONE) ? -160 : v[i]) * 4);
        if (reset || (v[i] > gate && x > specBar[i]))
            specBar[i] = x;
        else
            specBar[i] += (x - specBar[i]) / 2;
    }
}

/* Waterfall colours: the background (noise), then from the gate to the top
 * dark blue, blue, cyan, green, yellow, orange, red; white above the top */
static const color_t wfColours[16] = {
    { 0, 0, 0, 255 },       { 0, 0, 110, 255 },   { 0, 0, 170, 255 },
    { 0, 40, 230, 255 },    { 0, 110, 255, 255 }, { 0, 180, 255, 255 },
    { 0, 240, 240, 255 },   { 0, 255, 150, 255 }, { 0, 255, 60, 255 },
    { 170, 255, 0, 255 },   { 255, 220, 0, 255 }, { 255, 150, 0, 255 },
    { 255, 70, 0, 255 },    { 255, 0, 0, 255 },   { 255, 128, 128, 255 },
    { 255, 255, 255, 255 },
};

/**
 * Colours of a waterfall row. A level over the gate with nothing over it
 * beside it in frequency, nor in time on both sides (newer, older: the
 * sweeps either side, or NULL; each row holds the max of two sweeps, so a
 * lone spike is in two rows), is a noise spike unless SPEC_LONE stronger:
 * background.
 */
static void _ui_wfRow(const int16_t *newer, const int16_t *row,
                      const int16_t *older, uint8_t *out)
{
    int16_t gate = (int16_t)(specFloor / 16 + SPEC_GATE);
    int16_t span = (int16_t)(specTop / 16 - gate);

    for (int i = 0; i < SPECTRUM_BINS; i++) {
        int16_t v = row[i];
        out[i] = 0;
        if (v <= gate)
            continue;
        if (v < gate + SPEC_LONE && !(i > 0 && row[i - 1] > gate)
            && !(i < SPECTRUM_BINS - 1 && row[i + 1] > gate)
            && !((newer || older) && (!newer || newer[i] > gate)
                 && (!older || older[i] > gate)))
            continue;
        int k = 1 + (v - gate) * 13 / span;
        out[i] = (k > 15) ? 15 : (uint8_t)k;
    }
}

/**
 * Spectrum view: the cursor's frequency and signal above, a bar for each
 * point, the waterfall of the last sweeps (newest at the top), the edges
 * below, and a line at the cursor. From side key + 0 in FM.
 */
void _ui_drawSpectrum(ui_state_t *ui_state)
{
    static struct spectrumSweep s;
    uint32_t step = _ui_spectrumStep(ui_state->spec_zoom);
    uint32_t half = step * (SPECTRUM_BINS / 2);
    char freq[16], text[12];

    spectrum_get(&s);
    gfx_clearScreen();

    rssi_t sql = sql_levelToDbm(last_state.settings.sqlLevel);
    bool silent = (sql <= SPECTRUM_SQL_FLOOR_DBM);

    /* The graph, two pixels a point */
    const uint16_t top = 10, bottom = 50, wfTop = 56;
    const uint16_t barW = CONFIG_SCREEN_WIDTH / SPECTRUM_BINS;
    const uint16_t left = (CONFIG_SCREEN_WIDTH - barW * SPECTRUM_BINS) / 2;
    bool current = (s.count > 0) && (s.center == ui_state->spec_center)
                && (s.step == step);

    /* Cursor bin index */
    uint32_t cur =
        (ui_state->spec_cursor - (ui_state->spec_center - half) + step / 2)
        / step;
    if (cur >= SPECTRUM_BINS)
        cur = SPECTRUM_BINS - 1;

    /* Follow each new sweep of this view once */
    static uint32_t seen, seenCenter, seenStep;
    static bool have; /* Bars of a sweep since the view opened */
    if (s.count == 0)
        have = false;
    if (current && s.count != seen) {
        bool reset = (s.center != seenCenter || s.step != seenStep
                      || s.count < seen || s.count == 1);
        _ui_specTrack(s.rssi, reset);
        if (reset)
            _ui_spectrumPeakClear();
        if (ui_state->spec_peak_hold) {
            for (int i = 0; i < SPECTRUM_BINS; i++) {
                if (s.rssi[i] != SPECTRUM_NONE
                    && (specPeakHold[i] == SPECTRUM_NONE
                        || s.rssi[i] > specPeakHold[i]))
                    specPeakHold[i] = s.rssi[i];
            }
        }
        seen = s.count;
        seenCenter = s.center;
        seenStep = s.step;
        have = true;
    }
    int32_t moved = (int32_t)(seenCenter - ui_state->spec_center);
    bool bars = have && (seenStep == step) && (moved % (int32_t)step == 0);
    int32_t shift = moved / (int32_t)step; /* Bins, old to new */

    /* The cursor, and what the radio hears there (or bin RSSI when silent) */
    _ui_mdFreq(freq, sizeof(freq), ui_state->spec_cursor);
    point_t pos = { 1, 8 };
    gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, color_white, "%s", freq);
    pos.x = 0;
    int dispDbm = (int)last_state.rssi;
    if (silent && bars && current && (s.rssi[cur] != SPECTRUM_NONE))
        dispDbm = (int)s.rssi[cur];
    gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT, mdMuted, "%d dBm", dispDbm);
    /* The sweep waits: something heard at the cursor, else squelch state */
    if (spectrum_listening())
        gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdVoice, "RX");
    else if (ui_state->spec_peak_hold)
        gfx_print(pos, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, yellow_fab413, "PK");
    else if (silent)
        gfx_print(pos, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdWarn, "SQ%u MUTE",
                  last_state.settings.sqlLevel);
    else
        gfx_print(pos, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted, "SQ%u",
                  last_state.settings.sqlLevel);

    if (!bars) {
        point_t wait = { 0, (uint16_t)((top + bottom) / 2 + 3) };
        gfx_print(wait, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted,
                  "Scanning...");
    }

    /* The graph, from a little under the noise floor to the top */
    int32_t lo4 = (specFloor / 16 - SPEC_BASE) * 4;
    int32_t span4 = specTop / 4 - lo4;
    rssi_t barSql = silent ? SPECTRUM_SQL_FLOOR_DBM : sql;
    for (int i = 0; bars && i < SPECTRUM_BINS; i++) {
        int32_t x = i + shift;
        if (x < 0 || x >= SPECTRUM_BINS)
            continue;
        int32_t d = specBar[i] - lo4;
        if (d > 0) {
            if (d > span4)
                d = span4;
            uint16_t h = (uint16_t)(d * (bottom - top) / span4);
            if (h > 0) {
                color_t c = (specBar[i] / 4 > barSql) ? mdVoice : mdGroup;
                point_t bar = { (uint16_t)(left + barW * x),
                                (uint16_t)(bottom - h) };
                gfx_drawRect(bar, barW, h, c, true);
            }
        }
        if (ui_state->spec_peak_hold && (specPeakHold[i] != SPECTRUM_NONE)) {
            int32_t dp = (int32_t)specPeakHold[i] * 4 - lo4;
            if (dp > 0) {
                if (dp > span4)
                    dp = span4;
                uint16_t hp = (uint16_t)(dp * (bottom - top) / span4);
                point_t pk = { (uint16_t)(left + barW * x),
                               (uint16_t)(bottom - hp) };
                gfx_drawRect(pk, barW, 1, color_white, true);
            }
        }
    }
    if (bars) {
        point_t stPos = { 1, (uint16_t)(top + 6) };
        gfx_print(stPos, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, mdMuted, "%ld",
                  (long)(specTop / 16));
        point_t sfPos = { 1, (uint16_t)(bottom - 1) };
        gfx_print(sfPos, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, mdMuted, "%ld",
                  (long)(specFloor / 16));
    }

    /* The axis, a tick at each quarter */
    point_t base = { left, bottom };
    gfx_drawRect(base, (uint16_t)(barW * SPECTRUM_BINS), 1, mdMuted, true);
    for (int i = 0; i <= SPECTRUM_BINS; i += SPECTRUM_BINS / 4) {
        uint16_t x = left + barW * ((i < SPECTRUM_BINS) ? i : i - 1);
        point_t t = { x, (uint16_t)(bottom + 1) };
        gfx_drawRect(t, 1, (i == SPECTRUM_BINS / 2) ? 4 : 2, mdMuted, true);
    }

    /* The waterfall, a pixel a sweep, on the graph's scale; each row with
     * the sweeps either side of it to tell noise spikes from signals, and a
     * rectangle for each run of a colour (black is the background) to keep
     * the display list short */
    static int16_t rows[3][SPECTRUM_BINS];
    int16_t *newer = NULL, *row = rows[0], *older = rows[1];
    uint8_t colour[SPECTRUM_BINS];
    bool more = spectrum_waterfallRow(0, row);
    for (unsigned age = 0; more && age < SPECTRUM_WF_ROWS; age++) {
        more = spectrum_waterfallRow(age + 1, older);
        _ui_wfRow(newer, row, more ? older : NULL, colour);
        int run = 0;
        uint8_t runC = colour[0];
        for (int i = 1; i <= SPECTRUM_BINS; i++) {
            uint8_t c = (i < SPECTRUM_BINS) ? colour[i] : 0xff;
            if (c == runC)
                continue;
            if (runC != 0) {
                point_t r = { (uint16_t)(left + barW * run),
                              (uint16_t)(wfTop + age) };
                gfx_drawRect(r, (uint16_t)(barW * (i - run)), 1,
                             wfColours[runC], true);
            }
            run = i;
            runC = c;
        }
        int16_t *spare = newer ? newer : rows[2];
        newer = row;
        row = older;
        older = spare;
    }

    /* The cursor, through the graph and the waterfall */
    point_t ca = { (uint16_t)(left + barW * cur), top };
    point_t cb = { ca.x, (uint16_t)(wfTop + SPECTRUM_WF_ROWS - 1) };
    gfx_drawLine(ca, cb, yellow_fab413);

    /* The first and last points, and the total span in the center */
    uint32_t fLo = spectrum_binHz(ui_state->spec_center, step, 0);
    uint32_t fHi = spectrum_binHz(ui_state->spec_center, step,
                                  SPECTRUM_BINS - 1);
    pos.y = 126;
    pos.x = 1;
    gfx_print(pos, FONT_SIZE_5PT, TEXT_ALIGN_LEFT, mdMuted, "%lu.%03lu",
              (unsigned long)(fLo / 1000000),
              (unsigned long)(fLo % 1000000 / 1000));
    pos.x = 0;
    gfx_print(pos, FONT_SIZE_5PT, TEXT_ALIGN_RIGHT, mdMuted, "%lu.%03lu",
              (unsigned long)(fHi / 1000000),
              (unsigned long)(fHi % 1000000 / 1000));
    _ui_specHz(text, sizeof(text), step * SPECTRUM_BINS);
    gfx_print(pos, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted, "%s", text);
}

/* Menu > Band scope: what the spectrum view shows, then Start */
static const char *specItems[] = { "Center", "Bandwidth", "Step", "Start" };
static const ui_state_t *specUi; /* Set by _ui_drawSpectrumMenu() */

static int _ui_specItem(char *buf, uint8_t len, uint8_t index)
{
    if (index >= 4)
        return -1;
    snprintf(buf, len, "%s", specItems[index]);
    return 0;
}

static int _ui_specValue(char *buf, uint8_t len, uint8_t index)
{
    const ui_state_t *ui = specUi;

    switch (index) {
        case 0:
            if (!ui->edit_mode || ui->menu_selected != 0)
                _ui_mdFreq(buf, len, ui->spec_center);
            else
                _ui_freqTyped(buf, ui);
            return 0;
        case 1:
            _ui_specHz(buf, len,
                       _ui_spectrumStep(ui->spec_zoom) * SPECTRUM_BINS);
            return 0;
        case 2:
            if (ui->spec_step_index == 0)
                snprintf(buf, len, "Auto");
            else
                _ui_specHz(buf, len,
                           freq_steps[(ui->spec_step_index - 1u) % n_freq_steps]);
            return 0;
        case 3:
            buf[0] = '\0';
            return 0;
    }
    return -1;
}

void _ui_drawSpectrumMenu(ui_state_t *ui_state)
{
    specUi = ui_state;
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "Band scope");
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_specItem,
                          _ui_specValue);
}
#endif

#ifdef CONFIG_APRS
/* Menu > APRS: Start first, then radio & beacon settings (enum aprsMenuItems) */
static const char *aprsItems[APRS_M_NUM] = {
    "Start", "Preset", "Custom", "Call", "SSID", "Position",
    "Symbol", "Path", "Message", "Auto Bcn"
};
static const ui_state_t *aprsUi; /* Set by _ui_drawAprsMenu() */

/* By aprs_type_t */
static const char *aprsTypes[] = { "Other",  "Pos",  "Status", "Msg",
                                   "Object", "Item", "Mic-E" };

int _ui_aprsPreset(void)
{
    for (int i = 0; i < aprs_nPresets; i++)
        if (aprs_presets[i].freq == aprs_frequency())
            return i;
    return -1;
}

static const char *_ui_aprsSymLookup(char tbl, char code)
{
    if (tbl == '/') {
        switch (code) {
            case '[': return "HT/Runner";
            case '>': return "Car";
            case '-': return "House";
            case '#': return "Digipeater";
            case 'r': return "Repeater";
            case 'b': return "Bicycle";
            case 'v': return "Van";
            case 'u': return "Truck";
            case 'k': return "Pickup";
            case 'j': return "Jeep";
            case 's': return "Boat";
            case 'Y': return "Yacht";
            case '\'': return "Aircraft";
            case 'O': return "Balloon";
            case '_': return "Weather";
            case 'n': return "Node";
            case 'I': return "TCP/IP";
            case 'a': return "Ambulance";
            case 'f': return "Fire";
            case '!': return "Police";
            default: break;
        }
    } else if (tbl == '\\') {
        switch (code) {
            case '#': return "Digipeater";
            case '&': return "IGate";
            case 'K': return "Kenwood";
            case 'u': return "Truck";
            case 'v': return "Van";
            default: break;
        }
    }
    return NULL;
}

static int _ui_aprsItem(char *buf, uint8_t len, uint8_t index)
{
    if (index >= APRS_M_NUM)
        return -1;
    snprintf(buf, len, "%s", aprsItems[index]);
    return 0;
}

static int _ui_aprsValue(char *buf, uint8_t len, uint8_t index)
{
    int p = _ui_aprsPreset();

    switch (index) {
        case APRS_M_START:
            snprintf(buf, len, "RX/TX");
            return 0;
        case APRS_M_PRESET:
            snprintf(buf, len, "%s", (p < 0) ? "Custom" : aprs_presets[p].name);
            return 0;
        case APRS_M_CUSTOM:
            if (aprsUi->edit_mode && aprsUi->menu_selected == APRS_M_CUSTOM)
                _ui_freqTyped(buf, aprsUi);
            else
                _ui_mdFreq(buf, len, aprs_frequency());
            return 0;
        case APRS_M_CALL:
            snprintf(buf, len, "%s",
                     callsign_isSet(last_state.settings.callsign)
                         ? last_state.settings.callsign
                         : "Not set");
            return 0;
        case APRS_M_SSID: {
            uint8_t s = last_state.settings.aprsSsid;
            if (s == 0)
                snprintf(buf, len, "-7 (def)");
            else if (s >= 16)
                snprintf(buf, len, "None");
            else
                snprintf(buf, len, "-%u", (unsigned)s);
            return 0;
        }
        case APRS_M_POS: {
            int32_t lat = last_state.settings.aprsLatE4;
            int32_t lon = last_state.settings.aprsLonE4;
            if (lat == 0 && lon == 0) {
                snprintf(buf, len, "Not set");
            } else {
                uint32_t al = (uint32_t)(lat < 0 ? -lat : lat);
                uint32_t ao = (uint32_t)(lon < 0 ? -lon : lon);
                snprintf(buf, len, "%c%lu.%lu %c%lu.%lu",
                         lat < 0 ? 'S' : 'N',
                         (unsigned long)(al / 10000u),
                         (unsigned long)((al / 1000u) % 10u),
                         lon < 0 ? 'W' : 'E',
                         (unsigned long)(ao / 10000u),
                         (unsigned long)((ao / 1000u) % 10u));
            }
            return 0;
        }
        case APRS_M_SYM:
            snprintf(buf, len, "%s",
                     aprs_symbolName(last_state.settings.aprsSymbol));
            return 0;
        case APRS_M_PATH:
            snprintf(buf, len, "%s",
                     aprs_pathName(last_state.settings.aprsPath));
            return 0;
        case APRS_M_MSG:
            snprintf(buf, len, "%s",
                     aprs_beaconMsgName(last_state.settings.aprsBeaconMsg));
            return 0;
        case APRS_M_AUTO_BCN:
            snprintf(buf, len, "%s",
                     aprs_beaconIntervalName(last_state.settings.aprsBeaconInt));
            return 0;
    }
    return -1;
}

void _ui_drawAprsMenu(ui_state_t *ui_state)
{
    aprsUi = ui_state;
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "APRS");
    if (ui_state->edit_mode && (ui_state->menu_selected == APRS_M_CALL)) {
        uint16_t rw = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rh = (CONFIG_SCREEN_HEIGHT - (layout.top_h + layout.bottom_h)) / 2;
        point_t ro = { (CONFIG_SCREEN_WIDTH - rw) / 2,
                       (CONFIG_SCREEN_HEIGHT - rh) / 2 };
        gfx_printLine(1, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.menu_font, TEXT_ALIGN_LEFT,
                      color_white, "Callsign");
        gfx_drawRect(ro, rw, rh, color_white, false);
        gfx_printLine(1, 1, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.input_font,
                      TEXT_ALIGN_CENTER, color_white, ui_state->new_callsign);
        return;
    }
    if (ui_state->edit_mode && (ui_state->menu_selected == APRS_M_POS)) {
        uint16_t rw = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rh = (CONFIG_SCREEN_HEIGHT - (layout.top_h + layout.bottom_h)) / 2;
        point_t ro = { (CONFIG_SCREEN_WIDTH - rw) / 2,
                       (CONFIG_SCREEN_HEIGHT - rh) / 2 };
        gfx_printLine(1, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.menu_font, TEXT_ALIGN_LEFT,
                      color_white,
                      ui_state->aprs_pos_field == 0 ? "Latitude (deg)"
                                                    : "Longitude (deg)");
        gfx_drawRect(ro, rw, rh, color_white, false);
        gfx_printLine(1, 1, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.input_font,
                      TEXT_ALIGN_CENTER, color_white, "%s_",
                      ui_state->aprs_pos_buf);
        point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 3) };
        gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdMuted,
                  "*:sign #:. ^v:del OK");
        return;
    }
    if (ui_state->edit_mode && ui_state->edit_meta_text
        && (ui_state->menu_selected == APRS_M_MSG)) {
        uint16_t rw = CONFIG_SCREEN_WIDTH - (layout.horizontal_pad * 2);
        uint16_t rh = (CONFIG_SCREEN_HEIGHT - (layout.top_h + layout.bottom_h)) / 2;
        point_t ro = { (CONFIG_SCREEN_WIDTH - rw) / 2,
                       (CONFIG_SCREEN_HEIGHT - rh) / 2 };
        gfx_printLine(1, 4, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.menu_font, TEXT_ALIGN_LEFT,
                      color_white, "Beacon comment");
        gfx_drawRect(ro, rw, rh, color_white, false);
        gfx_printLine(1, 1, layout.top_h, CONFIG_SCREEN_HEIGHT - layout.bottom_h,
                      layout.horizontal_pad, layout.menu_font,
                      TEXT_ALIGN_CENTER, color_white, ui_state->new_meta_text);
        return;
    }
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_aprsItem,
                          _ui_aprsValue);
}

/* Heard list rows: the callsign, then how long ago and what it sent */
static int _ui_aprsCall(char *buf, uint8_t len, uint8_t index)
{
    aprs_station_t st;
    if (!aprs_heardGet(index, &st))
        return -1;
    snprintf(buf, len, "%s", st.call);
    return 0;
}

static int _ui_aprsAgeType(char *buf, uint8_t len, uint8_t index)
{
    aprs_station_t st;
    char age[8];
    if (!aprs_heardGet(index, &st))
        return -1;
    _ui_mdAge(age, sizeof(age), (uint32_t)getTick() - st.lastHeard);
    snprintf(buf, len, "%s %s", age,
             (st.info.type <= APRS_MICE) ? aprsTypes[st.info.type] : "?");
    return 0;
}

/* Redrawn with every status event (10 a second): new frames and the ages */
void _ui_drawAprsList(ui_state_t *ui_state)
{
    char freq[16];
    uint32_t txTotal = aprs_txTotal();
    uint8_t unread = aprs_msgUnread();

    _ui_mdFreq(freq, sizeof(freq), aprs_frequency());
    gfx_clearScreen();
    if (aprs_txActive()) {
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, mdTx,
                  "%s  TX", freq);
    } else if (txTotal > 0) {
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "%s r%lu t%lu", freq,
                  (unsigned long)aprs_rxTotal(), (unsigned long)txTotal);
    } else {
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "%s  rx %lu", freq,
                  (unsigned long)aprs_rxTotal());
    }
    if (unread > 0) {
        point_t up = { layout.horizontal_pad, (uint16_t)(layout.top_pos.y - 1) };
        gfx_print(up, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT, mdVoice, "M%u",
                  (unsigned)unread);
    }
    if (aprs_heardCount() == 0) {
        uint8_t peak, rms;
        aprs_getAfLevel(&peak, &rms);
        gfx_print(layout.line2_pos, layout.menu_font, TEXT_ALIGN_CENTER,
                  color_white, "Listening...");
        gfx_print(layout.line3_pos, layout.menu_font, TEXT_ALIGN_CENTER,
                  color_white, "AF %u%% pk %u%%", rms, peak);
    } else {
        uint8_t rows = (CONFIG_SCREEN_HEIGHT > 12 + layout.line1_pos.y)
                           ? (uint8_t)((CONFIG_SCREEN_HEIGHT - 12
                                        - layout.line1_pos.y)
                                           / layout.menu_h)
                           : 1;
        _ui_drawMenuListValueMax(ui_state, ui_state->menu_selected,
                                 (rows > 0) ? rows : 1, _ui_aprsCall,
                                 _ui_aprsAgeType);
    }

    if (!aprs_txActive()) {
        point_t bar = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 12) };
        gfx_drawRect(bar, CONFIG_SCREEN_WIDTH, 12, color_black, true);
        gfx_drawHLine(bar.y, 1, mdTrack);
        point_t btxt = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 2) };
        if (last_state.settings.aprsBeaconInt > 0) {
            gfx_print(btxt, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted,
                      "# Bcn * Msg  %s",
                      aprs_beaconIntervalName(last_state.settings.aprsBeaconInt));
        } else {
            gfx_print(btxt, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted,
                      "# Bcn   * Msg (%u)", (unsigned)aprs_msgCount());
        }
    }
}

/** Micro-degrees as degrees with 4 decimals */
static void _ui_aprsDeg(char *buf, size_t len, int32_t udeg)
{
    uint32_t a = (udeg < 0) ? 0u - (uint32_t)udeg : (uint32_t)udeg;
    snprintf(buf, len, "%s%lu.%04lu", (udeg < 0) ? "-" : "",
             (unsigned long)(a / 1000000), (unsigned long)(a % 1000000 / 100));
}

/** Advance buffer offset n by snprintf return r, clamped to cap - 1 */
static size_t _ui_aprsAdvance(size_t n, int r, size_t cap)
{
    if (r <= 0)
        return n;
    size_t add = (size_t)r;
    if (add >= cap - n)
        return cap - 1;
    return n + add;
}

/** One station: path, position, dist/bearing, symbol, Mic-E, text, raw frame */
void _ui_drawAprsDetail(ui_state_t *ui_state)
{
    aprs_station_t st;
    bool found = false;
    char text[512], lat[16], lon[16];
    size_t n = 0;

    for (uint8_t i = 0; !found && aprs_heardGet(i, &st); i++)
        found = (strcmp(st.call, ui_state->aprs_call) == 0);

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
              (found && st.info.emergency) ? mdTx : color_white,
              "%s", ui_state->aprs_call);
    if (!found) {
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  mdMuted, "No longer in list");
        return;
    }

    text[0] = '\0';
    if (st.info.emergency) {
        int r = snprintf(text + n, sizeof(text) - n, "!!! EMERGENCY !!!\n");
        n = _ui_aprsAdvance(n, r, sizeof(text));
    } else if (st.info.micEStatus[0] != '\0') {
        int r = snprintf(text + n, sizeof(text) - n, "Status: %s\n",
                         st.info.micEStatus);
        n = _ui_aprsAdvance(n, r, sizeof(text));
    }
    if (st.count > 0) {
        int r = snprintf(text + n, sizeof(text) - n, "Heard %ux\n",
                         (unsigned)st.count);
        n = _ui_aprsAdvance(n, r, sizeof(text));
    }
    /* TNC2 is SRC>DST,DIGI,...:info: the path is between > and : */
    const char *path = strchr(st.tnc2, '>');
    const char *end = path ? strchr(path, ':') : NULL;
    if (path && end) {
        int r = snprintf(text + n, sizeof(text) - n, "Path %.*s\n",
                         (int)(end - path - 1), path + 1);
        n = _ui_aprsAdvance(n, r, sizeof(text));
    }
    if (st.info.hasPos) {
        _ui_aprsDeg(lat, sizeof(lat), st.info.lat);
        _ui_aprsDeg(lon, sizeof(lon), st.info.lon);
        int r = snprintf(text + n, sizeof(text) - n, "Pos %s %s\n", lat, lon);
        n = _ui_aprsAdvance(n, r, sizeof(text));
        uint32_t dist10 = 0;
        char brg[4];
        if (aprs_distBrg(last_state.settings.aprsLatE4,
                         last_state.settings.aprsLonE4,
                         st.info.lat / 100, st.info.lon / 100,
                         &dist10, brg)) {
            r = snprintf(text + n, sizeof(text) - n, "Dist %lu.%lu km %s\n",
                         (unsigned long)(dist10 / 10u),
                         (unsigned long)(dist10 % 10u), brg);
            n = _ui_aprsAdvance(n, r, sizeof(text));
        }
    }
    if (st.info.hasSpeedCourse) {
        int r = snprintf(text + n, sizeof(text) - n, "Spd %u km/h  %03u deg\n",
                         (unsigned)st.info.speedKmh,
                         (unsigned)st.info.courseDeg);
        n = _ui_aprsAdvance(n, r, sizeof(text));
    }
    {
        const char *symName = _ui_aprsSymLookup(st.info.symTable,
                                                st.info.symCode);
        int r;
        if (symName != NULL)
            r = snprintf(text + n, sizeof(text) - n, "%s  %s (%c%c)\n",
                         (st.info.type <= APRS_MICE) ? aprsTypes[st.info.type]
                                                     : "?",
                         symName,
                         st.info.symTable ? st.info.symTable : ' ',
                         st.info.symCode ? st.info.symCode : ' ');
        else
            r = snprintf(text + n, sizeof(text) - n, "%s  sym %c%c\n",
                         (st.info.type <= APRS_MICE) ? aprsTypes[st.info.type]
                                                     : "?",
                         st.info.symTable ? st.info.symTable : ' ',
                         st.info.symCode ? st.info.symCode : ' ');
        n = _ui_aprsAdvance(n, r, sizeof(text));
    }
    if (st.info.name[0] != '\0') {
        int r = snprintf(text + n, sizeof(text) - n, "%s\n", st.info.name);
        n = _ui_aprsAdvance(n, r, sizeof(text));
    }
    if (st.info.text[0] != '\0') {
        int r = snprintf(text + n, sizeof(text) - n, "%s\n", st.info.text);
        n = _ui_aprsAdvance(n, r, sizeof(text));
    }
    snprintf(text + n, sizeof(text) - n, "\n%s", st.tnc2);

    /* Scrolled by whole lines, no further than the last one */
    fontSize_t font = layout.message_font;
    uint16_t maxX = CONFIG_SCREEN_WIDTH - layout.horizontal_pad;
    int16_t clipTop = layout.top_h + 2;
    int16_t lineH = gfx_measureText(font, "", 0, maxX, SIZE_MAX);
    int16_t over = gfx_measureText(font, text, layout.horizontal_pad, maxX,
                                   SIZE_MAX)
                 - (CONFIG_SCREEN_HEIGHT - clipTop);
    int16_t maxScroll = (over > 0) ? (over + lineH - 1) / lineH : 0;
    if (ui_state->aprs_scroll > maxScroll)
        ui_state->aprs_scroll = maxScroll;

    point_t pos = { layout.horizontal_pad,
                    clipTop + gfx_getFontHeight(font)
                        - ui_state->aprs_scroll * lineH };
    gfx_printBufferClipped(pos, font, TEXT_ALIGN_LEFT, color_white, text, maxX,
                           clipTop, CONFIG_SCREEN_HEIGHT - 1);
}

/** APRS Messages inbox/outbox + canned reply picker */
void _ui_drawAprsMsgs(ui_state_t *ui_state)
{
    uint8_t count = aprs_msgCount();
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "APRS Msgs (%u)", (unsigned)count);

    if (ui_state->aprs_reply_open) {
        static const char *const replies[4] = {
            "QSL", "73", "On my way", "QRV (VFO MHz)"
        };
        point_t pos = layout.line1_pos;
        for (uint8_t i = 0; i < 4; i++) {
            bool sel = (i == ui_state->aprs_reply_sel);
            if (sel) {
                point_t r = { 0, (uint16_t)(pos.y - layout.menu_h + 3) };
                gfx_drawRect(r, CONFIG_SCREEN_WIDTH, layout.menu_h,
                             color_white, true);
            }
            gfx_print(pos, layout.menu_font, TEXT_ALIGN_LEFT,
                      sel ? color_black : color_white, "%s", replies[i]);
            pos.y += layout.menu_h;
        }
        point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 3) };
        gfx_print(hint, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdMuted,
                  "OK:send   ESC:cancel");
        return;
    }

    if (count == 0) {
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  mdMuted, "No messages");
        return;
    }

    uint16_t h = gfx_getFontHeight(FONT_SIZE_8PT);
    uint16_t hs = gfx_getFontHeight(FONT_SIZE_6PT);
    uint16_t rowH = h + hs + 5;
    uint16_t rows = (CONFIG_SCREEN_HEIGHT - layout.top_h - 14) / rowH;
    if (rows == 0)
        rows = 1;
    if (ui_state->aprs_msg_sel >= count)
        ui_state->aprs_msg_sel = (uint8_t)(count - 1u);
    uint16_t first = _ui_listFirst(ui_state->aprs_msg_sel, rows, count);
    point_t pos = { layout.horizontal_pad, (uint16_t)(layout.top_h + h + 2) };

    for (uint8_t i = (uint8_t)first; i < count && i < first + rows; i++) {
        aprs_msg_t m;
        if (!aprs_msgGet(i, &m))
            break;
        bool sel = (i == ui_state->aprs_msg_sel);
        if (sel) {
            point_t r = { 0, (uint16_t)(pos.y - h + 2) };
            gfx_drawRect(r, CONFIG_SCREEN_WIDTH, rowH, color_white, true);
        }
        char head[24], body[36];
        snprintf(head, sizeof(head), "%s%s", m.outgoing ? ">" : "<",
                 m.outgoing ? m.to : m.from);
        gfx_print(pos, FONT_SIZE_8PT, TEXT_ALIGN_LEFT,
                  sel ? color_black : (m.outgoing ? mdGroup : mdVoice),
                  "%s", head);
        if (m.outgoing) {
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT,
                      sel ? color_black : (m.acked ? mdVoice : mdMuted),
                      "%s", m.acked ? "ACK" : "...");
        }
        point_t sub = { pos.x, (uint16_t)(pos.y + hs + 2) };
        snprintf(body, sizeof(body), "%s", m.text);
        _ui_mdFit(body, FONT_SIZE_6PT,
                  CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad);
        gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                  sel ? color_black : mdMuted, "%s", body);
        pos.y += rowH;
    }
    point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 3) };
    gfx_print(hint, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted,
              "OK:reply   ESC:back");
}
#endif

#ifdef CONFIG_BCAST_FM
/**
 * Broadcast FM radio: the station large, what is happening below it, and
 * its signal. From Menu > FM radio.
 */
void _ui_drawBcast(ui_state_t *ui_state)
{
    struct bcastStatus st;
    point_t big, small;
    char text[32];

    bcast_get(&st);
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "FM radio");
    _ui_mdLines(&big, &small);
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif

    if (last_state.channel.mode != OPMODE_FM) {
        _ui_mdBigLine(big, FONT_SIZE_12PT, 0, NULL, mdMuted, "FM mode only",
                      mdMuted);
        gfx_print(small, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdMuted,
                  "side key + 5 changes mode");
        return;
    }

    uint32_t hz = (st.state != BCAST_OFF) ?
                      st.hz :
                      (uint32_t)last_state.settings.bcastFreq * 100000u;
    uint16_t unit = (uint16_t)(hz / 100000u);

    /* The saved station this is, top left */
    for (int i = 0; i < BCAST_PRESETS; i++) {
        if (last_state.settings.bcastPreset[i] == unit) {
            point_t p = { layout.horizontal_pad, layout.top_pos.y };
            gfx_print(p, layout.top_font, TEXT_ALIGN_LEFT, yellow_fab413, "%d",
                      i + 1);
            break;
        }
    }

    snprintf(text, sizeof(text), "%u.%u MHz", unit / 10, unit % 10);
    color_t c = (st.state == BCAST_SEEKING || st.channelBusy) ? mdMuted :
                                                                color_white;
    _ui_mdBigLine(big, FONT_SIZE_16PT, 0, NULL, c, text, c);

    /* Line 1: typing, a message, or the state */
    long long now = getTick();
    if (ui_state->bcast_digits[0] != '\0') {
        gfx_print(l1, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, yellow_fab413,
                  "Go to %s_", ui_state->bcast_digits);
    } else if (ui_state->bcast_note != NULL
               && now - ui_state->bcast_note_tick < 1500) {
        gfx_print(l1, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, yellow_fab413, "%s",
                  ui_state->bcast_note);
    } else if (st.state == BCAST_SEEKING) {
        gfx_print(l1, FONT_SIZE_8PT, TEXT_ALIGN_CENTER, yellow_fab413,
                  "seeking...");
    }

    /* Below: the channel, when it is heard instead */
    if (st.channelBusy) {
        bool tx = rtx_getCurrentStatus().opStatus == TX;
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER,
                  tx ? mdTx : mdVoice, "%s %s", tx ? "TX" : "RX",
                  last_state.channel.name);
    } else {
        gfx_print(small, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdMuted,
                  "hold ^v: seek   hold 1-9: save");
    }

    unsigned rssi = st.rssi;
    _ui_mdMeter("SIG", rssi, 80, _ui_mdTraffic(rssi, 40, 20), 0, "SNR", st.snr,
                15, mdGroup);
}
#endif

#ifdef CONFIG_REPLAY
static const char *_ui_replayModeTag(uint8_t mode)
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
        default:              return "";
    }
}

/**
 * Instant replay playing: an amber banner over the top bar with clip index,
 * elapsed/total seconds, and mode/TG/age from replay_info().
 */
void _ui_drawReplay(void)
{
    struct replayStatus r;

    replay_get(&r);
    if (!r.playing)
        return;

    uint16_t h = layout.top_h;
    point_t origin = { 0, 0 };
    gfx_drawRect(origin, CONFIG_SCREEN_WIDTH, h, yellow_fab413, true);
    point_t pos = { 0, (uint16_t)(layout.top_pos.y - 1) };
    struct replayInfo ri;
    if (replay_info(r.index, &ri)) {
        const char *m = _ui_replayModeTag(ri.tag.mode);
        if (ri.tag.ids && ri.tag.dst != 0)
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_black,
                      "%s TG%lu %u/%u %u/%us", m, (unsigned long)ri.tag.dst,
                      (unsigned)r.index, (unsigned)r.count,
                      (unsigned)r.played, (unsigned)r.length);
        else if (m[0] != '\0')
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_black,
                      "Rpl %s %u/%u %u/%us", m, (unsigned)r.index,
                      (unsigned)r.count, (unsigned)r.played, (unsigned)r.length);
        else
            gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_black,
                      "Replay %u/%u %us/%us", (unsigned)r.index,
                      (unsigned)r.count, (unsigned)r.played, (unsigned)r.length);
    } else {
        gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_black,
                  "Replay %u/%u %us/%us", (unsigned)r.index, (unsigned)r.count,
                  (unsigned)r.played, (unsigned)r.length);
    }
}
#endif

#ifdef CONFIG_SCAN
/* Menu > Range scan: Lower, Upper, Step, Start */
static const char *rscanItems[] = { "Lower", "Upper", "Step", "Start" };
static const ui_state_t *rscanUi;

static void _ui_rscanStepStr(char *buf, size_t len, uint32_t hz)
{
    if (hz % 1000u == 0)
        snprintf(buf, len, "%luk", (unsigned long)(hz / 1000u));
    else if (hz % 100u == 0)
        snprintf(buf, len, "%lu.%luk", (unsigned long)(hz / 1000u),
                 (unsigned long)(hz % 1000u / 100u));
    else
        snprintf(buf, len, "%lu.%02luk", (unsigned long)(hz / 1000u),
                 (unsigned long)(hz % 1000u / 10u));
}

static int _ui_rscanMenuItem(char *buf, uint8_t len, uint8_t index)
{
    if (index >= 4)
        return -1;
    snprintf(buf, len, "%s", rscanItems[index]);
    return 0;
}

static int _ui_rscanMenuValue(char *buf, uint8_t len, uint8_t index)
{
    const ui_state_t *ui = rscanUi;
    uint32_t lo = last_state.settings.scanRangeLo ? last_state.settings.scanRangeLo
                                                  : 144000000U;
    uint32_t hi = last_state.settings.scanRangeHi ? last_state.settings.scanRangeHi
                                                  : 148000000U;
    uint8_t si = (last_state.settings.scanRangeStep < n_freq_steps)
                     ? last_state.settings.scanRangeStep
                     : 4;
    switch (index) {
        case 0:
            if (ui->edit_mode && ui->menu_selected == 0)
                _ui_freqTyped(buf, ui);
            else
                _ui_mdFreq(buf, len, lo);
            return 0;
        case 1:
            if (ui->edit_mode && ui->menu_selected == 1)
                _ui_freqTyped(buf, ui);
            else
                _ui_mdFreq(buf, len, hi);
            return 0;
        case 2:
            _ui_rscanStepStr(buf, len, freq_steps[si]);
            return 0;
        case 3:
            buf[0] = '\0';
            return 0;
    }
    return -1;
}

void _ui_drawRangeScanMenu(ui_state_t *ui_state)
{
    rscanUi = ui_state;
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "Range scan");
    _ui_drawMenuListValue(ui_state, ui_state->menu_selected, _ui_rscanMenuItem,
                          _ui_rscanMenuValue);
}

void _ui_drawRangeScan(ui_state_t *ui_state)
{
    point_t big, small;
    char stepStr[12], footer[48];

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "Range Scan");
    point_t sqp = { layout.horizontal_pad, (uint16_t)(layout.top_pos.y - 1) };
    gfx_print(sqp, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT, mdMuted, "SQ%u",
              (unsigned)last_state.settings.sqlLevel);

    /* Status line */
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif
    gfx_print(l1, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
              ui_state->rscan_busy ? mdVoice : yellow_fab413, "%s",
              ui_state->rscan_busy
                  ? "BUSY"
                  : ((ui_state->rscan_dir < 0) ? "SCAN DOWN" : "SCAN UP"));

    /* Large current frequency */
    _ui_mdLines(&big, &small);
    _ui_mdBigFreq(big, last_state.channel.rx_frequency,
                  ui_state->rscan_busy ? mdVoice : color_white);

    /* Detected CTCSS/DCS tone line */
    if (ui_state->rscan_tone != 0) {
        char toneStr[24];
        if (ui_state->rscan_tone & RTX_TONE_DCS)
            snprintf(toneStr, sizeof(toneStr), "DCS %03o%c",
                     (unsigned)(ui_state->rscan_tone & 0x1ffu),
                     (ui_state->rscan_tone & RTX_TONE_DCS_INV) ? 'I' : 'N');
        else
            snprintf(toneStr, sizeof(toneStr), "CTCSS %u.%u",
                     (unsigned)(ui_state->rscan_tone / 10u),
                     (unsigned)(ui_state->rscan_tone % 10u));
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, mdGroup, "%s",
                  toneStr);
    } else if (ui_state->rscan_busy) {
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, mdMuted,
                  "No tone");
    }

    /* RSSI bar + dBm readout */
    point_t mpos;
    uint16_t mw, mh;
    _ui_mdMeterArea(&mpos, &mw, &mh);
    char dbm[16];
    snprintf(dbm, sizeof(dbm), "%lddBm", (long)last_state.rssi);
    uint16_t dbmW = _ui_mdTextWidth(FONT_SIZE_5PT, dbm) + 4;
    uint16_t barW = (mw > dbmW + 24) ? (uint16_t)(mw - dbmW) : mw;
    uint16_t labelW = gfx_getTextWidth(FONT_SIZE_5PT, "SIG") + 4;
    unsigned slevel = rssiToSlevel(last_state.rssi);
    uint8_t sql = last_state.settings.sqlLevel;
    unsigned mark = (sql == 0) ? 0 : rssiToSlevel(sql_levelToDbm(sql));
    uint16_t barH = 7;
    _ui_mdBar(mpos, barW, barH, labelW, "SIG", slevel, 11,
              ui_state->rscan_busy ? mdVoice : _ui_mdTraffic(slevel, 7, 4));
    if (mark > 0 && mark <= 11) {
        uint16_t x = mpos.x + labelW + (barW - labelW - 1) * mark / 11;
        point_t top = { x, (uint16_t)(mpos.y - 1) };
        point_t bot = { x, (uint16_t)(mpos.y + barH) };
        gfx_drawLine(top, bot, yellow_fab413);
    }
    point_t dbPos = { layout.horizontal_pad, (uint16_t)(mpos.y + barH) };
    gfx_print(dbPos, FONT_SIZE_5PT, TEXT_ALIGN_RIGHT, mdMuted, "%s", dbm);

    /* Footer: Lo-Hi, Step, and key hints */
    uint32_t lo = last_state.settings.scanRangeLo;
    uint32_t hi = last_state.settings.scanRangeHi;
    uint8_t si = (last_state.settings.scanRangeStep < n_freq_steps)
                     ? last_state.settings.scanRangeStep
                     : 4;
    _ui_rscanStepStr(stepStr, sizeof(stepStr), freq_steps[si]);
    snprintf(footer, sizeof(footer), "%lu.%lu-%lu.%lu %s",
             (unsigned long)(lo / 1000000U),
             (unsigned long)(lo % 1000000U / 100000U),
             (unsigned long)(hi / 1000000U),
             (unsigned long)(hi % 1000000U / 100000U), stepStr);
    point_t f1 = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 10) };
    gfx_print(f1, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted, "%s", footer);
    point_t f2 = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 2) };
    gfx_print(f2, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted,
              "UP/DN:Skip  ENT:Use");
}
#endif /* CONFIG_SCAN */

#if defined(CONFIG_DMR_RX) || defined(CONFIG_P25) || defined(CONFIG_YSF) \
    || defined(CONFIG_DSTAR)
/** Length of a time as m:ss */
static void _ui_mdDuration(char *buf, size_t len, long long ms)
{
    long long s = ms / 1000;
    snprintf(buf, len, "%lld:%02lld", s / 60, s % 60);
}
#endif

#ifdef CONFIG_DMR_RX

/**
 * A DMR ID or talkgroup as shown: its name from the channel list's DMR
 * contacts, else its number.
 */
static void _ui_mdId(char *buf, size_t len, uint32_t id)
{
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    name = chlist_dmrName(id);
#endif
    if (name != NULL)
        snprintf(buf, len, "%s", name);
    else
        snprintf(buf, len, "%lu", (unsigned long)id);
}

/** Who a call is to: TG 3020, or the radio called */
static void _ui_mdCallDst(char *buf, size_t len, const struct dmrCall *c)
{
    char id[24];

    if (!c->ids) {
        snprintf(buf, len, "Voice");
        return;
    }
    _ui_mdId(id, sizeof(id), c->dst);
    snprintf(buf, len, "%s %s", c->group ? "TG" : "To", id);
}

/** The timeslot of a call as text */
static const char *_ui_mdSlotName(uint8_t slot)
{
    switch (slot) {
        case 1:
            return "TS1";
        case 2:
            return "TS2";
        default:
            return "Simplex";
    }
}

/** The DMR filters & held TG, in the top bar, yellow while active */
static void _ui_drawDmrTop(const ui_state_t *ui_state)
{
    char text[28] = "";
    uint32_t held = dmrStatus_heldTg();
    uint8_t slots = last_state.settings.dmrSlotFilter;
    uint8_t cc = last_state.settings.dmrColourCode;
    if (last_state.channel.mode == OPMODE_DMR) {
        if ((last_state.channel.dmr.txFlags & DMR_CH_TS_SET) != 0
            && (last_state.channel.dmr.dmr_timeslot == 1
                || last_state.channel.dmr.dmr_timeslot == 2))
            slots = last_state.channel.dmr.dmr_timeslot;
        if ((last_state.channel.dmr.txFlags & DMR_CH_CC_SET) != 0)
            cc = (uint8_t)((last_state.channel.dmr.rxColorCode & 0x0Fu) + 1u);
    }

    if (held != 0) {
        char id[16];
        _ui_mdId(id, sizeof(id), held);
        snprintf(text, sizeof(text), "Hold %.10s", id);
    } else {
        if (slots == 0 && cc == 0)
            return;
        if (slots != 0)
            snprintf(text, sizeof(text), "TS%u", slots);
        if (cc != 0) {
            size_t n = strlen(text);
            snprintf(text + n, sizeof(text) - n, "%sCC%u", (n > 0) ? " " : "",
                     cc - 1);
        }
    }
    uint16_t xOff = (ui_state->input_locked ? 12 : 0)
#ifdef CONFIG_TORCH
                  + (ui_state->torch_on ? 10 : 0)
#endif
                  ;
    point_t pos = { (uint16_t)(layout.horizontal_pad + xOff),
                    (uint16_t)(layout.top_pos.y - 2) };
    gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, yellow_fab413, "%s", text);
}

/** The DMR meter: volume, signal and decoding quality */
/*
 * The DMR signal level: the strongest of the last half second. A DMR mobile
 * sends one timeslot in two, 30 ms on and 30 off, and each reading of the
 * level falls on one or the other: the meter jumped between full and empty.
 */
#define DMR_RSSI_HOLD_MS 500
#define DMR_RSSI_SAMPLES 16

static float _ui_dmrRssi(void)
{
    static float level[DMR_RSSI_SAMPLES];
    static long long at[DMR_RSSI_SAMPLES];
    static unsigned pos;
    long long now = getTick();

    level[pos] = last_state.rssi;
    at[pos] = now;
    pos = (pos + 1) % DMR_RSSI_SAMPLES;

    float max = last_state.rssi;
    for (unsigned i = 0; i < DMR_RSSI_SAMPLES; i++) {
        if (at[i] != 0 && (now - at[i]) <= DMR_RSSI_HOLD_MS && level[i] > max)
            max = level[i];
    }
    return max;
}

static void _ui_drawDmrMeter(const struct dmrStatus *ds)
{
    unsigned slevel = rssiToSlevel(_ui_dmrRssi());
    unsigned quality = 0;

    /* Full at 12% symbol error or better, empty at 40% */
    if (ds->locked && ds->symbolError < 40)
        quality = (ds->symbolError <= 12) ? 255 :
                                            (40 - ds->symbolError) * 255 / 28;
    _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                quality, 255, _ui_mdTraffic(quality, 170, 90));
}

/**
 * DMR main screen. During a call: the talkgroup or radio called large, the
 * talking radio, the timeslot and colour code, and how long it has been
 * talking. Else: what each timeslot is doing, the channel or frequency
 * large, and below it the frequency and the colour code.
 */
#ifdef CONFIG_DMR_TX
/**
 * While transmitting: who is called, as whom, on what, encrypted or not,
 * and for how long; the power and the microphone below.
 *
 * @param memory: memory mode (the channel's name and key), else VFO.
 * @param since: tick the transmission began.
 */
static void _ui_drawDmrTx(bool memory, long long since)
{
    const channel_t *ch = &last_state.channel;
    char text[40], freq[16];
    point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
    point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 3;
    l2.y += 1;
    l3.y -= 1;
    l4.y -= 3;
#endif

    bool encrypted = false;
#ifdef CONFIG_CHLIST
    uint8_t key[5], keyId;
    encrypted = memory && chlist_dmrKey(last_state.channel_index, key, &keyId);
#endif

    /* Line 1: the talkgroup called, large */
    point_t sym = l1;
    sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
              - gfx_getFontHeight(layout.line1_font))
           / 2;
    gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, mdTx,
                   SYMBOL_CALL_MADE);
    char id[24];
    _ui_mdId(id, sizeof(id), dmrTx_talkgroup(last_state.settings.dmrTxTg));
    snprintf(text, sizeof(text), "TG %s", id);
    _ui_mdBigLine(l1, FONT_SIZE_12PT, gfx_getFontHeight(layout.line1_font) + 2,
                  NULL, mdTx, text, mdTx);

    /* Line 2: as whom */
    _ui_mdId(id, sizeof(id), dmrTx_radioId(last_state.settings.dmrTxId));
    gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white, "from %s",
              id);

    /* Line 3: where: the channel, or the frequency, and the colour code */
    _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
    char name[sizeof(ch->name) + 1];
    snprintf(name, sizeof(name), "%s", memory ? ch->name : freq);
    /* A long name is cut so that the colour code stays on the line */
    for (size_t len = strlen(name);; len--) {
        name[len] = '\0';
        snprintf(text, sizeof(text), "%s  CC %u", name,
                 dmrTx_colourCode(last_state.settings.dmrTxCc));
        if (len <= 1
            || _ui_mdTextWidth(layout.line3_font, text)
                   <= CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad)
            break;
    }
    gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s", text);

    /* Line 4: transmitting, for how long, and the privacy */
    char d[24];
    _ui_mdDuration(d, sizeof(d), getTick() - since);
    if (encrypted) {
        gfx_drawSymbol(l4, layout.line4_symbol_size, TEXT_ALIGN_LEFT, mdWarn,
                       SYMBOL_LOCK);
        gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdWarn,
                  "Encrypted TX %s", d);
    } else {
        gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTx,
                  "Transmitting %s", d);
    }

    /* The power set, of 5 W, and the microphone */
    _ui_mdMeter("PWR", ch->power / 100, 50, mdTx, 0, "MIC", _ui_micBar(), 255,
                mdTx);
}
#endif

void _ui_drawDmrMain(ui_state_t *ui_state, bool memory)
{
    (void)ui_state;
    struct dmrStatus ds;
    long long now = getTick();
    char text[40], freq[16];

#ifdef CONFIG_DMR_TX
    /* Transmitting (PTT or VOX): what goes out, not what was heard */
    static bool wasTx;
    static long long txSince;
    bool tx = (rtx_getCurrentStatus().opStatus == TX);
    if (tx && !wasTx)
        txSince = now;
    wasTx = tx;
    if (tx) {
        _ui_drawDmrTx(memory, txSince);
        return;
    }
#endif

    dmr_getStatus(&ds);
    _ui_drawDmrTop(ui_state);

    const struct dmrStatusCall *sc = dmr_shownCall(&ds, now);
    if (sc != NULL) {
        const struct dmrCall *c = &sc->call;
        point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
        point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
        l1.y += 3;
        l2.y += 1;
        l3.y -= 1;
        l4.y -= 3;
#endif
        bool emergency = c->ids && (c->options & DMR_OPT_EMERGENCY);
        color_t dstColor = emergency ? mdTx : mdGroup;

        point_t sym = l1;
        sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
                  - gfx_getFontHeight(layout.line1_font))
               / 2;
        gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, dstColor,
                       SYMBOL_CALL_RECEIVED);
        _ui_mdCallDst(text, sizeof(text), c);
        _ui_mdBigLine(l1, FONT_SIZE_12PT,
                      gfx_getFontHeight(layout.line1_font) + 2, NULL, dstColor,
                      text, dstColor);

        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       color_white, SYMBOL_CALL_MADE);
        char alias[32] = "";
        if (dmr_getAlias(c->slot, alias, sizeof(alias))) {
            _ui_mdFit(alias, layout.line2_font,
                      CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad - 14);
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white,
                      "%s", alias);
        } else if (c->ids) {
            _ui_mdId(text, sizeof(text), c->src);
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white,
                      "%s", text);
        } else
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, mdMuted,
                      "unknown");

        uint8_t other = (c->slot == 1) ? 2 : (c->slot == 2) ? 1 : 0;
        bool otherAct = (other != 0) && ds.slot[other].active;
        if (otherAct)
            snprintf(text, sizeof(text), "%s CC%u [TS%u]",
                     _ui_mdSlotName(c->slot), c->colourCode, (unsigned)other);
        else
            snprintf(text, sizeof(text), "%s  CC %u%s", _ui_mdSlotName(c->slot),
                     c->colourCode, c->lateEntry ? "  late" : "");
        gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s",
                  text);

        bool privToMe = c->ids && !c->group
                     && (last_state.settings.dmrTxId != 0)
                     && (c->dst == last_state.settings.dmrTxId);
        if (emergency) {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTx,
                      "Emergency");
        } else if (c->encrypted && sc->decrypted) {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdVoice,
                      "Decrypted");
        } else if (c->encrypted) {
            gfx_drawSymbol(l4, layout.line4_symbol_size, TEXT_ALIGN_LEFT,
                           mdWarn, SYMBOL_LOCK);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdWarn,
                      "Encrypted");
        } else if (privToMe) {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdVoice,
                      sc->active ? "Private call" : "Reply (PTT)");
        } else if (sc->active) {
            char d[24];
            _ui_mdDuration(d, sizeof(d), now - sc->start);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTalk,
                      "Voice %s", d);
        } else {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdMuted,
                      "Ended");
        }
        _ui_drawDmrMeter(&ds);
        return;
    }

    /*
     * No call. Line 1: mode, last heard / CSBK / Data / BS indicators, CC.
     */
    point_t big, small;
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif
    _ui_mdLines(&big, &small);

    struct mdPiece p[5];
    size_t n = 0;
    snprintf(p[n].text, sizeof(p[n].text), "DMR");
    p[n++].color = mdMuted;
    bool recentData = (ds.lastData != 0) && ((now - ds.lastData) < 1500)
                   && (ds.lastDataType != DMR_DT_IDLE);
    if (recentData) {
        if (ds.lastDataType == DMR_DT_CSBK)
            snprintf(p[n].text, sizeof(p[n].text), "CSBK");
        else
            snprintf(p[n].text, sizeof(p[n].text), "Data TS%u",
                     (unsigned)(ds.lastDataSlot ? ds.lastDataSlot : 1));
        p[n++].color = mdGroup;
    } else if (ds.nRecent > 0) {
        char age[16];
        if (ds.recent[0].call.ids)
            _ui_mdId(p[n].text, sizeof(p[n].text), ds.recent[0].call.src);
        else
            _ui_mdCallDst(p[n].text, sizeof(p[n].text), &ds.recent[0].call);
        p[n++].color = mdGroup;
        _ui_mdAge(age, sizeof(age), now - ds.recent[0].last);
        snprintf(p[n].text, sizeof(p[n].text), "%s ago", age);
        p[n++].color = mdMuted;
    } else if (ds.locked) {
        if (ds.sync == DMR_SYNC_BS) {
            snprintf(p[n].text, sizeof(p[n].text), "T1* T2*");
            p[n++].color = mdPlace;
        } else {
            snprintf(p[n].text, sizeof(p[n].text), "Simplex");
            p[n++].color = mdMuted;
        }
    }
    if (ds.locked && ds.ccKnown) {
        bool ccDiff = false;
#ifdef CONFIG_DMR_TX
        uint8_t txCc = dmrTx_colourCode(last_state.settings.dmrTxCc);
        ccDiff = !last_state.settings.dmrTxCcFollowRx
              && !last_state.channel.rx_only && (ds.colourCode != txCc);
#endif
        if (ccDiff) {
            snprintf(p[n].text, sizeof(p[n].text), "CC%u!=", ds.colourCode);
            p[n++].color = mdWarn;
        } else {
            snprintf(p[n].text, sizeof(p[n].text), "CC %u", ds.colourCode);
            p[n++].color = mdPlace;
        }
    }
    n = _ui_mdFitHeard(p, n);
    _ui_mdPieces(l1, FONT_SIZE_6PT, p, n);

    uint32_t hz = (ds.tunedHz != 0) ? ds.tunedHz :
                                      last_state.channel.rx_frequency;
    _ui_mdFreq(freq, sizeof(freq), hz);

    if (memory)
        _ui_mdDrawMemTitle(big, color_white, last_state.channel.name, freq);
    else
        _ui_mdBigFreq(big, hz, color_white);

    if (_ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        _ui_mdSmallLine(small, yellow_fab413, text);
    } else if (ds.locked && ds.sync == DMR_SYNC_BS) {
        n = 0;
        for (uint8_t t = 1; t <= 2; t++) {
            snprintf(p[n].text, sizeof(p[n].text), "TS%u %s", t,
                     ds.slot[t].active ? "call" : "idle");
            p[n++].color = ds.slot[t].active ? mdTalk : mdMuted;
        }
        _ui_mdPieces(small, layout.line4_font, p, n);
    } else {
        color_t sCol = mdMuted;
#ifdef CONFIG_DMR_TX
        if (last_state.channel.rx_only) {
            snprintf(text, sizeof(text), memory ? "Ch%u RX only" : "RX only",
                     last_state.channel_number);
        } else if (last_state.settings.dmrTxId == 0) {
            snprintf(text, sizeof(text), "Set ID");
            sCol = mdWarn;
        } else {
            char pwr[10];
            _ui_mdPowerStr(pwr, sizeof(pwr), &last_state.channel);
            uint32_t tg = (last_state.channel.dmr.txTg != 0)
                              ? last_state.channel.dmr.txTg
                              : dmrTx_talkgroup(last_state.settings.dmrTxTg);
            snprintf(text, sizeof(text), "%s%lu %s",
                     last_state.settings.dmrTxPrivate ? "PC" : "TG",
                     (unsigned long)tg, pwr);
        }
#else
        if (memory)
            snprintf(text, sizeof(text), "Ch %u  %s", last_state.channel_number,
                     freq);
        else
            snprintf(text, sizeof(text), "RX only");
#endif
        _ui_mdSmallLine(small, sCol, text);
#ifdef CONFIG_CHLIST
        uint8_t key[5], keyId;
        if (memory && chlist_dmrKey(last_state.channel_index, key, &keyId))
            gfx_drawSymbol(small, layout.line4_symbol_size, TEXT_ALIGN_LEFT,
                           mdWarn, SYMBOL_LOCK);
#endif
    }

    _ui_drawDmrMeter(&ds);
}

#ifdef CONFIG_NXDN_RX
/** Who an NXDN call is to: TG 100, or the unit called */
static void _ui_nxdnCallDst(char *buf, size_t len, const struct nxdnCall *c)
{
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    if (c->ids)
        name = chlist_nxdnName(c->dst);
#endif
    if (!c->ids)
        snprintf(buf, len, "Voice");
    else if (name != NULL)
        snprintf(buf, len, "%s", name);
    else
        snprintf(buf, len, "%s %u", c->group ? "TG" : "To", c->dst);
}

/** An NXDN unit as shown: its name from the list (NXDN_ID), else ID n */
static void _ui_nxdnUnit(char *buf, size_t len, uint16_t id)
{
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    name = chlist_nxdnName(id);
#endif
    if (name != NULL)
        snprintf(buf, len, "%s", name);
    else
        snprintf(buf, len, "ID %u", id);
}

static const char *_ui_nxdnCipher(uint8_t cipher)
{
    switch (cipher) {
        case NXDN_CIPHER_SCRAMBLER:
            return "Scrambled";
        case NXDN_CIPHER_DES:
            return "DES";
        case NXDN_CIPHER_AES:
            return "AES";
        default:
            return "Encrypted";
    }
}

/** The NXDN meter: volume, signal and decoding quality, as DMR's */
static void _ui_drawNxdnMeter(const struct nxdnStatus *ns)
{
    unsigned slevel = rssiToSlevel(last_state.rssi);
    unsigned quality = 0;

    if (ns->locked && ns->symbolError < 40)
        quality = (ns->symbolError <= 12) ? 255 :
                                            (40 - ns->symbolError) * 255 / 28;
    _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                quality, 255, _ui_mdTraffic(quality, 170, 90));
}

/**
 * NXDN main screen, as DMR's. During a call: the group or unit called
 * large, the talking unit, the RAN (and the traffic channel of a call
 * followed from a control channel), and how long it has been talking.
 * Else: the last call heard ("NXDN CC" on a control channel), the channel
 * or frequency large, and below it the frequency.
 */
#ifdef CONFIG_NXDN_TX
/**
 * While transmitting: who is called, as whom, on what, for how long; the
 * power and the microphone below.
 *
 * @param memory: memory mode (the channel's name), else VFO.
 * @param since: tick the transmission began.
 */
static void _ui_drawNxdnTx(bool memory, long long since)
{
    const channel_t *ch = &last_state.channel;
    char text[40], freq[16], id[24];
    point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
    point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 3;
    l2.y += 1;
    l3.y -= 1;
    l4.y -= 3;
#endif

    /* Line 1: the talkgroup called, large, by name if the list has it */
    point_t sym = l1;
    sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
              - gfx_getFontHeight(layout.line1_font))
           / 2;
    gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, mdTx,
                   SYMBOL_CALL_MADE);
    uint16_t tg = nxdnTx_talkgroup(last_state.settings.nxdnTxTg);
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    name = chlist_nxdnName(tg);
#endif
    if (name != NULL)
        snprintf(text, sizeof(text), "%s", name);
    else
        snprintf(text, sizeof(text), "TG %u", tg);
    _ui_mdBigLine(l1, FONT_SIZE_12PT, gfx_getFontHeight(layout.line1_font) + 2,
                  NULL, mdTx, text, mdTx);

    /* Line 2: as whom */
    _ui_nxdnUnit(id, sizeof(id), nxdnTx_unitId(last_state.settings.nxdnTxId));
    gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white, "from %s",
              id);

    /* Line 3: the channel, or the frequency, and the RAN; a long name cut */
    _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
    char where[sizeof(ch->name) + 1];
    snprintf(where, sizeof(where), "%s", memory ? ch->name : freq);
    for (size_t len = strlen(where);; len--) {
        where[len] = '\0';
        snprintf(text, sizeof(text), "%s  RAN %u", where,
                 nxdnTx_ran(last_state.settings.nxdnTxRan));
        if (len <= 1
            || _ui_mdTextWidth(layout.line3_font, text)
                   <= CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad)
            break;
    }
    gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s", text);

    /* Line 4: transmitting, for how long */
    char d[24];
    _ui_mdDuration(d, sizeof(d), getTick() - since);
    gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTx, "Transmitting %s",
              d);

    _ui_mdMeter("PWR", ch->power / 100, 50, mdTx, 0, "MIC", _ui_micBar(), 255,
                mdTx);
}
#endif

void _ui_drawNxdnMain(ui_state_t *ui_state, bool memory)
{
    (void)ui_state;
    struct nxdnStatus ns;
    long long now = getTick();
    char text[40], freq[16];

#ifdef CONFIG_NXDN_TX
    static bool wasTx;
    static long long txSince;
    bool tx = (rtx_getCurrentStatus().opStatus == TX);
    if (tx && !wasTx)
        txSince = now;
    wasTx = tx;
    if (tx) {
        _ui_drawNxdnTx(memory, txSince);
        return;
    }
#endif

    nxdn_getStatus(&ns);

    const struct nxdnStatusCall *sc = nxdn_shownCall(&ns, now);
    if (sc != NULL) {
        const struct nxdnCall *c = &sc->call;
        point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
        point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
        l1.y += 3;
        l2.y += 1;
        l3.y -= 1;
        l4.y -= 3;
#endif
        bool emergency = c->ids && c->emergency;
        color_t dstColor = emergency ? mdTx : mdGroup;

        point_t sym = l1;
        sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
                  - gfx_getFontHeight(layout.line1_font))
               / 2;
        gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, dstColor,
                       SYMBOL_CALL_RECEIVED);
        _ui_nxdnCallDst(text, sizeof(text), c);
        _ui_mdBigLine(l1, FONT_SIZE_12PT,
                      gfx_getFontHeight(layout.line1_font) + 2, NULL, dstColor,
                      text, dstColor);

        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       color_white, SYMBOL_CALL_MADE);
        if (c->ids) {
            _ui_nxdnUnit(text, sizeof(text), c->src);
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white,
                      "%s", text);
        } else
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, mdMuted,
                      "unknown");

        const char *nxTag = last_state.settings.nxdn96 ? "NXDN96" : "NXDN48";
        if (ns.followHz != 0) {
            /* Followed from a control channel: the traffic channel */
            _ui_mdFreq(freq, sizeof(freq), ns.followHz);
            snprintf(text, sizeof(text), "RAN %u  %s", c->ran, freq);
        } else if (c->ranKnown)
            snprintf(text, sizeof(text), "%s  RAN %u%s", nxTag, c->ran,
                     c->lateEntry ? "  late" : "");
        else
            snprintf(text, sizeof(text), "%s%s", nxTag,
                     c->lateEntry ? "  late" : "");
        gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s",
                  text);

        if (emergency) {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTx,
                      "Emergency");
        } else if (c->ids && c->cipher != NXDN_CIPHER_NONE) {
            gfx_drawSymbol(l4, layout.line4_symbol_size, TEXT_ALIGN_LEFT,
                           mdWarn, SYMBOL_LOCK);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdWarn, "%s",
                      _ui_nxdnCipher(c->cipher));
        } else if (sc->active) {
            char d[24];
            _ui_mdDuration(d, sizeof(d), now - sc->start);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTalk,
                      "Voice %s", d);
        } else {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdMuted,
                      "Ended");
        }
        _ui_drawNxdnMeter(&ns);
        return;
    }

    /* No call: line 1 the mode, the last call heard and the RAN */
    point_t big, small;
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif
    _ui_mdLines(&big, &small);

    struct mdPiece p[4];
    size_t n = 0;
    snprintf(p[n].text, sizeof(p[n].text),
             ns.control ? (last_state.settings.nxdn96 ? "NX96 CC" : "NX48 CC")
                        : (last_state.settings.nxdn96 ? "NXDN96" : "NXDN48"));
    p[n++].color = mdMuted;
    if (ns.nRecent > 0) {
        char age[16];
        if (ns.recent[0].call.ids)
            _ui_nxdnUnit(p[n].text, sizeof(p[n].text), ns.recent[0].call.src);
        else
            snprintf(p[n].text, sizeof(p[n].text), "Voice");
        p[n++].color = mdGroup;
        _ui_mdAge(age, sizeof(age), now - ns.recent[0].last);
        snprintf(p[n].text, sizeof(p[n].text), "%s ago", age);
        p[n++].color = mdMuted;
    } else if (ns.locked) {
        snprintf(p[n].text, sizeof(p[n].text), "Carrier");
        p[n++].color = mdMuted;
    }
    if (ns.locked && ns.ranKnown) {
        snprintf(p[n].text, sizeof(p[n].text), "RAN %u", ns.ran);
        p[n++].color = mdPlace;
    }
    n = _ui_mdFitHeard(p, n);
    _ui_mdPieces(l1, FONT_SIZE_6PT, p, n);

    uint32_t hz = (ns.tunedHz != 0) ? ns.tunedHz :
                                      last_state.channel.rx_frequency;
    _ui_mdFreq(freq, sizeof(freq), hz);

    if (memory)
        _ui_mdDrawMemTitle(big, color_white, last_state.channel.name, freq);
    else
        _ui_mdBigFreq(big, hz, color_white);

    if (_ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        _ui_mdSmallLine(small, yellow_fab413, text);
    } else {
        color_t sCol = mdMuted;
#ifdef CONFIG_NXDN_TX
        if (last_state.channel.rx_only) {
            snprintf(text, sizeof(text), memory ? "Ch%u RX only" : "RX only",
                     last_state.channel_number);
        } else if (last_state.settings.nxdnTxId == 0) {
            snprintf(text, sizeof(text), "Set ID");
            sCol = mdWarn;
        } else {
            char pwr[10];
            _ui_mdPowerStr(pwr, sizeof(pwr), &last_state.channel);
            uint16_t tg = (last_state.channel.nxdn.txTg != 0)
                              ? last_state.channel.nxdn.txTg
                              : nxdnTx_talkgroup(last_state.settings.nxdnTxTg);
            snprintf(text, sizeof(text), "TG%u %s", (unsigned)tg, pwr);
        }
#else
        if (memory)
            snprintf(text, sizeof(text), "Ch %u  %s", last_state.channel_number,
                     freq);
        else
            snprintf(text, sizeof(text), "RX only");
#endif
        _ui_mdSmallLine(small, sCol, text);
    }

    _ui_drawNxdnMeter(&ns);
}
#endif /* CONFIG_NXDN_RX */

#endif /* CONFIG_DMR_RX */

#ifdef CONFIG_P25

/** Format a P25 call destination (TG alias/number or unit ID) */
static void _ui_p25CallDst(char *buf, size_t len, const struct p25Call *c)
{
    const char *name = NULL;

    if (!c->ids) {
        snprintf(buf, len, "Voice");
        return;
    }
    if (c->group) {
#ifdef CONFIG_CHLIST
        name = chlist_p25TgName(c->tgid, NULL);
#endif
        if (name != NULL)
            snprintf(buf, len, "%s", name);
        else
            snprintf(buf, len, "TG %u", (unsigned)c->tgid);
    } else {
#ifdef CONFIG_CHLIST
        name = chlist_p25RidName(c->dst);
#endif
        if (name != NULL)
            snprintf(buf, len, "%s", name);
        else
            snprintf(buf, len, "To %lu", (unsigned long)c->dst);
    }
}

/** Format a P25 source radio ID (alias from P25X or numeric ID) */
static void _ui_p25Src(char *buf, size_t len, uint32_t rid)
{
    const char *name = NULL;
#ifdef CONFIG_CHLIST
    name = chlist_p25RidName(rid);
#endif
    if (name != NULL)
        snprintf(buf, len, "%s", name);
    else
        snprintf(buf, len, "ID %lu", (unsigned long)rid);
}

/** P25 meter: SIG (S-level) and DEC (symbol error quality), traffic light */
static void _ui_drawP25Meter(const struct p25Status *ps)
{
    unsigned slevel = rssiToSlevel(last_state.rssi);
    unsigned quality = 0;

    if (ps->locked && ps->symbolError < 40u)
        quality = (ps->symbolError <= 12u)
                      ? 255u
                      : (40u - ps->symbolError) * 255u / 28u;
    _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                quality, 255, _ui_mdTraffic(quality, 170, 90));
}

/**
 * P25 Phase 1 main screen (160x128 RGB565).
 * During a call: TGID/alias large, Source RID/alias, VC freq / NAC, and
 * ENC <ALG> / Voice m:ss / Emergency badge.
 * When idle or on CC: mode badge (P25 / P25T CC / VC), CC quality %, NAC,
 * frequency/channel name large, and SYS XXX SXX or Ch/freq below.
 */
#ifdef CONFIG_P25_TX
static void _ui_drawP25Tx(bool memory, long long since)
{
    const channel_t *ch = &last_state.channel;
    char text[48], freq[16];
    point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
    point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 3;
    l2.y += 1;
    l3.y -= 1;
    l4.y -= 3;
#endif

    point_t sym = l1;
    sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
              - gfx_getFontHeight(layout.line1_font))
           / 2;
    gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, mdTx,
                   SYMBOL_CALL_MADE);
    snprintf(text, sizeof(text), "TG %u",
             (unsigned)p25Tx_talkgroup(last_state.settings.p25TxTg));
    _ui_mdBigLine(l1, FONT_SIZE_12PT, gfx_getFontHeight(layout.line1_font) + 2,
                  NULL, mdTx, text, mdTx);

    uint32_t rid = p25Tx_radioId(last_state.settings.p25TxId,
                                 last_state.settings.dmrTxId);
    gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white,
              "ID %lu", (unsigned long)rid);

    _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
    char name[sizeof(ch->name) + 1];
    snprintf(name, sizeof(name), "%s", memory ? ch->name : freq);
    for (size_t len = strlen(name);; len--) {
        name[len] = '\0';
        snprintf(text, sizeof(text), "%s  NAC %03X", name,
                 (unsigned)p25Tx_effectiveNac(ch, last_state.settings.p25TxNac));
        if (len <= 1
            || _ui_mdTextWidth(layout.line3_font, text)
                   <= CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad)
            break;
    }
    gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s", text);

    char d[24];
    _ui_mdDuration(d, sizeof(d), getTick() - since);
    gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTx,
              "P25 TX %s", d);

    _ui_mdMeter("PWR", ch->power / 100, 50, mdTx, 0, "MIC", _ui_micBar(), 255,
                mdTx);
}
#endif

void _ui_drawP25Main(ui_state_t *ui_state, bool memory)
{
    struct p25Status ps;
    long long now = getTick();
    char text[40], freq[16];

#ifdef CONFIG_P25_TX
    static bool wasTx;
    static long long txSince;
    bool tx = (rtx_getCurrentStatus().opStatus == TX);
    if (tx && !wasTx)
        txSince = now;
    wasTx = tx;
    if (tx) {
        (void)ui_state;
        _ui_drawP25Tx(memory, txSince);
        return;
    }
#endif

    p25_getStatus(&ps);

    const struct p25StatusCall *sc = p25_shownCall(&ps, now);
    if (sc != NULL) {
        const struct p25Call *c = &sc->call;
        point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
        point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
        l1.y += 3;
        l2.y += 1;
        l3.y -= 1;
        l4.y -= 3;
#endif
        color_t dstColor = c->emergency ? mdTx : mdGroup;

        point_t sym = l1;
        sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
                  - gfx_getFontHeight(layout.line1_font))
               / 2;
        gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, dstColor,
                       SYMBOL_CALL_RECEIVED);
        if (c->group && ps.patchMember != 0) {
            const char *mname = NULL;
#ifdef CONFIG_CHLIST
            mname = chlist_p25TgName(ps.patchMember, NULL);
#endif
            if (mname != NULL)
                snprintf(text, sizeof(text), "%s (P)", mname);
            else
                snprintf(text, sizeof(text), "TG %u (P)",
                         (unsigned)ps.patchMember);
        } else {
            _ui_p25CallDst(text, sizeof(text), c);
        }
        _ui_mdBigLine(l1, FONT_SIZE_12PT,
                      gfx_getFontHeight(layout.line1_font) + 2, NULL, dstColor,
                      text, dstColor);

        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       color_white, SYMBOL_CALL_MADE);
        if (c->ids && c->src != 0) {
            _ui_p25Src(text, sizeof(text), c->src);
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white,
                      "%s", text);
        } else {
            gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, mdMuted,
                      "unknown");
        }

        uint16_t nacVal = c->nacKnown ? c->nac : ps.nac;
        bool hasNac = c->nacKnown || ps.nacKnown;
        if (ps.trunked && ps.vcHz != 0) {
            snprintf(freq, sizeof(freq), "%lu.%04lu",
                     (unsigned long)(ps.vcHz / 1000000u),
                     (unsigned long)(ps.vcHz % 1000000u / 100u));
            if (hasNac)
                snprintf(text, sizeof(text), "VC %s NAC %03X", freq,
                         (unsigned)(nacVal & 0x0FFFu));
            else
                snprintf(text, sizeof(text), "VC %s", freq);
            if (_ui_mdTextWidth(layout.line3_font, text)
                > CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad)
                snprintf(text, sizeof(text), "VC %s", freq);
        } else if (hasNac) {
            snprintf(text, sizeof(text), "P25  NAC %03X",
                     (unsigned)(nacVal & 0x0FFFu));
        } else {
            snprintf(text, sizeof(text), "P25");
        }
        gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s",
                  text);

        if (c->emergency && c->encrypted) {
            const char *alg = p25Status_algName(c->algId);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTx,
                      "EMERG ENC %s", alg);
        } else if (c->emergency) {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTx,
                      "Emergency");
        } else if (c->encrypted) {
            const char *alg = p25Status_algName(c->algId);
            gfx_drawSymbol(l4, layout.line4_symbol_size, TEXT_ALIGN_LEFT,
                           mdWarn, SYMBOL_LOCK);
            if (c->keyId != 0)
                gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdWarn,
                          "ENC %s k%04X", alg, (unsigned)c->keyId);
            else if (strcmp(alg, "ENC") == 0 || strcmp(alg, "CLR") == 0)
                gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdWarn,
                          "ENC");
            else
                gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdWarn,
                          "ENC %s", alg);
        } else if (sc->active) {
            char d[24];
            _ui_mdDuration(d, sizeof(d), now - sc->start);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTalk,
                      "Voice %s", d);
        } else {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdMuted,
                      "Ended");
        }
        _ui_drawP25Meter(&ps);
        return;
    }

    /* Idle or control channel view */
    point_t big, small;
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif
    _ui_mdLines(&big, &small);

    struct mdPiece p[4];
    size_t n = 0;
    if (ps.trunked) {
        if (ps.trunkState == P25_TRUNK_VC_ACQUIRE
            || ps.trunkState == P25_TRUNK_VC_ACTIVE) {
            snprintf(p[n].text, sizeof(p[n].text), "VC");
            p[n++].color = mdTalk;
        } else if (ps.trunkState == P25_TRUNK_CC_HUNT) {
            snprintf(p[n].text, sizeof(p[n].text), "P25T CC");
            p[n++].color = mdWarn;
        } else {
            snprintf(p[n].text, sizeof(p[n].text), "P25T CC");
            p[n++].color = ps.ccLocked ? mdPlace : mdMuted;
        }
        if (ps.ccLocked) {
            snprintf(p[n].text, sizeof(p[n].text), "CC %u%%",
                     (unsigned)ps.ccQuality);
            p[n++].color = _ui_mdTraffic(ps.ccQuality, 70, 35);
        }
    } else {
        snprintf(p[n].text, sizeof(p[n].text), "P25");
        p[n++].color = mdMuted;
        if (ps.nRecent > 0) {
            char age[16];
            _ui_p25CallDst(p[n].text, sizeof(p[n].text), &ps.recent[0].call);
            p[n++].color = mdGroup;
            _ui_mdAge(age, sizeof(age), now - ps.recent[0].last);
            snprintf(p[n].text, sizeof(p[n].text), "%s ago", age);
            p[n++].color = mdMuted;
        } else if (ps.locked) {
            snprintf(p[n].text, sizeof(p[n].text), "Carrier");
            p[n++].color = mdMuted;
        }
    }
    if (ps.nacKnown && n < 4) {
        snprintf(p[n].text, sizeof(p[n].text), "NAC %03X",
                 (unsigned)(ps.nac & 0x0FFFu));
        p[n++].color = mdPlace;
    }
    n = _ui_mdFitHeard(p, n);
    _ui_mdPieces(l1, FONT_SIZE_6PT, p, n);

    uint32_t hz = (ps.tunedHz != 0) ? ps.tunedHz
                                    : last_state.channel.rx_frequency;
    _ui_mdFreq(freq, sizeof(freq), hz);

    if (memory)
        _ui_mdDrawMemTitle(big, color_white, last_state.channel.name, freq);
    else
        _ui_mdBigFreq(big, hz, color_white);

    if (_ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        _ui_mdSmallLine(small, yellow_fab413, text);
    } else if (ps.trunked && ps.lastMiss.reason != P25_MISS_NONE
               && (now - ps.lastMiss.tickMs) < 3000) {
        const struct p25GrantMiss *m = &ps.lastMiss;
        switch (m->reason) {
            case P25_MISS_TDMA:
                snprintf(text, sizeof(text), "%u Ph2", (unsigned)m->tgid);
                break;
            case P25_MISS_BAND:
                snprintf(text, sizeof(text), "%u %lu.%02lu band",
                         (unsigned)m->tgid,
                         (unsigned long)(m->freqHz / 1000000u),
                         (unsigned long)(m->freqHz % 1000000u / 10000u));
                break;
            case P25_MISS_ENC:
                snprintf(text, sizeof(text), "%u ENC", (unsigned)m->tgid);
                break;
            case P25_MISS_NOIDEN:
                snprintf(text, sizeof(text), "%u no IDEN", (unsigned)m->tgid);
                break;
            case P25_MISS_NOFOLLOW:
                snprintf(text, sizeof(text), "%u -> %lu.%03lu",
                         (unsigned)m->tgid,
                         (unsigned long)(m->freqHz / 1000000u),
                         (unsigned long)(m->freqHz % 1000000u / 1000u));
                break;
            default:
                snprintf(text, sizeof(text), "%u skipped", (unsigned)m->tgid);
                break;
        }
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, mdWarn, "%s",
                  text);
    } else if (ps.trunked && ps.sysId != 0) {
        if (ps.siteId != 0 || ps.rfssId != 0)
            snprintf(text, sizeof(text), "SYS %03X %u-%u",
                     (unsigned)(ps.sysId & 0x0FFFu), (unsigned)ps.rfssId,
                     (unsigned)ps.siteId);
        else
            snprintf(text, sizeof(text), "SYS %03X",
                     (unsigned)(ps.sysId & 0x0FFFu));
        gfx_print(small, layout.line4_font, TEXT_ALIGN_CENTER, mdPlace, "%s",
                  text);
    } else {
        color_t sCol = mdMuted;
#ifdef CONFIG_P25_TX
        if (ps.trunked || last_state.channel.rx_only) {
            snprintf(text, sizeof(text), memory ? "Ch%u RX only" : "RX only",
                     last_state.channel_number);
        } else if (last_state.settings.p25TxId == 0
                   && last_state.settings.dmrTxId == 0) {
            snprintf(text, sizeof(text), "Set ID");
            sCol = mdWarn;
        } else {
            char pwr[10];
            _ui_mdPowerStr(pwr, sizeof(pwr), &last_state.channel);
            snprintf(text, sizeof(text), "TG%u %03X %s",
                     (unsigned)p25Tx_talkgroup(last_state.settings.p25TxTg),
                     (unsigned)p25Tx_effectiveNac(&last_state.channel,
                                                  last_state.settings.p25TxNac),
                     pwr);
        }
#else
        if (memory)
            snprintf(text, sizeof(text), "Ch %u  %s", last_state.channel_number,
                     freq);
        else
            snprintf(text, sizeof(text), "RX only");
#endif
        _ui_mdSmallLine(small, sCol, text);
    }

    _ui_drawP25Meter(&ps);
}

static const char *_ui_p25MissName(uint8_t reason)
{
    switch (reason) {
        case P25_MISS_NOIDEN:   return "no IDEN";
        case P25_MISS_BAND:     return "out of band";
        case P25_MISS_TDMA:     return "Phase 2";
        case P25_MISS_ENC:      return "encrypted";
        case P25_MISS_NOFOLLOW: return "follow off";
        case P25_MISS_FILTER:   return "filtered";
        default:                return NULL;
    }
}

/**
 * Recent P25 calls, newest first: Enter toggles detail overlay, # holds TG,
 * * toggles lockout (shown as L/O tag).
 */
void _ui_drawP25Recent(ui_state_t *ui_state)
{
    struct p25Status ps;
    long long now = getTick();

    p25_getStatus(&ps);
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "P25 calls");

    if (ps.nRecent == 0) {
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  mdMuted, "None yet");
        return;
    }

    if (ui_state->menu_selected >= ps.nRecent)
        ui_state->menu_selected = (uint8_t)(ps.nRecent - 1u);

    if (ui_state->p25_recent_detail) {
        const struct p25StatusCall *r = &ps.recent[ui_state->menu_selected];
        char dst[24], src[24], dur[16], freq[16];
        _ui_p25CallDst(dst, sizeof(dst), &r->call);
        if (r->call.ids && r->call.src != 0)
            _ui_p25Src(src, sizeof(src), r->call.src);
        else
            snprintf(src, sizeof(src), "unknown");
        _ui_mdDuration(dur, sizeof(dur),
                       (r->last > r->start) ? (r->last - r->start) : 0);
        point_t p = { layout.horizontal_pad, (uint16_t)(layout.top_h + 12) };
        gfx_print(p, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, mdGroup, "%s%s", dst,
                  p25Status_isLockedOut(r->call.tgid) ? " [L/O]" : "");
        p.y += 12;
        gfx_print(p, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, color_white, "Src: %s",
                  src);
        p.y += 11;
        if (r->call.nacKnown)
            gfx_print(p, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdPlace,
                      "NAC %03X  Dur %s",
                      (unsigned)(r->call.nac & 0x0FFFu), dur);
        else
            gfx_print(p, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdPlace, "Dur %s",
                      dur);
        p.y += 11;
        if (r->call.encrypted)
            gfx_print(p, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdWarn,
                      "ENC %s k%04X", p25Status_algName(r->call.algId),
                      (unsigned)r->call.keyId);
        else
            gfx_print(p, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdVoice, "Clear");
        p.y += 11;
        if (r->vcHz != 0) {
            _ui_mdFreq(freq, sizeof(freq), r->vcHz);
            gfx_print(p, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdMuted, "VC %s",
                      freq);
            p.y += 11;
        }
        const char *miss = _ui_p25MissName(r->missReason);
        if (miss != NULL) {
            gfx_print(p, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdWarn, "Miss: %s",
                      miss);
        }
        point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 3) };
        gfx_print(hint, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, yellow_fab413,
                  "#:Hold  *:L/O  ESC:Back");
        return;
    }

    uint16_t h = gfx_getFontHeight(FONT_SIZE_8PT);
    uint16_t hs = gfx_getFontHeight(FONT_SIZE_6PT);
    uint16_t row = h + hs + 6;
    uint16_t rows = (CONFIG_SCREEN_HEIGHT - layout.top_h - 14) / row;
    if (rows == 0)
        rows = 1;
    uint16_t first = _ui_listFirst(ui_state->menu_selected, rows, ps.nRecent);
    point_t pos = { layout.horizontal_pad, (uint16_t)(layout.top_h + h + 4) };

    for (uint8_t i = (uint8_t)first; i < ps.nRecent; i++) {
        if (pos.y + hs + 10 > CONFIG_SCREEN_HEIGHT)
            break;
        const struct p25StatusCall *r = &ps.recent[i];
        bool sel = (i == ui_state->menu_selected);
        bool lo = (r->call.tgid != 0) && p25Status_isLockedOut(r->call.tgid);
        char dst[28], age[16], line[44];

        if (sel) {
            point_t bar = { 0, (uint16_t)(pos.y - h + 2) };
            gfx_drawRect(bar, CONFIG_SCREEN_WIDTH, row - 1, color_white, true);
        }

        _ui_p25CallDst(dst, sizeof(dst), &r->call);
        if (lo) {
            size_t dn = strlen(dst);
            snprintf(dst + dn, sizeof(dst) - dn, " L/O");
        }
        _ui_mdAge(age, sizeof(age), now - r->last);
        color_t col = sel               ? color_black
                    : r->call.emergency ? mdTx
                    : lo                ? mdTx
                    : r->call.encrypted ? mdWarn
                                        : mdGroup;
        gfx_print(pos, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, col, "%s", dst);
        gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT,
                  sel ? color_black : mdMuted, "%s", age);

        point_t sub = { pos.x, (uint16_t)(pos.y + hs + 3) };
        if (r->call.ids && r->call.src != 0) {
            char src[24];
            _ui_p25Src(src, sizeof(src), r->call.src);
            if (r->call.encrypted) {
                const char *alg = p25Status_algName(r->call.algId);
                snprintf(line, sizeof(line), "from %s ENC %s", src, alg);
            } else if (r->call.nacKnown) {
                snprintf(line, sizeof(line), "from %s NAC %03X", src,
                         (unsigned)(r->call.nac & 0x0FFFu));
            } else {
                snprintf(line, sizeof(line), "from %s", src);
            }
        } else if (r->call.encrypted) {
            snprintf(line, sizeof(line), "ENC %s",
                     p25Status_algName(r->call.algId));
        } else if (r->call.nacKnown) {
            snprintf(line, sizeof(line), "NAC %03X",
                     (unsigned)(r->call.nac & 0x0FFFu));
        } else {
            snprintf(line, sizeof(line), "P25");
        }
        gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                  sel ? color_black : mdMuted, "%s", line);
        pos.y += row;
    }
    point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 2) };
    gfx_print(hint, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted,
              "OK:Info  #:Hold  *:L/O");
}

#endif /* CONFIG_P25 */

#ifdef CONFIG_YSF

/** Check whether a YSF callsign field holds a real callsign (not empty/stars) */
static bool _ui_ysfHasCall(const char *s)
{
    if (s == NULL || s[0] == '\0')
        return false;
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] != '*' && s[i] != ' ')
            return true;
    }
    return false;
}

/** YSF Data Type tag for the main screen */
static const char *_ui_ysfDtName(uint8_t dt)
{
    switch (dt) {
        case YSF_DT_VD1:
            return "DN1";
        case YSF_DT_DATA_FR:
            return "DATA";
        case YSF_DT_VD2:
            return "DN";
        case YSF_DT_VOICE_FR:
            return "VW";
        default:
            return "YSF";
    }
}

/** Compact YSF Data Type tag for the recent calls list */
static const char *_ui_ysfDtShort(uint8_t dt)
{
    switch (dt) {
        case YSF_DT_VD1:
            return "DN1";
        case YSF_DT_DATA_FR:
            return "DA";
        case YSF_DT_VD2:
            return "DN";
        case YSF_DT_VOICE_FR:
            return "VW";
        default:
            return "YSF";
    }
}

/** YSF meter: SIG (S-level) and DEC (symbol error quality), traffic light */
static void _ui_drawYsfMeter(const struct ysfStatus *ys)
{
    unsigned slevel = rssiToSlevel(last_state.rssi);
    unsigned quality = 0;

    if (ys->locked && ys->symbolError < 40u)
        quality = (ys->symbolError <= 12u)
                      ? 255u
                      : (40u - ys->symbolError) * 255u / 28u;
    _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                quality, 255, _ui_mdTraffic(quality, 170, 90));
}

/**
 * Yaesu System Fusion (YSF) main screen (160x128 RGB565).
 * During a call: source callsign large, destination or repeater path,
 * voice/data mode tag + DG-ID, and Voice/Data duration or Ended badge.
 * When idle: last heard callsign / DG-ID filter, frequency or channel name
 * large, listening/locked status, and SIG + DEC meters.
 */
#ifdef CONFIG_YSF_TX
static void _ui_drawYsfTx(bool memory, long long since)
{
    const channel_t *ch = &last_state.channel;
    char freq[16];
    point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
    point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 3;
    l2.y += 1;
    l3.y -= 1;
    l4.y -= 3;
#endif

    char call[11];
    ysfTx_callsign(last_state.settings.callsign, call);
    call[10] = '\0';
    for (int i = 9; i >= 0 && call[i] == ' '; i--)
        call[i] = '\0';

    char rid[6];
    ysfTx_radioId(last_state.settings.ysfRadioId, rid);
    rid[5] = '\0';

    point_t sym = l1;
    sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
              - gfx_getFontHeight(layout.line1_font))
           / 2;
    gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, mdTx,
                   SYMBOL_CALL_MADE);
    _ui_mdBigLine(l1, FONT_SIZE_12PT, gfx_getFontHeight(layout.line1_font) + 2,
                  NULL, mdTx, call, mdTx);

    gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white,
              "ID %s  DG %02u", rid,
              (unsigned)ysfTx_dgId(last_state.settings.ysfTxDgId));

    _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
    gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s",
              memory ? ch->name : freq);

    char d[24];
    _ui_mdDuration(d, sizeof(d), getTick() - since);
    gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTx,
              "YSF DN TX %s", d);

    _ui_mdMeter("PWR", ch->power / 100, 50, mdTx, 0, "MIC", _ui_micBar(), 255,
                mdTx);
}
#endif

void _ui_drawYsfMain(ui_state_t *ui_state, bool memory)
{
#ifdef CONFIG_YSF_SECTION
    static struct ysfStatus ys __attribute__((section(CONFIG_YSF_SECTION)));
#else
    static struct ysfStatus ys;
#endif
    long long now = getTick();
    char text[40], freq[16];

#ifdef CONFIG_YSF_TX
    static bool wasTx;
    static long long txSince;
    bool tx = (rtx_getCurrentStatus().opStatus == TX);
    if (tx && !wasTx)
        txSince = now;
    wasTx = tx;
    if (tx) {
        (void)ui_state;
        _ui_drawYsfTx(memory, txSince);
        return;
    }
#endif

    ysf_getStatus(&ys);

    const struct ysfStatusCall *sc = ysf_shownCall(&ys, now);
    if (sc != NULL) {
        const struct ysfCallInfo *c = &sc->call;
        point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
        point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
        l1.y += 3;
        l2.y += 1;
        l3.y -= 1;
        l4.y -= 3;
#endif
        const char *srcStr = _ui_ysfHasCall(c->src) ? c->src : "YSF";
        point_t sym = l1;
        sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
                  - gfx_getFontHeight(layout.line1_font))
               / 2;
        gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, mdGroup,
                       SYMBOL_CALL_MADE);
        _ui_mdBigLine(l1, FONT_SIZE_12PT,
                      gfx_getFontHeight(layout.line1_font) + 2, NULL, mdGroup,
                      srcStr, mdGroup);

        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       color_white, SYMBOL_CALL_RECEIVED);
        if (_ui_ysfHasCall(c->dst) && strcmp(c->dst, "ALL") != 0)
            snprintf(text, sizeof(text), "-> %s", c->dst);
        else if (_ui_ysfHasCall(c->down))
            snprintf(text, sizeof(text), "via %s", c->down);
        else if (_ui_ysfHasCall(c->up))
            snprintf(text, sizeof(text), "via %s", c->up);
        else
            snprintf(text, sizeof(text), "-> ALL");
        gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white,
                  "%s", text);

        if (c->radioId[0] != '\0')
            snprintf(text, sizeof(text), "%s DG%02u ID %s",
                     _ui_ysfDtName(c->dt), (unsigned)c->dgId, c->radioId);
        else
            snprintf(text, sizeof(text), "%s  DG-ID %02u",
                     _ui_ysfDtName(c->dt), (unsigned)c->dgId);
        _ui_mdFit(text, layout.line3_font,
                  CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad);
        gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s",
                  text);

        if (sc->active) {
            char d[24];
            bool isData = (c->dt == YSF_DT_DATA_FR);
            _ui_mdDuration(d, sizeof(d), now - sc->start);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER,
                      isData ? mdGroup : mdTalk, "%s %s",
                      isData ? "Data" : "Voice", d);
        } else {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdMuted,
                      "Ended");
        }
        _ui_drawYsfMeter(&ys);
        return;
    }

    /* Idle view */
    point_t big, small;
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif
    _ui_mdLines(&big, &small);

    struct mdPiece p[4];
    size_t n = 0;
    snprintf(p[n].text, sizeof(p[n].text), "YSF");
    p[n++].color = mdMuted;
    if (ys.nRecent > 0) {
        char age[16];
        const char *lastSrc = _ui_ysfHasCall(ys.recent[0].call.src)
                                  ? ys.recent[0].call.src
                                  : "YSF";
        snprintf(p[n].text, sizeof(p[n].text), "%s", lastSrc);
        p[n++].color = mdGroup;
        _ui_mdAge(age, sizeof(age), now - ys.recent[0].last);
        snprintf(p[n].text, sizeof(p[n].text), "%s ago", age);
        p[n++].color = mdMuted;
    } else if (ys.locked) {
        snprintf(p[n].text, sizeof(p[n].text), "locked");
        p[n++].color = mdPlace;
    }
    if (n < 4) {
        uint8_t rxDg = (last_state.channel.ysf.rxDgId != 0)
                           ? last_state.channel.ysf.rxDgId
                           : last_state.settings.ysfDgId;
        uint8_t txDg = (last_state.channel.ysf.txDgId != 0)
                           ? (uint8_t)(last_state.channel.ysf.txDgId - 1u)
                           : last_state.settings.ysfTxDgId;
        snprintf(p[n].text, sizeof(p[n].text), "DG %02u/%02u",
                 (unsigned)(rxDg % 100u), (unsigned)(txDg % 100u));
        p[n++].color = (rxDg != 0) ? mdPlace : mdMuted;
    }
    n = _ui_mdFitHeard(p, n);
    _ui_mdPieces(l1, FONT_SIZE_6PT, p, n);

    uint32_t hz = (ys.tunedHz != 0) ? ys.tunedHz
                                    : last_state.channel.rx_frequency;
    _ui_mdFreq(freq, sizeof(freq), hz);

    if (memory)
        _ui_mdDrawMemTitle(big, color_white, last_state.channel.name, freq);
    else
        _ui_mdBigFreq(big, hz, color_white);

    if (_ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        _ui_mdSmallLine(small, yellow_fab413, text);
    } else {
        color_t sCol = mdMuted;
#ifdef CONFIG_YSF_TX
        if (last_state.channel.rx_only) {
            snprintf(text, sizeof(text), memory ? "Ch%u RX only" : "RX only",
                     last_state.channel_number);
        } else if (!callsign_isSet(last_state.settings.callsign)) {
            snprintf(text, sizeof(text), "Set callsign");
            sCol = mdWarn;
        } else {
            char pwr[10];
            _ui_mdPowerStr(pwr, sizeof(pwr), &last_state.channel);
            if (memory)
                snprintf(text, sizeof(text), "Ch%u %s %s",
                         last_state.channel_number, last_state.settings.callsign,
                         pwr);
            else
                snprintf(text, sizeof(text), "%s %s",
                         last_state.settings.callsign, pwr);
        }
#else
        if (memory)
            snprintf(text, sizeof(text), "Ch %u  %s", last_state.channel_number,
                     freq);
        else
            snprintf(text, sizeof(text), "RX only");
#endif
        _ui_mdSmallLine(small, sCol, text);
    }

    _ui_drawYsfMeter(&ys);
}

/**
 * Recent YSF calls, newest first: Enter sets RX+TX DG-ID.
 */
void _ui_drawYsfRecent(ui_state_t *ui_state)
{
#ifdef CONFIG_YSF_SECTION
    static struct ysfStatus ys __attribute__((section(CONFIG_YSF_SECTION)));
#else
    static struct ysfStatus ys;
#endif
    long long now = getTick();

    ysf_getStatus(&ys);
    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "YSF calls");

    if (ys.nRecent == 0) {
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  mdMuted, "None yet");
        return;
    }

    if (ui_state->menu_selected >= ys.nRecent)
        ui_state->menu_selected = (uint8_t)(ys.nRecent - 1u);

    uint16_t h = gfx_getFontHeight(FONT_SIZE_8PT);
    uint16_t hs = gfx_getFontHeight(FONT_SIZE_6PT);
    uint16_t row = h + hs + 6;
    uint16_t rows = (CONFIG_SCREEN_HEIGHT - layout.top_h - 14) / row;
    if (rows == 0)
        rows = 1;
    uint16_t first = _ui_listFirst(ui_state->menu_selected, rows, ys.nRecent);
    point_t pos = { layout.horizontal_pad, (uint16_t)(layout.top_h + h + 4) };

    for (uint8_t i = (uint8_t)first; i < ys.nRecent; i++) {
        if (pos.y + hs + 10 > CONFIG_SCREEN_HEIGHT)
            break;
        const struct ysfStatusCall *r = &ys.recent[i];
        bool sel = (i == ui_state->menu_selected);
        char age[16], line[40];
        const char *src = _ui_ysfHasCall(r->call.src) ? r->call.src : "YSF";

        if (sel) {
            point_t bar = { 0, (uint16_t)(pos.y - h + 2) };
            gfx_drawRect(bar, CONFIG_SCREEN_WIDTH, row - 1, color_white, true);
        }

        _ui_mdAge(age, sizeof(age), now - r->last);
        gfx_print(pos, FONT_SIZE_8PT, TEXT_ALIGN_LEFT,
                  sel ? color_black : mdGroup, "%s", src);
        gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT,
                  sel ? color_black : mdMuted, "%s", age);

        point_t sub = { pos.x, (uint16_t)(pos.y + hs + 3) };
        if (r->call.radioId[0] != '\0')
            snprintf(line, sizeof(line), "%s DG%02u ID %s",
                     _ui_ysfDtShort(r->call.dt), (unsigned)r->call.dgId,
                     r->call.radioId);
        else
            snprintf(line, sizeof(line), "%s  DG-ID %02u",
                     _ui_ysfDtShort(r->call.dt), (unsigned)r->call.dgId);
        gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                  sel ? color_black : mdMuted, "%s", line);
        pos.y += row;
    }
    point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 2) };
    gfx_print(hint, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted,
              "OK:Set DG-ID   ESC:Back");
}

#endif /* CONFIG_YSF */

#ifdef CONFIG_DSTAR

/** Check whether a D-STAR callsign field holds non-space text */
static bool _ui_dstarHasCall(const char *s)
{
    if (s == NULL || s[0] == '\0')
        return false;
    for (size_t i = 0; s[i] != '\0'; i++) {
        if (s[i] != ' ')
            return true;
    }
    return false;
}

/** D-STAR meter: SIG (S-level) and DEC (symbol error quality), traffic light */
static void _ui_drawDstarMeter(const struct dstarStatus *ds)
{
    unsigned slevel = rssiToSlevel(last_state.rssi);
    unsigned quality = 0;

    if (ds->lock && ds->symErr < 40u)
        quality = (ds->symErr <= 12u) ? 255u
                                      : (40u - ds->symErr) * 255u / 28u;
    _ui_mdMeter("SIG", slevel, 11, _ui_mdTraffic(slevel, 7, 4), 0, "DEC",
                quality, 255, _ui_mdTraffic(quality, 170, 90));
}

#ifdef CONFIG_DSTAR_TX
static void _ui_drawDstarTx(bool memory, long long since)
{
    const channel_t *ch = &last_state.channel;
    char freq[16], my[9], ur[9], oneUr[9], rpt1[9], rpt2[9], line2[32], line3[32];
    point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
    point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 3;
    l2.y += 1;
    l3.y -= 1;
    l4.y -= 3;
#endif

    dstarTx_callsign8(last_state.settings.callsign, "N0CALL  ", my);
    my[8] = '\0';
    for (int i = 7; i >= 0 && my[i] == ' '; i--)
        my[i] = '\0';

    if (dstarStatus_getOneShotUr(oneUr))
        dstarTx_callsign8(oneUr, "CQCQCQ  ", ur);
    else
        dstarTx_callsign8(last_state.settings.dstarTxUr, "CQCQCQ  ", ur);
    ur[8] = '\0';
    for (int i = 7; i >= 0 && ur[i] == ' '; i--)
        ur[i] = '\0';

    dstarTx_callsign8(last_state.settings.dstarTxRpt1, "        ", rpt1);
    rpt1[8] = '\0';
    for (int i = 7; i >= 0 && rpt1[i] == ' '; i--)
        rpt1[i] = '\0';

    dstarTx_callsign8(last_state.settings.dstarTxRpt2, "        ", rpt2);
    rpt2[8] = '\0';
    for (int i = 7; i >= 0 && rpt2[i] == ' '; i--)
        rpt2[i] = '\0';

    point_t sym = l1;
    sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
              - gfx_getFontHeight(layout.line1_font))
           / 2;
    gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, mdTx,
                   SYMBOL_CALL_MADE);
    _ui_mdBigLine(l1, FONT_SIZE_12PT, gfx_getFontHeight(layout.line1_font) + 2,
                  NULL, mdTx, my, mdTx);

    snprintf(line2, sizeof(line2), "-> %s", ur[0] ? ur : "CQCQCQ");
    _ui_mdFit(line2, layout.line2_font,
              CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad);
    gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white, "%s",
              line2);

    if (rpt1[0] != '\0' && rpt2[0] != '\0') {
        snprintf(line3, sizeof(line3), "%s>%s", rpt1, rpt2);
        _ui_mdFit(line3, FONT_SIZE_6PT,
                  CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad);
        gfx_print(l3, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdPlace, "%s", line3);
    } else if (rpt1[0] != '\0') {
        gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s",
                  rpt1);
    } else {
        _ui_mdFreq(freq, sizeof(freq), ch->tx_frequency);
        gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s",
                  memory ? ch->name : freq);
    }

    char d[24];
    _ui_mdDuration(d, sizeof(d), getTick() - since);
    gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTx,
              "D-STAR TX %s", d);

    _ui_mdMeter("PWR", ch->power / 100, 50, mdTx, 0, "MIC", _ui_micBar(), 255,
                mdTx);
}
#endif

/**
 * D-STAR DV main screen (160x128 RGB565).
 * Uses static snapshot storage to keep UI thread stack usage tiny.
 */
void _ui_drawDstarMain(ui_state_t *ui_state, bool memory)
{
    static struct dstarStatus ds;
    long long now = getTick();
    char text[40], freq[16];

#ifdef CONFIG_DSTAR_TX
    static bool wasTx;
    static long long txSince;
    bool tx = (rtx_getCurrentStatus().opStatus == TX);
    if (tx && !wasTx)
        txSince = now;
    wasTx = tx;
    if (tx) {
        (void)ui_state;
        _ui_drawDstarTx(memory, txSince);
        return;
    }
#endif

    dstarStatus_get(&ds);

    const struct dstarStatusCall *sc = dstarStatus_shownCall(&ds, now);
    if (sc != NULL) {
        const struct dstarCallInfo *c = &sc->call;
        point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
        point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
        l1.y += 3;
        l2.y += 1;
        l3.y -= 1;
        l4.y -= 3;
#endif
        char myLine[16];
        if (_ui_dstarHasCall(c->my) && _ui_dstarHasCall(c->my2))
            snprintf(myLine, sizeof(myLine), "%s/%s", c->my, c->my2);
        else if (_ui_dstarHasCall(c->my))
            snprintf(myLine, sizeof(myLine), "%s", c->my);
        else
            snprintf(myLine, sizeof(myLine), "D-STAR");

        point_t sym = l1;
        sym.y -= (gfx_getFontHeight(FONT_SIZE_12PT)
                  - gfx_getFontHeight(layout.line1_font))
               / 2;
        gfx_drawSymbol(sym, layout.line1_symbol_size, TEXT_ALIGN_LEFT, mdGroup,
                       SYMBOL_CALL_MADE);
        _ui_mdBigLine(l1, FONT_SIZE_12PT,
                      gfx_getFontHeight(layout.line1_font) + 2, NULL, mdGroup,
                      myLine, mdGroup);

        gfx_drawSymbol(l2, layout.line2_symbol_size, TEXT_ALIGN_LEFT,
                       color_white, SYMBOL_CALL_RECEIVED);
        if (_ui_dstarHasCall(c->ur))
            snprintf(text, sizeof(text), "-> %s", c->ur);
        else
            snprintf(text, sizeof(text), "-> CQCQCQ");
        gfx_print(l2, layout.line2_font, TEXT_ALIGN_CENTER, color_white, "%s",
                  text);

        bool hasText = (c->text[0] != '\0');
        bool hasRpt = _ui_dstarHasCall(c->rpt1) || _ui_dstarHasCall(c->rpt2);
        bool showText = hasText && (!hasRpt || (((now / 2000) & 1) == 0));
        if (showText) {
            snprintf(text, sizeof(text), "%s", c->text);
            _ui_mdFit(text, FONT_SIZE_6PT,
                      CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad);
            gfx_print(l3, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdPlace, "%s",
                      text);
        } else if (_ui_dstarHasCall(c->rpt1) && _ui_dstarHasCall(c->rpt2)) {
            snprintf(text, sizeof(text), "%s / %s", c->rpt1, c->rpt2);
            _ui_mdFit(text, FONT_SIZE_6PT,
                      CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad);
            gfx_print(l3, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, mdPlace, "%s",
                      text);
        } else if (_ui_dstarHasCall(c->rpt1)) {
            snprintf(text, sizeof(text), "via %s", c->rpt1);
            gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s",
                      text);
        } else {
            uint32_t hz = (ds.tunedHz != 0) ? ds.tunedHz
                                            : last_state.channel.rx_frequency;
            _ui_mdFreq(freq, sizeof(freq), hz);
            gfx_print(l3, layout.line3_font, TEXT_ALIGN_CENTER, mdPlace, "%s",
                      freq);
        }

        if (sc->active) {
            char d[24];
            _ui_mdDuration(d, sizeof(d), now - sc->start);
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdTalk,
                      "Voice %s", d);
        } else {
            gfx_print(l4, layout.line4_font, TEXT_ALIGN_CENTER, mdMuted,
                      "Ended");
        }
        _ui_drawDstarMeter(&ds);
        return;
    }

    /* Idle view */
    point_t big, small;
    point_t l1 = layout.line1_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 2;
#endif
    _ui_mdLines(&big, &small);

    struct mdPiece p[4];
    size_t n = 0;
    snprintf(p[n].text, sizeof(p[n].text), "D-STAR");
    p[n++].color = mdMuted;
    char oneUr[9] = "";
    bool hasCmd = dstarStatus_getOneShotUr(oneUr);
    if (hasCmd) {
        snprintf(p[n].text, sizeof(p[n].text), "CMD");
        p[n++].color = mdWarn;
    }
    if (ds.nRecent > 0 && n < 3) {
        char age[16];
        const char *lastMy = _ui_dstarHasCall(ds.recent[0].call.my)
                                 ? ds.recent[0].call.my
                                 : "D-STAR";
        snprintf(p[n].text, sizeof(p[n].text), "%s", lastMy);
        p[n++].color = mdGroup;
        if (n < 4) {
            _ui_mdAge(age, sizeof(age), now - ds.recent[0].last);
            snprintf(p[n].text, sizeof(p[n].text), "%s ago", age);
            p[n++].color = mdMuted;
        }
    } else if (_ui_dstarHasCall(last_state.settings.dstarTxRpt1) && n < 4) {
        snprintf(p[n].text, sizeof(p[n].text), "%s",
                 last_state.settings.dstarTxRpt1);
        p[n++].color = mdPlace;
    } else if (ds.lock && n < 4) {
        snprintf(p[n].text, sizeof(p[n].text), "locked");
        p[n++].color = mdPlace;
    }
    n = _ui_mdFitHeard(p, n);
    _ui_mdPieces(l1, FONT_SIZE_6PT, p, n);

    uint32_t hz = (ds.tunedHz != 0) ? ds.tunedHz
                                    : last_state.channel.rx_frequency;
    _ui_mdFreq(freq, sizeof(freq), hz);

    if (memory)
        _ui_mdDrawMemTitle(big, color_white, last_state.channel.name, freq);
    else
        _ui_mdBigFreq(big, hz, color_white);

    if (_ui_mdScanText(ui_state, memory, text, sizeof(text))) {
        _ui_mdSmallLine(small, yellow_fab413, text);
    } else {
        color_t sCol = mdMuted;
#ifdef CONFIG_DSTAR_TX
        if (last_state.channel.rx_only) {
            snprintf(text, sizeof(text), memory ? "Ch%u RX only" : "RX only",
                     last_state.channel_number);
        } else if (!callsign_isSet(last_state.settings.callsign)) {
            snprintf(text, sizeof(text), "Set callsign");
            sCol = mdWarn;
        } else if (hasCmd) {
            const char *disp = oneUr;
            while (*disp == ' ')
                disp++;
            snprintf(text, sizeof(text), "Next TX: %s", disp);
            sCol = mdWarn;
        } else {
            char pwr[10];
            _ui_mdPowerStr(pwr, sizeof(pwr), &last_state.channel);
            const char *ur = last_state.settings.dstarTxUr[0]
                                 ? last_state.settings.dstarTxUr : "CQCQCQ";
            snprintf(text, sizeof(text), "%s %s", ur, pwr);
        }
#else
        if (memory)
            snprintf(text, sizeof(text), "Ch %u  %s", last_state.channel_number,
                     freq);
        else
            snprintf(text, sizeof(text), "RX only");
#endif
        _ui_mdSmallLine(small, sCol, text);
    }

    _ui_drawDstarMeter(&ds);
}

/**
 * Recent D-STAR calls, newest first: Enter sets one-shot reply UR.
 */
void _ui_drawDstarRecent(ui_state_t *ui_state)
{
    static struct dstarStatusCall r;
    uint8_t count = dstarStatus_recentCount();
    long long now = getTick();

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "D-STAR calls");

    if (count == 0) {
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  mdMuted, "None yet");
        return;
    }

    if (ui_state->menu_selected >= count)
        ui_state->menu_selected = (uint8_t)(count - 1u);

    uint16_t h = gfx_getFontHeight(FONT_SIZE_8PT);
    uint16_t hs = gfx_getFontHeight(FONT_SIZE_6PT);
    uint16_t row = h + hs + 6;
    uint16_t rows = (CONFIG_SCREEN_HEIGHT - layout.top_h - 14) / row;
    if (rows == 0)
        rows = 1;
    uint16_t first = _ui_listFirst(ui_state->menu_selected, rows, count);
    point_t pos = { layout.horizontal_pad, (uint16_t)(layout.top_h + h + 4) };

    for (uint8_t i = (uint8_t)first; i < count; i++) {
        if (pos.y + hs + 10 > CONFIG_SCREEN_HEIGHT)
            break;
        if (!dstarStatus_recent(i, &r))
            break;
        bool sel = (i == ui_state->menu_selected);
        char age[16], head[16], line[40];

        if (sel) {
            point_t bar = { 0, (uint16_t)(pos.y - h + 2) };
            gfx_drawRect(bar, CONFIG_SCREEN_WIDTH, row - 1, color_white, true);
        }

        if (_ui_dstarHasCall(r.call.my) && _ui_dstarHasCall(r.call.my2))
            snprintf(head, sizeof(head), "%s/%s", r.call.my, r.call.my2);
        else if (_ui_dstarHasCall(r.call.my))
            snprintf(head, sizeof(head), "%s", r.call.my);
        else
            snprintf(head, sizeof(head), "D-STAR");

        _ui_mdAge(age, sizeof(age), now - r.last);
        gfx_print(pos, FONT_SIZE_8PT, TEXT_ALIGN_LEFT,
                  sel ? color_black : mdGroup, "%s", head);
        gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_RIGHT,
                  sel ? color_black : mdMuted, "%s", age);

        point_t sub = { pos.x, (uint16_t)(pos.y + hs + 3) };
        if (r.call.text[0] != '\0')
            snprintf(line, sizeof(line), "%s", r.call.text);
        else if (_ui_dstarHasCall(r.call.ur))
            snprintf(line, sizeof(line), "-> %s", r.call.ur);
        else
            snprintf(line, sizeof(line), "-> CQCQCQ");
        _ui_mdFit(line, FONT_SIZE_6PT,
                  CONFIG_SCREEN_WIDTH - 2 * layout.horizontal_pad);
        gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                  sel ? color_black : mdMuted, "%s", line);
        pos.y += row;
    }
    point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 2) };
    gfx_print(hint, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted,
              "OK:Reply   ESC:Back");
}

#endif /* CONFIG_DSTAR */

#ifdef CONFIG_POCSAG
void _ui_drawPocsagMain(ui_state_t *ui_state, bool memory)
{
    static const char *const baudNames[4] = { "AUTO", "512", "1200", "2400" };
    static pocsagStatus_t ps;
    static pocsagMsg_t msg;
    char line[56], freq[16];

    pocsag_getStatus(&ps);

    point_t l1 = layout.line1_pos, l2 = layout.line2_pos;
    point_t l3 = layout.line3_pos, l4 = layout.line4_pos;
#if CONFIG_SCREEN_HEIGHT > 127
    l1.y += 3;
    l2.y += 1;
    l3.y -= 1;
    l4.y -= 3;
#endif

    const char *bMode = (ps.baudMode < 4) ? baudNames[ps.baudMode] : "AUTO";
    size_t cnt = pocsag_getCount();
    if (ps.synced) {
        snprintf(line, sizeof(line), "POCSAG %u%s  [%u]",
                 (unsigned)ps.activeBaud, ps.inverted ? " INV" : "",
                 (unsigned)cnt);
        gfx_print(l1, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, _ui_mdInk(mdGood), "%s", line);
    } else {
        snprintf(line, sizeof(line), "POCSAG [%s]  [%u]",
                 bMode, (unsigned)cnt);
        gfx_print(l1, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, _ui_mdInk(mdGroup), "%s", line);
    }

    if (pocsag_getMessage(0, &msg)) {
        char funcCh = (char)('A' + (msg.func & 3U));
        snprintf(line, sizeof(line), "RIC %lu (%c) %ub",
                 (unsigned long)msg.ric, funcCh, (unsigned)msg.baud);
        gfx_print(l2, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, _ui_mdInk(mdTalk), "%s", line);

        /* Print up to 2 lines of the latest message permanently */
        size_t len = strlen(msg.text);
        char row1[26], row2[26];
        snprintf(row1, sizeof(row1), "%.25s", msg.text);
        gfx_print(l3, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, color_white, "%s", row1);
        if (len > 25) {
            snprintf(row2, sizeof(row2), "%.25s", msg.text + 25);
            gfx_print(l4, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                      _ui_mdInk(color_white), "%s", row2);
        } else {
            gfx_print(l4, FONT_SIZE_5PT, TEXT_ALIGN_CENTER,
                      _ui_mdInk(mdMuted), "0:Liste (%u)  *:Baud  #:Eff",
                      (unsigned)cnt);
        }
    } else {
        _ui_mdFreq(freq, sizeof(freq), state.channel.rx_frequency);
        if (memory && state.channel.name[0] != '\0')
            gfx_print(l2, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
                      _ui_mdInk(color_white), "%s", state.channel.name);
        else
            gfx_print(l2, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
                      _ui_mdInk(color_white), "%s MHz", freq);
        gfx_print(l3, FONT_SIZE_6PT, TEXT_ALIGN_CENTER, _ui_mdInk(mdMuted),
                  ps.synced ? "Sync OK - Waiting..." : "Listening 512/1200/2400");
        gfx_print(l4, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, _ui_mdInk(mdMuted),
                  "*:Baud  #:Clear");
    }

    _ui_drawMainBottom(ui_state);
}

bool pocsagDetailOpen = false;

void _ui_drawPocsagList(ui_state_t *ui_state)
{
    static pocsagMsg_t m;
    size_t count = pocsag_getCount();
    long long now = getTick();

    gfx_clearScreen();
    if (count == 0) {
        pocsagDetailOpen = false;
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  color_white, "Messages POCSAG");
        gfx_print(layout.line3_pos, layout.line3_font, TEXT_ALIGN_CENTER,
                  mdMuted, "Aucun message");
        point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 2) };
        gfx_print(hint, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted, "ESC:Retour");
        return;
    }

    if (ui_state->menu_selected >= count)
        ui_state->menu_selected = (uint8_t)(count - 1U);

    if (pocsagDetailOpen && pocsag_getMessage(ui_state->menu_selected, &m)) {
        char head[32], age[16], row[28];
        char funcCh = (char)('A' + (m.func & 3U));
        _ui_mdAge(age, sizeof(age), now - m.timestamp);
        snprintf(head, sizeof(head), "RIC %lu (%c) %s",
                 (unsigned long)m.ric, funcCh, age);
        gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER,
                  mdTalk, "%s", head);

        uint16_t hs = gfx_getFontHeight(FONT_SIZE_6PT);
        point_t p = { layout.horizontal_pad, (uint16_t)(layout.top_h + hs + 6) };
        size_t len = strlen(m.text);
        for (size_t off = 0; off < len && p.y + 12 < CONFIG_SCREEN_HEIGHT; off += 24) {
            snprintf(row, sizeof(row), "%.24s", m.text + off);
            gfx_print(p, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, color_white, "%s", row);
            p.y += hs + 4;
        }

        point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 2) };
        gfx_print(hint, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted,
                  "ESC:Liste   #:Effacer");
        return;
    }

    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "POCSAG (%u)", (unsigned)count);

    uint16_t h = gfx_getFontHeight(FONT_SIZE_8PT);
    uint16_t hs = gfx_getFontHeight(FONT_SIZE_6PT);
    uint16_t row = h + hs + 6;
    uint16_t rows = (CONFIG_SCREEN_HEIGHT - layout.top_h - 14) / row;
    if (rows == 0)
        rows = 1;
    uint16_t first = _ui_listFirst(ui_state->menu_selected, rows, (uint16_t)count);
    point_t pos = { layout.horizontal_pad, (uint16_t)(layout.top_h + h + 4) };

    for (size_t i = first; i < count; i++) {
        if (pos.y + hs + 10 > CONFIG_SCREEN_HEIGHT)
            break;
        if (!pocsag_getMessage(i, &m))
            break;
        bool sel = (i == ui_state->menu_selected);
        char age[16], head[32], line[36];
        char funcCh = (char)('A' + (m.func & 3U));

        if (sel) {
            point_t bar = { 0, (uint16_t)(pos.y - h + 2) };
            gfx_drawRect(bar, CONFIG_SCREEN_WIDTH, row - 1, color_white, true);
        }
        _ui_mdAge(age, sizeof(age), now - m.timestamp);
        snprintf(head, sizeof(head), "%lu (%c) %s",
                 (unsigned long)m.ric, funcCh, age);
        gfx_print(pos, FONT_SIZE_8PT, TEXT_ALIGN_LEFT,
                  sel ? color_black : mdTalk, "%s", head);

        point_t sub = { layout.horizontal_pad, (uint16_t)(pos.y + hs + 2) };
        snprintf(line, sizeof(line), "%.24s", m.text);
        gfx_print(sub, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                  sel ? color_black : color_white, "%s", line);
        pos.y += row;
    }

    point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 2) };
    gfx_print(hint, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted,
              "OK:Lire  #:Eff  ESC:Ret");
}
#endif /* CONFIG_POCSAG */

#ifdef CONFIG_TETRAPOL
void _ui_drawTetrapolMain(ui_state_t *ui_state, bool memory)
{
    tetrapolStatus_t tps;
    tetrapol_getStatus(&tps);

    point_t l1 = { 0, (uint16_t)(layout.top_h + 15) };
    point_t l2 = { 0, (uint16_t)(layout.top_h + 33) };
    point_t l3 = { 0, (uint16_t)(layout.top_h + 50) };
    point_t l4 = { 0, (uint16_t)(layout.top_h + 64) };
    char line[48], freq[16];

    /* Line 1: Relay / Follow status + SCR */
    if (tps.following) {
        _ui_mdFreq(freq, sizeof(freq), tps.activeFreqHz);
        if (tps.activeGroup > 0u)
            snprintf(line, sizeof(line), "TCH GRP %u  %s",
                     (unsigned)tps.activeGroup, freq);
        else
            snprintf(line, sizeof(line), "TCH CH%u  %s",
                     (unsigned)tps.activeChannel, freq);
        gfx_print(l1, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  _ui_mdInk(mdTalk), "%s", line);
    } else if (tps.isCch) {
        if (tps.scr >= 0)
            snprintf(line, sizeof(line), "CCH BS%u-%u BN%u SCR%d",
                     (unsigned)tps.bsId, (unsigned)tps.rswId,
                     (unsigned)tps.bnId, (int)tps.scr);
        else
            snprintf(line, sizeof(line), "CCH BS%u-%u BN%u",
                     (unsigned)tps.bsId, (unsigned)tps.rswId,
                     (unsigned)tps.bnId);
        gfx_print(l1, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  _ui_mdInk(mdGroup), "%s", line);
    } else if (tps.synced) {
        if (tps.scr >= 0)
            snprintf(line, sizeof(line), "TETRAPOL SYNC  SCR %d", (int)tps.scr);
        else
            snprintf(line, sizeof(line), "TETRAPOL SYNC (SCR...)");
        gfx_print(l1, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  _ui_mdInk(mdPlace), "%s", line);
    } else {
        static const char *const pl[TETRAPOL_PLAN_COUNT] = { "INPT 10k", "12.5k", "400 12k" };
        uint16_t chNum = tetrapol_freqToChannel(state.channel.rx_frequency, tps.bandPlan);
        if (chNum > 0u)
            snprintf(line, sizeof(line), "TPL CH%u %s %s",
                     (unsigned)chNum,
                     pl[tps.bandPlan % TETRAPOL_PLAN_COUNT],
                     tps.followEn ? "SUIVI" : "FIXE");
        else
            snprintf(line, sizeof(line), "TETRAPOL %s  %s",
                     pl[tps.bandPlan % TETRAPOL_PLAN_COUNT],
                     tps.followEn ? "SUIVI" : "FIXE");
        gfx_print(l1, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  _ui_mdInk(mdGroup), "%s", line);
    }

    /* Line 2: Active voice / Encrypted alert / Channel or Frequency */
    if (tps.voiceActive && !tps.encrypted) {
        if (tps.activeGroup > 0u)
            snprintf(line, sizeof(line), "VOIX CLAIRE GRP %u",
                     (unsigned)tps.activeGroup);
        else
            snprintf(line, sizeof(line), "VOIX CLAIRE RP-CELP");
        gfx_print(l2, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
                  _ui_mdInk(mdVoice), "%s", line);
    } else if (tps.encrypted && tps.synced) {
        if (tps.activeGroup > 0u)
            snprintf(line, sizeof(line), "CHIFFRE GRP %u (MUET)",
                     (unsigned)tps.activeGroup);
        else
            snprintf(line, sizeof(line), "APPEL CHIFFRE (MUET)");
        gfx_print(l2, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  _ui_mdInk(mdWarn), "%s", line);
    } else {
        _ui_mdFreq(freq, sizeof(freq), state.channel.rx_frequency);
        if (memory && state.channel.name[0] != '\0')
            gfx_print(l2, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
                      _ui_mdInk(color_white), "%s", state.channel.name);
        else
            gfx_print(l2, FONT_SIZE_8PT, TEXT_ALIGN_CENTER,
                      _ui_mdInk(color_white), "%s MHz", freq);
    }

    /* Line 3: Caller identity ("qui parle": vehicle + dept) / Latest TSDU */
    if (tps.lastCaller[0] != '\0') {
        tetrapolRfsiInfo_t ri;
        if (tetrapol_decodeRfsi(tps.lastCaller, &ri)) {
            snprintf(line, sizeof(line), "%s (%s)", ri.vehicle, ri.dept);
        } else if (tps.activeGroup > 0u) {
            snprintf(line, sizeof(line), "ID:%s G%u",
                     tps.lastCaller, (unsigned)tps.activeGroup);
        } else {
            snprintf(line, sizeof(line), "ID:%s  (%lu)",
                     tps.lastCaller, (unsigned long)tps.goodFrames);
        }
        gfx_print(l3, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  _ui_mdInk(mdTalk), "%s", line);
    } else if (tps.lastInfo[0] != '\0') {
        snprintf(line, sizeof(line), "%.28s (%lu)",
                 tps.lastInfo, (unsigned long)tps.goodFrames);
        gfx_print(l3, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  _ui_mdInk(color_white), "%s", line);
    } else {
        snprintf(line, sizeof(line), "GMSK 8k  OK:%lu  V:%lu",
                 (unsigned long)tps.goodFrames,
                 (unsigned long)tps.voiceFrames);
        gfx_print(l3, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  _ui_mdInk(mdMuted), "%s", line);
    }

    /* Line 4: Shortcuts & counts */
    uint8_t totalList = (uint8_t)(tps.historyCount + tps.nNeighbours);
    if (tps.nNeighbours > 0u)
        snprintf(line, sizeof(line), "0:Infos(%u) V:%u *:Suiv",
                 (unsigned)totalList, (unsigned)tps.nNeighbours);
    else
        snprintf(line, sizeof(line), "0:Infos(%u) *:Suivi #:Skip",
                 (unsigned)totalList);
    gfx_print(l4, FONT_SIZE_5PT, TEXT_ALIGN_CENTER,
              _ui_mdInk(mdMuted), "%s", line);

    _ui_drawMainBottom(ui_state);
}

void _ui_drawTetrapolList(ui_state_t *ui_state)
{
    tetrapolStatus_t tps;
    tetrapol_getStatus(&tps);
    uint8_t total = (uint8_t)(tps.historyCount + tps.nNeighbours);

    gfx_clearScreen();
    gfx_print(layout.top_pos, layout.top_font, TEXT_ALIGN_CENTER, color_white,
              "INFOS (%u) V:%u",
              (unsigned)tps.historyCount, (unsigned)tps.nNeighbours);

    /* Large-font live summary (8pt vehicle/caller + 6pt dept, channel, cell) */
    uint16_t fh8 = gfx_getFontHeight(FONT_SIZE_8PT);
    uint16_t fh6 = gfx_getFontHeight(FONT_SIZE_6PT);
    uint16_t step6 = (uint16_t)(fh6 + 4);
    point_t dp = { layout.horizontal_pad, (uint16_t)(layout.top_h + fh8 + 2) };
    uint32_t homeFreq = tps.homeFreqHz ? tps.homeFreqHz
                                       : state.channel.rx_frequency;
    uint16_t homeCh = tetrapol_freqToChannel(homeFreq, tps.bandPlan);
    char hdr[48], fbuf[16];

    tetrapolRfsiInfo_t ri;
    bool hasRfsi = (tps.lastCaller[0] != '\0') &&
                   tetrapol_decodeRfsi(tps.lastCaller, &ri);

    /* Row 1 (8pt BIG): Vehicle / Caller ("qui parle") */
    if (hasRfsi) {
        snprintf(hdr, sizeof(hdr), "%s #%s", ri.vehicle, ri.unit);
        gfx_print(dp, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, mdTalk, "%s", hdr);
    } else if (tps.lastCaller[0] != '\0') {
        snprintf(hdr, sizeof(hdr), "QUI: %s", tps.lastCaller);
        gfx_print(dp, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, mdTalk, "%s", hdr);
    } else if (tps.activeTti > 0u) {
        snprintf(hdr, sizeof(hdr), "QUI: TTI %u", (unsigned)tps.activeTti);
        gfx_print(dp, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, mdTalk, "%s", hdr);
    } else {
        gfx_print(dp, FONT_SIZE_8PT, TEXT_ALIGN_LEFT, mdMuted, "Appelant: ---");
    }

    /* Row 2 (6pt): Department & Fleet (or frame counters when idle) */
    dp.y += step6;
    if (hasRfsi) {
        snprintf(hdr, sizeof(hdr), "%s - %s", ri.dept, ri.fleet);
        gfx_print(dp, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, color_white, "%s", hdr);
    } else {
        snprintf(hdr, sizeof(hdr), "OK:%lu V:%lu T:%lu",
                 (unsigned long)tps.goodFrames,
                 (unsigned long)tps.voiceFrames,
                 (unsigned long)tps.tsduCount);
        gfx_print(dp, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdMuted, "%s", hdr);
    }

    /* Row 3 (6pt): Followed Channel + Group */
    dp.y += step6;
    if (tps.following) {
        _ui_mdFreq(fbuf, sizeof(fbuf), tps.activeFreqHz);
        if (tps.activeGroup > 0u)
            snprintf(hdr, sizeof(hdr), "TCH C%u %s G%u",
                     (unsigned)tps.activeChannel, fbuf,
                     (unsigned)tps.activeGroup);
        else
            snprintf(hdr, sizeof(hdr), "TCH CH%u %s",
                     (unsigned)tps.activeChannel, fbuf);
        gfx_print(dp, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                  tps.voiceActive ? mdVoice : mdTalk, "%s", hdr);
    } else if (tps.activeGroup > 0u || tps.activeChannel > 0u) {
        snprintf(hdr, sizeof(hdr), "CH%u GRP:%u %s",
                 (unsigned)tps.activeChannel, (unsigned)tps.activeGroup,
                 tps.encrypted ? "ENC" : (tps.voiceActive ? "VOIX" : "CLR"));
        gfx_print(dp, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                  tps.encrypted ? mdWarn : mdVoice, "%s", hdr);
    } else {
        snprintf(hdr, sizeof(hdr), "SUIVI:%s  GRP:--",
                 tps.followEn ? "ON" : "OFF");
        gfx_print(dp, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdMuted, "%s", hdr);
    }

    /* Row 4 (6pt): Cellule (BS-RSW, BN, SCR) */
    dp.y += step6;
    if (tps.isCch) {
        if (tps.scr >= 0)
            snprintf(hdr, sizeof(hdr), "CEL BS%u-%u BN%u S%d",
                     (unsigned)tps.bsId, (unsigned)tps.rswId,
                     (unsigned)tps.bnId, (int)tps.scr);
        else
            snprintf(hdr, sizeof(hdr), "CEL BS%u-%u BN%u C%u",
                     (unsigned)tps.bsId, (unsigned)tps.rswId,
                     (unsigned)tps.bnId, (unsigned)homeCh);
        gfx_print(dp, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdGroup, "%s", hdr);
    } else if (tps.synced) {
        if (tps.scr >= 0)
            snprintf(hdr, sizeof(hdr), "SYNC CH%u SCR%d %s",
                     (unsigned)homeCh, (int)tps.scr,
                     tps.voiceActive ? "VOIX" : "RX");
        else
            snprintf(hdr, sizeof(hdr), "SYNC CH%u (SCR...)",
                     (unsigned)homeCh);
        gfx_print(dp, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdPlace, "%s", hdr);
    } else {
        _ui_mdFreq(fbuf, sizeof(fbuf), homeFreq);
        if (homeCh > 0u)
            snprintf(hdr, sizeof(hdr), "CH%u %s (ATT)",
                     (unsigned)homeCh, fbuf);
        else
            snprintf(hdr, sizeof(hdr), "%s (ATTENTE)", fbuf);
        gfx_print(dp, FONT_SIZE_6PT, TEXT_ALIGN_LEFT, mdMuted, "%s", hdr);
    }

    uint16_t sepY = (uint16_t)(dp.y + 3);
    point_t sepPos = { 2, sepY };
    gfx_drawRect(sepPos, (uint16_t)(CONFIG_SCREEN_WIDTH - 4), 1, mdMuted, true);

    if (total == 0u) {
        point_t emptyPos = { 0, (uint16_t)(sepY + 20) };
        gfx_print(emptyPos, FONT_SIZE_6PT, TEXT_ALIGN_CENTER,
                  mdMuted, "Aucun appel / voisin");
        point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 2) };
        gfx_print(hint, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted, "ESC:Retour");
        return;
    }

    if (ui_state->menu_selected >= total)
        ui_state->menu_selected = (uint8_t)(total - 1u);

    /* Scrollable list below in 6pt (larger & easier to read) */
    uint16_t h = fh6;
    uint16_t row = (uint16_t)(h + 5);
    uint16_t listTop = (uint16_t)(sepY + 3);
    uint16_t availH = (CONFIG_SCREEN_HEIGHT > listTop + 12)
                      ? (uint16_t)(CONFIG_SCREEN_HEIGHT - listTop - 12) : row;
    uint16_t rows = availH / row;
    if (rows == 0)
        rows = 1;
    uint16_t first = _ui_listFirst(ui_state->menu_selected, rows, total);
    point_t pos = { layout.horizontal_pad, (uint16_t)(listTop + h + 1) };

    for (uint8_t i = (uint8_t)first; i < total; ++i) {
        if (pos.y + 10 > CONFIG_SCREEN_HEIGHT)
            break;
        bool sel = (i == ui_state->menu_selected);
        if (sel) {
            point_t bar = { 0, (uint16_t)(pos.y - h - 1) };
            gfx_drawRect(bar, CONFIG_SCREEN_WIDTH, row - 1, color_white, true);
        }

        char line[48];
        color_t col = color_white;
        if (i < tps.historyCount) {
            tetrapolEvent_t ev;
            if (!tetrapol_getHistory(i, &ev))
                break;
            tetrapolRfsiInfo_t eri;
            if (ev.caller[0] != '\0' && tetrapol_decodeRfsi(ev.caller, &eri)) {
                if (ev.groupId > 0u)
                    snprintf(line, sizeof(line), "%.11s %s G%u",
                             eri.vehicle, eri.deptCode, (unsigned)ev.groupId);
                else
                    snprintf(line, sizeof(line), "%.11s %s C%u",
                             eri.vehicle, eri.deptCode, (unsigned)ev.channelId);
            } else if (ev.caller[0] != '\0') {
                snprintf(line, sizeof(line), "%s C%u %s",
                         ev.caller, (unsigned)ev.channelId,
                         ev.encrypted ? "ENC" : "CLR");
            } else {
                _ui_mdFreq(fbuf, sizeof(fbuf), ev.freqHz);
                snprintf(line, sizeof(line), "G%u C%u %s %s",
                         (unsigned)ev.groupId, (unsigned)ev.channelId,
                         ev.encrypted ? "ENC" : "CLR", fbuf);
            }
            col = ev.encrypted ? mdWarn : mdVoice;
        } else {
            uint8_t ni = (uint8_t)(i - tps.historyCount);
            _ui_mdFreq(fbuf, sizeof(fbuf), tps.neighbours[ni].freqHz);
            snprintf(line, sizeof(line), "VOIS CH%u %s",
                     (unsigned)tps.neighbours[ni].channelId, fbuf);
            col = mdGroup;
        }
        gfx_print(pos, FONT_SIZE_6PT, TEXT_ALIGN_LEFT,
                  sel ? color_black : col, "%s", line);
        pos.y += row;
    }

    point_t hint = { 0, (uint16_t)(CONFIG_SCREEN_HEIGHT - 2) };
    gfx_print(hint, FONT_SIZE_5PT, TEXT_ALIGN_CENTER, mdMuted,
              "OK:Accord  #:Eff  ESC:Ret");
}
#endif /* CONFIG_TETRAPOL */

#endif /* CONFIG_UI_FM_SCREEN || CONFIG_DMR_RX || CONFIG_P25 || CONFIG_YSF || CONFIG_DSTAR || CONFIG_SCAN */

#ifdef UI_CALL_HISTORY
/** @return the number of calls saved of a mode (Menu > Saved calls) */
int _ui_historyCount(uint8_t mode)
{
    struct callStoreInfo ci;
    int n = 0;
    for (uint16_t i = 0; callStore_info(i, &ci); i++)
        if (callStore_mode(&ci) == mode)
            n++;
    return n;
}
#endif /* UI_CALL_HISTORY */
