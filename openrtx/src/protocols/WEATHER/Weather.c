/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/WEATHER/Weather.h"
#include "interfaces/delays.h"
#include <pthread.h>
#include <stdio.h>
#include <string.h>

static pthread_mutex_t wMutex = PTHREAD_MUTEX_INITIALIZER;
static struct weatherReading readings[WEATHER_MAX_SENSORS];
static uint8_t readingCount;
static struct weatherFrame frames[WEATHER_MAX_FRAMES];
static uint8_t frameNext;
static uint8_t frameCount;

static void pushFrameLocked(uint8_t proto, uint8_t bits, long long now,
                            const char *head, const char *body)
{
    struct weatherFrame *f = &frames[frameNext];
    f->proto     = proto;
    f->bits      = bits;
    f->timestamp = now;
    snprintf(f->head, sizeof(f->head), "%s", head);
    snprintf(f->body, sizeof(f->body), "%s", body);
    frameNext = (uint8_t)((frameNext + 1u) % WEATHER_MAX_FRAMES);
    if (frameCount < WEATHER_MAX_FRAMES)
        frameCount++;
}

static void logRawFrame(uint8_t proto, uint8_t bits, uint64_t data)
{
    long long now = getTick();
    char head[24], body[28];
    snprintf(head, sizeof(head), "%s %ub",
             (proto == WEATHER_PROTO_RAW_FSK) ? "FSK" : "OOK", (unsigned)bits);
    snprintf(body, sizeof(body), "%04lX%08lX",
             (unsigned long)((data >> 32) & 0xFFFFu),
             (unsigned long)(data & 0xFFFFFFFFu));
    pthread_mutex_lock(&wMutex);
    pushFrameLocked(proto, bits, now, head, body);
    pthread_mutex_unlock(&wMutex);
}

static void storeReading(uint8_t proto, uint8_t id, uint8_t ch,
                         int16_t tempCx10, uint8_t hum, bool battOk)
{
    if (tempCx10 < -500 || tempCx10 > 800)
        return;

    long long now = getTick();
    pthread_mutex_lock(&wMutex);
    int found = -1;
    int oldest = 0;
    for (int i = 0; i < (int)readingCount; i++) {
        if (readings[i].proto == proto && readings[i].id == id
            && readings[i].channel == ch) {
            found = i;
            break;
        }
        if (readings[i].lastTick < readings[oldest].lastTick)
            oldest = i;
    }

    int slot = found;
    if (slot < 0) {
        if (readingCount < WEATHER_MAX_SENSORS)
            slot = (int)readingCount++;
        else
            slot = oldest;
        readings[slot].count = 0;
    }

    readings[slot].proto    = proto;
    readings[slot].id       = id;
    readings[slot].channel  = ch;
    readings[slot].tempCx10 = tempCx10;
    readings[slot].humidity = hum;
    readings[slot].battOk   = battOk;
    readings[slot].lastTick = now;
    if (readings[slot].count < 65535u)
        readings[slot].count++;

    const char *pn = (proto == WEATHER_PROTO_LACROSSE) ? "LAC"
                   : (proto == WEATHER_PROTO_NEXUS)    ? "NEX" : "PRL";
    int16_t tw = tempCx10 / 10;
    int16_t td = (tempCx10 < 0 ? -tempCx10 : tempCx10) % 10;
    char head[24], body[28];
    snprintf(head, sizeof(head), "%s #%02X C%u", pn, (unsigned)id,
             (unsigned)ch);
    if (hum <= 100u)
        snprintf(body, sizeof(body), "%d.%dC  %u%%  %s", (int)tw, (int)td,
                 (unsigned)hum, battOk ? "OK" : "LO");
    else
        snprintf(body, sizeof(body), "%d.%dC  --  %s", (int)tw, (int)td,
                 battOk ? "OK" : "LO");
    pushFrameLocked(proto, 36u, now, head, body);
    pthread_mutex_unlock(&wMutex);
}

/* ── FSK LaCrosse TX29/TX35 IT+ (17.241 kbps @ 48 kHz ≈ 2.784 samples/bit) ─ */

static uint8_t crc8_lacrosse(const uint8_t *data, size_t len)
{
    uint8_t crc = 0;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t b = 0; b < 8; b++)
            crc = (crc & 0x80u) ? (uint8_t)((crc << 1) ^ 0x31u)
                                : (uint8_t)(crc << 1);
    }
    return crc;
}

static uint32_t fskShift;
static uint8_t  fskBytes[5];
static uint8_t  fskBitPos;
static uint8_t  fskBytePos;
static bool     fskSynced;
static int32_t  fskDc;
static int8_t   fskLastBit;
static uint32_t fskRunLen;

static void fskFeedBit(uint8_t bit)
{
    if (!fskSynced) {
        fskShift = (fskShift << 1) | (bit & 1u);
        if ((fskShift & 0x00FFFFFFu) == 0x00AA2DD4u) {
            fskSynced  = true;
            fskBitPos  = 0;
            fskBytePos = 0;
            memset(fskBytes, 0, sizeof(fskBytes));
        }
        return;
    }

    fskBytes[fskBytePos] = (uint8_t)((fskBytes[fskBytePos] << 1) | (bit & 1u));
    if (++fskBitPos >= 8u) {
        fskBitPos = 0;
        if (++fskBytePos >= 5u) {
            fskSynced = false;
            if ((fskBytes[0] >> 4) == 0x09u
                && crc8_lacrosse(fskBytes, 4) == fskBytes[4]) {
                uint8_t id = (uint8_t)(((fskBytes[0] & 0x0Fu) << 2)
                                       | (fskBytes[1] >> 6));
                bool newBatt = (fskBytes[1] & 0x20u) != 0u;
                int16_t d1 = (int16_t)(fskBytes[1] & 0x0Fu);
                int16_t d2 = (int16_t)(fskBytes[2] >> 4);
                int16_t d3 = (int16_t)(fskBytes[2] & 0x0Fu);
                if (d1 <= 9 && d2 <= 9 && d3 <= 9) {
                    int16_t tempCx10 = d1 * 100 + d2 * 10 + d3 - 400;
                    uint8_t hum = (uint8_t)(fskBytes[3] & 0x7Fu);
                    bool weakBatt = (fskBytes[3] & 0x80u) != 0u;
                    if (hum > 100u)
                        hum = 0xFFu;
                    storeReading(WEATHER_PROTO_LACROSSE, id, 0, tempCx10, hum,
                                 !weakBatt || newBatt);
                }
            }
        }
    }
}

static void fskProcessSample(int16_t s)
{
    /* Slow DC removal */
    fskDc += ((int32_t)s - fskDc) >> 7;
    int32_t v = (int32_t)s - fskDc;
    int8_t bit = (v >= 0) ? 1 : 0;

    if (bit == fskLastBit) {
        fskRunLen++;
    } else {
        /* 17.241 kbps at 48 kHz -> 2.784 samples/bit */
        uint32_t bits = (fskRunLen * 100u + 139u) / 278u;
        if (bits == 0u && fskRunLen >= 2u)
            bits = 1u;
        if (bits > 16u)
            fskSynced = false;
        else {
            for (uint32_t i = 0; i < bits; i++)
                fskFeedBit((uint8_t)fskLastBit);
        }
        fskLastBit = bit;
        fskRunLen  = 1u;
    }
}

/* ── OOK/ASK (Nexus/Rubicson & Prologue) via 48 kHz envelope energy ──────── */

static uint32_t ookEnv;
static uint32_t ookNoise = 1200;
static bool     ookCarrier;
static uint32_t ookPulseSamples;
static uint32_t ookGapSamples;
static uint64_t ookBits;
static uint8_t  ookBitCount;
static uint32_t ookPulseTotal;

static void ookDecodeFrame(uint64_t bits, uint8_t count)
{
    if (count < 16u)
        return;

    /* Nexus / Rubicson: 36 bits, constant 0xF nibble at bits [11:8] */
    if (count == 36u && (((bits >> 8) & 0x0Fu) == 0x0Fu)) {
        uint8_t id   = (uint8_t)((bits >> 28) & 0xFFu);
        bool battOk  = ((bits >> 27) & 1u) != 0u;
        uint8_t ch   = (uint8_t)(((bits >> 24) & 0x03u) + 1u);
        int16_t rawT = (int16_t)((bits >> 12) & 0x0FFFu);
        if (rawT & 0x0800)
            rawT |= (int16_t)0xF000;
        uint8_t hum  = (uint8_t)(bits & 0xFFu);
        if (hum > 100u)
            hum = 0xFFu;
        storeReading(WEATHER_PROTO_NEXUS, id, ch, rawT, hum, battOk);
        return;
    }

    /* Prologue: 36 bits, nibble 0x9 or 0x5 at [35:32] */
    uint8_t pNib = (uint8_t)((bits >> 32) & 0x0Fu);
    if (count == 36u && (pNib == 0x09u || pNib == 0x05u)) {
        uint8_t id   = (uint8_t)((bits >> 24) & 0xFFu);
        bool battOk  = ((bits >> 23) & 1u) != 0u;
        uint8_t ch   = (uint8_t)(((bits >> 20) & 0x03u) + 1u);
        int16_t rawT = (int16_t)((bits >> 8) & 0x0FFFu);
        if (rawT & 0x0800)
            rawT |= (int16_t)0xF000;
        uint8_t hum  = (uint8_t)(bits & 0xFFu);
        if (hum > 100u)
            hum = 0xFFu;
        storeReading(WEATHER_PROTO_PROLOGUE, id, ch, rawT, hum, battOk);
        return;
    }

    /* Store any other OOK frame >= 16 bits in raw history for inspection */
    logRawFrame(WEATHER_PROTO_RAW_OOK, count, bits);
}

static void ookProcessSample(int16_t s)
{
    uint32_t mag = (uint32_t)(s < 0 ? -s : s);
    ookEnv += (mag - ookEnv) >> 2;
    /* Noise floor tracks the FM discriminator idle noise (fast rise, slow decay) */
    if (ookEnv > ookNoise)
        ookNoise += (ookEnv - ookNoise) >> 4;
    else
        ookNoise += (ookEnv - ookNoise) >> 9;
    if (ookNoise < 600u)
        ookNoise = 600u;

    /* On FM discriminator (BYPASS), OOK carrier ON causes quieting (env drops) */
    bool carrier = (ookEnv * 2u) < ookNoise;

    if (carrier) {
        if (!ookCarrier) {
            /* End of gap: ~48 samples/ms */
            if (ookPulseSamples >= 10u && ookPulseSamples <= 48u) {
                ookPulseTotal++;
                if (ookGapSamples >= 155u && ookGapSamples <= 260u) {
                    /* Sync ~4 ms */
                    ookDecodeFrame(ookBits, ookBitCount);
                    ookBits     = 0;
                    ookBitCount = 0;
                } else if (ookGapSamples >= 32u && ookGapSamples <= 70u) {
                    /* Bit 0 (~1 ms gap) */
                    if (ookBitCount < 64u) {
                        ookBits = (ookBits << 1);
                        ookBitCount++;
                    }
                } else if (ookGapSamples >= 72u && ookGapSamples <= 135u) {
                    /* Bit 1 (~2 ms gap) */
                    if (ookBitCount < 64u) {
                        ookBits = (ookBits << 1) | 1ULL;
                        ookBitCount++;
                    }
                } else {
                    ookBitCount = 0;
                }
            } else {
                ookBitCount = 0;
            }
            ookPulseSamples = 0;
            ookGapSamples   = 0;
            ookCarrier      = true;
        }
        ookPulseSamples++;
    } else {
        if (ookCarrier)
            ookCarrier = false;
        ookGapSamples++;
        if (ookGapSamples > 320u)
            ookBitCount = 0;
    }
}

void weather_init(void)
{
    fskShift    = 0;
    fskSynced   = false;
    fskRunLen   = 0;
    ookBitCount = 0;
}

void weather_pushSamples(const int16_t *samples, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        fskProcessSample(samples[i]);
        ookProcessSample(samples[i]);
    }
}

uint8_t weather_count(void)
{
    pthread_mutex_lock(&wMutex);
    uint8_t n = readingCount;
    pthread_mutex_unlock(&wMutex);
    return n;
}

bool weather_get(uint8_t index, struct weatherReading *out)
{
    pthread_mutex_lock(&wMutex);
    bool ok = (index < readingCount);
    if (ok)
        *out = readings[index];
    pthread_mutex_unlock(&wMutex);
    return ok;
}

void weather_clear(void)
{
    pthread_mutex_lock(&wMutex);
    readingCount = 0;
    pthread_mutex_unlock(&wMutex);
}

uint32_t weather_pulses(void)
{
    return ookPulseTotal;
}

uint8_t weather_frameCount(void)
{
    pthread_mutex_lock(&wMutex);
    uint8_t n = frameCount;
    pthread_mutex_unlock(&wMutex);
    return n;
}

bool weather_getFrame(uint8_t index, struct weatherFrame *out)
{
    pthread_mutex_lock(&wMutex);
    bool ok = (index < frameCount);
    if (ok) {
        uint8_t pos = (uint8_t)((frameNext + WEATHER_MAX_FRAMES - 1u - index)
                                % WEATHER_MAX_FRAMES);
        *out = frames[pos];
    }
    pthread_mutex_unlock(&wMutex);
    return ok;
}

void weather_clearFrames(void)
{
    pthread_mutex_lock(&wMutex);
    frameCount   = 0;
    frameNext    = 0;
    readingCount = 0;
    pthread_mutex_unlock(&wMutex);
}
