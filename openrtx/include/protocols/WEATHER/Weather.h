/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef WEATHER_H
#define WEATHER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WEATHER_MAX_SENSORS 8
#define WEATHER_MAX_FRAMES  24

enum weatherProto {
    WEATHER_PROTO_LACROSSE = 0,
    WEATHER_PROTO_NEXUS    = 1,
    WEATHER_PROTO_PROLOGUE = 2,
    WEATHER_PROTO_TX141    = 3,
    WEATHER_PROTO_ACURITE  = 4,
    WEATHER_PROTO_WH1080   = 5,
    WEATHER_PROTO_RAW_OOK  = 6,
    WEATHER_PROTO_RAW_PWM  = 7
};

struct weatherFrame {
    uint8_t   proto;
    uint8_t   bits;
    long long timestamp;
    char      head[24];
    char      body[28];
};

struct weatherReading {
    uint8_t   proto;       /* enum weatherProto */
    uint8_t   id;          /* Sensor ID */
    uint8_t   channel;     /* 1..3 (or 0 if N/A) */
    int16_t   tempCx10;    /* Temperature in 0.1 degC */
    uint8_t   humidity;    /* 0..100 %, or 0xFF if N/A */
    bool      battOk;      /* true = battery OK, false = low */
    long long lastTick;    /* getTick() when last received */
    uint16_t  count;       /* Packet count */
};

void weather_init(void);
void weather_pushSamples(const int16_t *samples, uint32_t count);
uint8_t weather_count(void);
bool weather_get(uint8_t index, struct weatherReading *out);
void weather_clear(void);
uint32_t weather_pulses(void);
void weather_getLevels(uint32_t *peak, uint32_t *floor);
uint8_t weather_frameCount(void);
bool weather_getFrame(uint8_t index, struct weatherFrame *out);
void weather_clearFrames(void);

#ifdef __cplusplus
}
#endif

#endif /* WEATHER_H */
