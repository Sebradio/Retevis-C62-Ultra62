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

static const char *protoName(uint8_t proto)
{
    switch (proto) {
        case WEATHER_PROTO_LACROSSE: return "LAC";
        case WEATHER_PROTO_NEXUS:    return "NEX";
        case WEATHER_PROTO_PROLOGUE: return "PRL";
        case WEATHER_PROTO_TX141:    return "TX141";
        case WEATHER_PROTO_ACURITE:  return "ACU";
        case WEATHER_PROTO_WH1080:   return "WH10";
        case WEATHER_PROTO_RAW_PWM:  return "PWM";
        default:                     return "OOK";
    }
}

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
    snprintf(head, sizeof(head), "%s %ub", protoName(proto), (unsigned)bits);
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

    int16_t tw = tempCx10 / 10;
    int16_t td = (tempCx10 < 0 ? -tempCx10 : tempCx10) % 10;
    char head[24], body[28];
    snprintf(head, sizeof(head), "%s #%02X C%u", protoName(proto),
             (unsigned)id, (unsigned)ch);
    if (hum <= 100u)
        snprintf(body, sizeof(body), "%d.%dC  %u%%  %s", (int)tw, (int)td,
                 (unsigned)hum, battOk ? "OK" : "LO");
    else
        snprintf(body, sizeof(body), "%d.%dC  --  %s", (int)tw, (int)td,
                 battOk ? "OK" : "LO");
    pushFrameLocked(proto, 36u, now, head, body);
    pthread_mutex_unlock(&wMutex);
}

/* ── PPM decoders (Nexus / Rubicson / TFA 30.3209 / Prologue) ────────────── */

static uint64_t ppmBits;
static uint8_t  ppmCount;

static void ppmDecodeFrame(uint64_t bits, uint8_t count)
{
    if (count < 20u)
        return;

    /* Nexus / Rubicson / TFA 30.3209: 36 bits, 0xF constant at [11:8] */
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

    logRawFrame(WEATHER_PROTO_RAW_OOK, count, bits);
}

/* ── PWM decoders (LaCrosse TX141 / TFA 30.3221, Acurite, Fine Offset) ───── */

static uint8_t pwmBytes[10];
static uint8_t pwmCount;

static uint8_t crc8_31(const uint8_t *d, size_t len)
{
    uint8_t crc = 0;
    for (size_t i = 0; i < len; i++) {
        crc ^= d[i];
        for (uint8_t b = 0; b < 8u; b++)
            crc = (crc & 0x80u) ? (uint8_t)((crc << 1) ^ 0x31u)
                                : (uint8_t)(crc << 1);
    }
    return crc;
}

static void pwmDecodeFrame(const uint8_t *b, uint8_t count)
{
    if (count < 24u)
        return;

    /* LaCrosse TX141TH-Bv2 / TFA 30.3221 (40 bits, CRC8 or 37..40 bits) */
    if (count >= 37u && count <= 41u) {
        uint8_t id = b[0];
        bool battOk = (b[1] & 0x80u) == 0u;
        uint8_t ch = (uint8_t)(((b[1] >> 4) & 0x03u) + 1u);
        int16_t rawT = (int16_t)(((uint16_t)(b[1] & 0x0Fu) << 8) | b[2]);
        int16_t tempCx10 = rawT - 500;
        uint8_t hum = b[3];
        if (tempCx10 >= -400 && tempCx10 <= 650 && (hum <= 100u || hum == 0xAAu)) {
            if (hum > 100u)
                hum = 0xFFu;
            storeReading(WEATHER_PROTO_TX141, id, ch, tempCx10, hum, battOk);
            return;
        }
    }

    /* Acurite 592TXR Tower (56 bits = 7 bytes, additive checksum) */
    if (count == 56u) {
        uint8_t sum = (uint8_t)(b[0] + b[1] + b[2] + b[3] + b[4] + b[5]);
        if (sum == b[6] && (b[2] & 0x3Fu) == 0x04u) {
            uint8_t id = b[1];
            uint8_t ch = (uint8_t)(((b[0] >> 6) & 0x03u) + 1u);
            bool battOk = (b[2] & 0x40u) != 0u;
            uint8_t hum = (uint8_t)(b[3] & 0x7Fu);
            int16_t rawT = (int16_t)(((uint16_t)(b[4] & 0x0Fu) << 7)
                                     | (b[5] & 0x7Fu));
            int16_t tempCx10 = rawT - 1000;
            if (hum > 100u)
                hum = 0xFFu;
            storeReading(WEATHER_PROTO_ACURITE, id, ch, tempCx10, hum, battOk);
            return;
        }
    }

    /* Fine Offset WH1080/WH2 (40 or 80 bits, CRC8 poly 0x31) */
    if (count >= 40u && count <= 80u) {
        if (count >= 40u && crc8_31(b, 4) == b[4]) {
            uint8_t id = (uint8_t)(((b[0] & 0x0Fu) << 4) | (b[1] >> 4));
            int16_t rawT = (int16_t)(((uint16_t)(b[1] & 0x0Fu) << 8) | b[2]);
            if (rawT & 0x0800)
                rawT = (int16_t)-(rawT & 0x07FF);
            uint8_t hum = b[3];
            if (hum > 100u)
                hum = 0xFFu;
            storeReading(WEATHER_PROTO_WH1080, id, 1, rawT, hum, true);
            return;
        }
    }

    uint64_t raw = 0;
    for (uint8_t i = 0; i < 6u && i < (count + 7u) / 8u; i++)
        raw = (raw << 8) | b[i];
    logRawFrame(WEATHER_PROTO_RAW_PWM, count, raw);
}

static void pwmPushBit(uint8_t bit)
{
    if (pwmCount < 80u) {
        if (bit)
            pwmBytes[pwmCount >> 3] |= (uint8_t)(0x80u >> (pwmCount & 7u));
        else
            pwmBytes[pwmCount >> 3] &= (uint8_t)~(0x80u >> (pwmCount & 7u));
        pwmCount++;
    }
}

/* ── AM envelope pulse extractor (48 kHz -> 48 samples = 1 ms) ───────────── */

static int32_t  amDc;
static uint32_t amEnv;
static uint32_t amFloor = 180;
static uint32_t amPeak;
static bool     amHigh;
static uint32_t amPulseSamples;
static uint32_t amGapSamples;
static uint32_t pulseTotal;

static void onPulseGap(uint32_t pulseS, uint32_t gapS)
{
    /* Convert samples @ 48 kHz to microseconds (approx * 21) */
    uint32_t pUs = (pulseS * 1000u) / 48u;
    uint32_t gUs = (gapS * 1000u) / 48u;

    if (pUs < 140u || pUs > 2200u)
        return;

    pulseTotal++;

    /* 1. Feed PPM decoder (fixed ~300-750 us pulse, gap carries bit) */
    if (pUs >= 280u && pUs <= 800u) {
        if (gUs >= 3000u && gUs <= 6500u) {
            ppmDecodeFrame(ppmBits, ppmCount);
            ppmBits  = 0;
            ppmCount = 0;
        } else if (gUs >= 750u && gUs <= 1450u) {
            if (ppmCount < 64u) {
                ppmBits <<= 1;
                ppmCount++;
            }
        } else if (gUs >= 1600u && gUs <= 2700u) {
            if (ppmCount < 64u) {
                ppmBits = (ppmBits << 1) | 1ULL;
                ppmCount++;
            }
        } else {
            ppmCount = 0;
        }
    }

    /* 2. Feed PWM decoder (pulse width carries bit: short 160-580 vs long 620-1650) */
    if (pUs >= 160u && pUs <= 580u) {
        pwmPushBit(1u);
    } else if (pUs >= 620u && pUs <= 1650u) {
        pwmPushBit(0u);
    } else {
        pwmCount = 0;
    }

    if (gUs >= 2400u) {
        pwmDecodeFrame(pwmBytes, pwmCount);
        pwmCount = 0;
        memset(pwmBytes, 0, sizeof(pwmBytes));
    }
}

static void amProcessSample(int16_t s)
{
    amDc += ((int32_t)s - amDc) >> 7;
    int32_t ac = (int32_t)s - amDc;
    uint32_t mag = (uint32_t)(ac < 0 ? -ac : ac);

    /* Fast envelope (time constant ~8 samples = 166 us) */
    amEnv += (mag - amEnv) >> 3;
    if (amEnv > amPeak)
        amPeak = amEnv;
    else if (amPeak > 0u)
        amPeak -= (amPeak >> 12) + 1u;

    /* Adaptive noise floor tracks quiet baseline */
    if (amEnv < amFloor)
        amFloor += (amEnv - amFloor) >> 5;
    else
        amFloor += (amEnv - amFloor) >> 10;
    if (amFloor < 120u)
        amFloor = 120u;

    uint32_t thresh = (amFloor * 2u) + 220u;
    bool high = (amEnv > thresh);

    if (high) {
        if (!amHigh) {
            if (amPulseSamples > 0u && amGapSamples > 0u)
                onPulseGap(amPulseSamples, amGapSamples);
            amPulseSamples = 0;
            amGapSamples   = 0;
            amHigh         = true;
        }
        amPulseSamples++;
    } else {
        if (amHigh)
            amHigh = false;
        amGapSamples++;
        if (amGapSamples == 240u && amPulseSamples > 0u) {
            /* Flush end-of-frame on idle timeout (~5 ms) */
            onPulseGap(amPulseSamples, amGapSamples);
            amPulseSamples = 0;
        }
    }
}

void weather_init(void)
{
    amDc           = 0;
    amEnv          = 0;
    amFloor        = 180;
    amHigh         = false;
    amPulseSamples = 0;
    amGapSamples   = 0;
    ppmBits        = 0;
    ppmCount       = 0;
    pwmCount       = 0;
    memset(pwmBytes, 0, sizeof(pwmBytes));
}

void weather_pushSamples(const int16_t *samples, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++)
        amProcessSample(samples[i]);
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
    return pulseTotal;
}

void weather_getLevels(uint32_t *peak, uint32_t *floor)
{
    if (peak)
        *peak = amPeak;
    if (floor)
        *floor = amFloor;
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
