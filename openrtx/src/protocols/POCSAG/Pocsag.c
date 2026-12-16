/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <string.h>
#include "interfaces/delays.h"
#include "protocols/POCSAG/Pocsag.h"

#ifdef CONFIG_POCSAG_SECTION
#define POCSAG_BSS_ATTR __attribute__((section(CONFIG_POCSAG_SECTION), aligned(4)))
#else
#define POCSAG_BSS_ATTR
#endif

#define POCSAG_SYNC_WORD   0x7CD215D8U
#define POCSAG_IDLE_WORD   0x7A89C197U
#define POCSAG_BCH_POLY    0x769U       /* x^10 + x^9 + x^8 + x^6 + x^5 + x^3 + 1 */
#define POCSAG_MAX_SYNC_ERR 2

/* Fixed-point 16.16 phase accumulator for bit slicing at 48 kHz */
#define PHASE_ONE          (1U << 16)
#define PHASE_HALF         (1U << 15)

static const uint16_t baudRates[3] = { 512U, 1200U, 2400U };
/* PHASE_ONE * baud / 48000 */
static const uint32_t phaseIncs[3] = {
    (uint32_t)(((uint64_t)PHASE_ONE * 512ULL)  / POCSAG_SAMPLE_RATE),  /* ~699 */
    (uint32_t)(((uint64_t)PHASE_ONE * 1200ULL) / POCSAG_SAMPLE_RATE),  /* 1638 */
    (uint32_t)(((uint64_t)PHASE_ONE * 2400ULL) / POCSAG_SAMPLE_RATE),  /* 3276 */
};

typedef struct
{
    uint32_t phase;
    uint32_t shiftReg;
    uint8_t  bitCount;
    bool     prevSign;
}
pocsagSlicer_t;

typedef struct
{
    bool     active;
    uint32_t ric;
    uint8_t  func;
    uint16_t baud;
    uint8_t  alphaChar;
    uint8_t  alphaBits;
    uint8_t  alphaLen;
    uint8_t  numLen;
    char     alphaBuf[POCSAG_MSG_MAX_LEN + 1];
    char     numBuf[POCSAG_MSG_MAX_LEN + 1];
}
pocsagBuilder_t;

typedef struct
{
    pocsagSlicer_t  slicers[3];
    int32_t         dcOffset;
    int32_t         lpfState;
    bool            synced;
    bool            inverted;
    uint8_t         lockedIdx;      /* 0=512, 1=1200, 2=2400 */
    uint8_t         wordIdx;        /* 0..15 inside a batch  */
    uint8_t         missedSyncs;
    uint8_t         baudMode;
    uint8_t         polMode;        /* 0=Auto, 1=Norm, 2=Inv */
    uint8_t         fmtMode;        /* 0=Auto, 1=Alpha, 2=Num */
    bool            clearOff;       /* false (default) = clear only, true = all */
    uint32_t        filterRic;
    uint32_t        rxCount;
    uint32_t        syncCount;
    uint32_t        bchFixed;
    uint32_t        seq;
    pocsagBuilder_t builder;
    uint32_t        bchSyn1[31];
    bool            bchReady;
    size_t          histHead;
    size_t          histCount;
    size_t          viewIdx;
    uint32_t        lastRxCount;
    pocsagMsg_t     history[POCSAG_HISTORY_LEN];
}
pocsagState_t;

static pocsagState_t ps POCSAG_BSS_ATTR;

static void bch_init(void)
{
    if (ps.bchReady)
        return;

    /* Precompute 1-bit error syndromes for bits 30..0 (bit 31..1 of codeword) */
    for (int bit = 0; bit < 31; bit++) {
        uint32_t cw = (1U << (30 - bit));
        uint32_t rem = cw;
        for (int i = 30; i >= 10; i--) {
            if (rem & (1U << i))
                rem ^= (POCSAG_BCH_POLY << (i - 10));
        }
        ps.bchSyn1[bit] = rem & 0x3FFU;
    }
    ps.bchReady = true;
}

static uint32_t bch_syndrome(uint32_t cw31)
{
    uint32_t rem = cw31;
    for (int i = 30; i >= 10; i--) {
        if (rem & (1U << i))
            rem ^= (POCSAG_BCH_POLY << (i - 10));
    }
    return rem & 0x3FFU;
}

static bool bch_parity_ok(uint32_t cw)
{
    return (__builtin_popcount(cw) & 1) == 0;
}

/**
 * Attempt to validate/correct a 32-bit POCSAG codeword (up to 2 bit errors).
 * Returns true if valid/corrected.
 */
static bool bch_decode(uint32_t *cw)
{
    uint32_t word = *cw;
    uint32_t data31 = word >> 1;
    uint32_t syn = bch_syndrome(data31);

    if (syn == 0) {
        if (bch_parity_ok(word))
            return true;
        /* Parity bit itself flipped */
        *cw = word ^ 1U;
        ps.bchFixed++;
        return true;
    }

    /* 1-bit error in bits 31..1 */
    for (int i = 0; i < 31; i++) {
        if (ps.bchSyn1[i] == syn) {
            uint32_t cand = word ^ (1U << (31 - i));
            if (bch_parity_ok(cand)) {
                *cw = cand;
                ps.bchFixed++;
                return true;
            }
        }
    }

    /* 2-bit error in bits 31..1 (when parity is even) */
    if (bch_parity_ok(word)) {
        for (int i = 0; i < 30; i++) {
            uint32_t target = syn ^ ps.bchSyn1[i];
            for (int j = i + 1; j < 31; j++) {
                if (ps.bchSyn1[j] == target) {
                    *cw = word ^ (1U << (31 - i)) ^ (1U << (31 - j));
                    ps.bchFixed++;
                    return true;
                }
            }
        }
    }

    /* 1-bit error + parity bit error */
    for (int i = 0; i < 31; i++) {
        if (ps.bchSyn1[i] == syn) {
            uint32_t cand = word ^ (1U << (31 - i)) ^ 1U;
            if (bch_parity_ok(cand)) {
                *cw = cand;
                ps.bchFixed++;
                return true;
            }
        }
    }

    return false;
}

static void msg_flush(void)
{
    if (!ps.builder.active)
        return;

    /* Decide between alphanumeric and numeric representation */
    bool hasAlpha = (ps.builder.alphaLen > 0);
    bool hasNum   = (ps.builder.numLen > 0);

    if (!hasAlpha && !hasNum) {
        /* Tone-only alert (no data codewords) */
        ps.builder.alphaBuf[0] = '\0';
    }

    bool useAlpha = false;
    if (ps.fmtMode == 1U) {
        useAlpha = hasAlpha;
    } else if (ps.fmtMode == 2U) {
        useAlpha = false;
    } else if (hasAlpha) {
        /* Check if decoded 7-bit ASCII looks like readable text */
        size_t printable = 0;
        for (uint8_t i = 0; i < ps.builder.alphaLen; i++) {
            uint8_t c = (uint8_t)ps.builder.alphaBuf[i];
            if ((c >= 32 && c <= 126) || c == '\r' || c == '\n')
                printable++;
        }
        /* Func 3 is standard alpha; Func 0 is usually numeric */
        if (ps.builder.func == 3 || (ps.builder.func != 0 && printable * 4 >= ps.builder.alphaLen * 3))
            useAlpha = true;
        else if (printable == ps.builder.alphaLen && ps.builder.alphaLen >= 3)
            useAlpha = true;
    }

    pocsagMsg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.ric = ps.builder.ric;
    msg.func = ps.builder.func;
    msg.baud = ps.builder.baud;
    msg.timestamp = getTick();

    if (useAlpha) {
        msg.isAlpha = 1;
        size_t out = 0;
        for (uint8_t i = 0; i < ps.builder.alphaLen && out < POCSAG_MSG_MAX_LEN; i++) {
            uint8_t c = (uint8_t)ps.builder.alphaBuf[i];
            if (c == '\r' || c == '\n')
                c = ' ';
            if (c >= 32 && c <= 126)
                msg.text[out++] = (char)c;
        }
        /* Trim trailing spaces */
        while (out > 0 && msg.text[out - 1] == ' ')
            out--;
        msg.text[out] = '\0';
    } else if (hasNum) {
        msg.isAlpha = 0;
        size_t out = ps.builder.numLen;
        if (out > POCSAG_MSG_MAX_LEN)
            out = POCSAG_MSG_MAX_LEN;
        memcpy(msg.text, ps.builder.numBuf, out);
        while (out > 0 && msg.text[out - 1] == ' ')
            out--;
        msg.text[out] = '\0';
    } else {
        msg.isAlpha = 0;
        snprintf(msg.text, sizeof(msg.text), "<TONE>");
    }

    /* Filter out empty <TONE>, noisy/garbled or non-clear POCSAG frames */
    bool isClear = false;
    if (hasAlpha || hasNum) {
        size_t tlen = strlen(msg.text);
        if (tlen >= 3U) {
            size_t good = 0, alnum = 0;
            for (size_t k = 0; k < tlen; k++) {
                unsigned char c = (unsigned char)msg.text[k];
                bool isAlnum = (c >= '0' && c <= '9')
                            || (c >= 'A' && c <= 'Z')
                            || (c >= 'a' && c <= 'z');
                if (isAlnum)
                    alnum++;
                if (isAlnum || c == ' ' || c == '.' || c == ',' || c == ':'
                    || c == ';' || c == '!' || c == '?' || c == '/' || c == '-'
                    || c == '(' || c == ')' || c == '\'' || c == '"' || c == '+'
                    || c == '*' || c == '=' || c == '@' || c == '#' || c == '&'
                    || c == '_')
                    good++;
            }
            if (msg.isAlpha)
                isClear = (alnum >= 2U) && (good * 100U >= tlen * 85U);
            else
                isClear = (alnum >= 3U) && (good * 100U >= tlen * 85U);
        }
    }

    if ((ps.clearOff || isClear) && (ps.filterRic == 0 || ps.filterRic == msg.ric)) {
        ps.history[ps.histHead] = msg;
        ps.histHead = (ps.histHead + 1U) % POCSAG_HISTORY_LEN;
        if (ps.histCount < POCSAG_HISTORY_LEN)
            ps.histCount++;
        ps.rxCount++;
        ps.viewIdx = 0;
        ps.seq++;
    }

    memset(&ps.builder, 0, sizeof(ps.builder));
}

static void msg_pushData(uint32_t payload20)
{
    if (!ps.builder.active)
        return;

    static const char numMap[16] = "0123456789*U -][";

    /* 5 BCD digits per 20-bit codeword (4 bits each, LSB first) */
    for (int d = 0; d < 5; d++) {
        uint8_t shift = (uint8_t)(16 - d * 4);
        uint8_t nib = (uint8_t)((payload20 >> shift) & 0x0FU);
        /* Bit-reverse 4-bit nibble (POCSAG transmits LSB first) */
        uint8_t val = (uint8_t)(((nib & 1U) << 3) | ((nib & 2U) << 1) |
                                ((nib & 4U) >> 1) | ((nib & 8U) >> 3));
        if (ps.builder.numLen < POCSAG_MSG_MAX_LEN)
            ps.builder.numBuf[ps.builder.numLen++] = numMap[val];
    }

    /* 7-bit ASCII characters (LSB first across 20-bit chunks) */
    for (int b = 19; b >= 0; b--) {
        uint8_t bit = (uint8_t)((payload20 >> b) & 1U);
        ps.builder.alphaChar |= (uint8_t)(bit << ps.builder.alphaBits);
        ps.builder.alphaBits++;
        if (ps.builder.alphaBits == 7) {
            uint8_t ch = ps.builder.alphaChar & 0x7FU;
            if (ch != 0 && ch != 0x04 && ps.builder.alphaLen < POCSAG_MSG_MAX_LEN)
                ps.builder.alphaBuf[ps.builder.alphaLen++] = (char)ch;
            ps.builder.alphaChar = 0;
            ps.builder.alphaBits = 0;
        }
    }
}

static void handle_codeword(uint32_t rawWord, uint8_t frameIdx)
{
    uint32_t cw = rawWord;
    if (!bch_decode(&cw)) {
        /* Uncorrectable error: flush any partial message to avoid corruption */
        if (ps.builder.active)
            msg_flush();
        return;
    }

    if (cw == POCSAG_IDLE_WORD) {
        msg_flush();
        return;
    }

    if ((cw & 0x80000000U) == 0U) {
        /* Address codeword */
        msg_flush();
        uint32_t addr18 = (cw >> 13) & 0x3FFFFU;
        ps.builder.active = true;
        ps.builder.ric    = (addr18 << 3) | (uint32_t)(frameIdx & 7U);
        ps.builder.func   = (uint8_t)((cw >> 11) & 0x03U);
        ps.builder.baud   = baudRates[ps.lockedIdx];
    } else {
        /* Message codeword */
        msg_pushData((cw >> 11) & 0xFFFFFU);
    }
}

static void slicer_step(uint8_t idx, bool rawBit)
{
    pocsagSlicer_t *s = &ps.slicers[idx];
    uint32_t inc = phaseIncs[idx];

    /* Simple zero-crossing phase nudging */
    if (rawBit != s->prevSign) {
        s->prevSign = rawBit;
        if (s->phase < PHASE_HALF)
            s->phase += inc >> 2;
        else if (s->phase > PHASE_HALF)
            s->phase -= inc >> 2;
    }

    s->phase += inc;
    if (s->phase < PHASE_ONE)
        return;
    s->phase -= PHASE_ONE;

    bool bit = ps.synced ? (ps.inverted ? !rawBit : rawBit) : rawBit;
    s->shiftReg = (s->shiftReg << 1) | (bit ? 1U : 0U);
    s->bitCount++;

    if (!ps.synced) {
        int errNorm = (ps.polMode == 2U) ? 99 : __builtin_popcount(s->shiftReg ^ POCSAG_SYNC_WORD);
        int errInv  = (ps.polMode == 1U) ? 99 : __builtin_popcount(s->shiftReg ^ ~POCSAG_SYNC_WORD);
        if (errNorm <= POCSAG_MAX_SYNC_ERR || errInv <= POCSAG_MAX_SYNC_ERR) {
            ps.synced = true;
            ps.inverted = (errInv < errNorm);
            ps.lockedIdx = idx;
            ps.wordIdx = 0;
            ps.missedSyncs = 0;
            ps.syncCount++;
            s->bitCount = 0;
            ps.seq++;
        }
        return;
    }

    if (s->bitCount < 32)
        return;
    s->bitCount = 0;

    if (ps.wordIdx < 16) {
        uint8_t frameIdx = ps.wordIdx >> 1;
        handle_codeword(s->shiftReg, frameIdx);
        ps.wordIdx++;
    } else {
        /* Expect sync word between batches */
        int err = __builtin_popcount(s->shiftReg ^ POCSAG_SYNC_WORD);
        if (err <= POCSAG_MAX_SYNC_ERR) {
            ps.wordIdx = 0;
            ps.missedSyncs = 0;
            ps.syncCount++;
        } else {
            ps.missedSyncs++;
            if (ps.missedSyncs >= 2) {
                msg_flush();
                ps.synced = false;
                ps.wordIdx = 0;
                ps.seq++;
            } else {
                /* Try treating this batch as continuing once */
                ps.wordIdx = 0;
            }
        }
    }
}

void pocsag_init(void)
{
    uint8_t savedBaud = ps.baudMode;
    uint8_t savedPol  = ps.polMode;
    uint8_t savedFmt  = ps.fmtMode;
    bool    savedClr  = ps.clearOff;
    uint32_t savedRic = ps.filterRic;
    memset(&ps, 0, sizeof(ps));
    ps.baudMode  = savedBaud;
    ps.polMode   = savedPol;
    ps.fmtMode   = savedFmt;
    ps.clearOff  = savedClr;
    ps.filterRic = savedRic;
    bch_init();
}

void pocsag_resetDecoder(void)
{
    memset(ps.slicers, 0, sizeof(ps.slicers));
    ps.dcOffset = 0;
    ps.lpfState = 0;
    ps.synced = false;
    ps.inverted = false;
    ps.lockedIdx = 0;
    ps.wordIdx = 0;
    ps.missedSyncs = 0;
    memset(&ps.builder, 0, sizeof(ps.builder));
    bch_init();
    ps.seq++;
}

size_t pocsag_getViewIndex(void)
{
    if (ps.histCount == 0)
        return 0;
    return (ps.viewIdx < ps.histCount) ? ps.viewIdx : 0;
}

void pocsag_setViewIndex(size_t index)
{
    ps.viewIdx = (ps.histCount > 0) ? (index % ps.histCount) : 0;
    ps.seq++;
}

void pocsag_nextViewIndex(void)
{
    if (ps.histCount > 1) {
        ps.viewIdx = (ps.viewIdx + 1U) % ps.histCount;
        ps.seq++;
    }
}

void pocsag_processSamples(const int16_t *samples, size_t count)
{
    if (!samples || count == 0)
        return;

    for (size_t i = 0; i < count; i++) {
        int32_t x = samples[i];
        /* Light 1-pole LPF (~3 kHz) to smooth discriminator clicks */
        ps.lpfState += (x - ps.lpfState) >> 2;
        /* Very slow DC tracker */
        ps.dcOffset += (ps.lpfState - ps.dcOffset) >> 11;

        bool rawBit = (ps.lpfState > ps.dcOffset);

        if (ps.synced) {
            slicer_step(ps.lockedIdx, rawBit);
        } else if (ps.baudMode == POCSAG_BAUD_AUTO) {
            slicer_step(0, rawBit);
            slicer_step(1, rawBit);
            slicer_step(2, rawBit);
        } else {
            uint8_t idx = (uint8_t)(ps.baudMode - 1U);
            if (idx < 3U)
                slicer_step(idx, rawBit);
        }
    }
}

void pocsag_setBaudMode(uint8_t mode)
{
    if (mode <= POCSAG_BAUD_2400) {
        ps.baudMode = mode;
        ps.synced = false;
        ps.seq++;
    }
}

uint8_t pocsag_cycleBaudMode(void)
{
    ps.baudMode = (uint8_t)((ps.baudMode + 1U) % 4U);
    ps.synced = false;
    ps.seq++;
    return ps.baudMode;
}

void pocsag_setFilterRic(uint32_t ric)
{
    ps.filterRic = ric;
    ps.seq++;
}

void pocsag_setClearOnly(bool clearOnly)
{
    ps.clearOff = !clearOnly;
    ps.seq++;
}

void pocsag_setPolMode(uint8_t polMode)
{
    ps.polMode = (polMode <= 2U) ? polMode : 0U;
    ps.synced = false;
    ps.seq++;
}

void pocsag_setFmtMode(uint8_t fmtMode)
{
    ps.fmtMode = (fmtMode <= 2U) ? fmtMode : 0U;
    ps.seq++;
}

void pocsag_clearHistory(void)
{
    ps.histHead = 0;
    ps.histCount = 0;
    ps.viewIdx = 0;
    ps.seq++;
}

void pocsag_getStatus(pocsagStatus_t *out)
{
    if (!out)
        return;
    out->baudMode   = ps.baudMode;
    out->polMode    = ps.polMode;
    out->fmtMode    = ps.fmtMode;
    out->clearOnly  = !ps.clearOff;
    out->synced     = ps.synced;
    out->inverted   = ps.inverted;
    out->activeBaud = ps.synced ? baudRates[ps.lockedIdx] : 0U;
    out->filterRic  = ps.filterRic;
    out->rxCount    = ps.rxCount;
    out->syncCount  = ps.syncCount;
    out->bchFixed   = ps.bchFixed;
    out->seq        = ps.seq;
}

size_t pocsag_getCount(void)
{
    return ps.histCount;
}

bool pocsag_getMessage(size_t index, pocsagMsg_t *out)
{
    if (!out || index >= ps.histCount)
        return false;

    /* Index 0 = newest */
    size_t pos = (ps.histHead + POCSAG_HISTORY_LEN - 1U - index) % POCSAG_HISTORY_LEN;
    *out = ps.history[pos];
    return true;
}
