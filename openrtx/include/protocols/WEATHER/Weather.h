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

enum weatherProto {
    WEATHER_PROTO_LACROSSE = 0,
    WEATHER_PROTO_NEXUS    = 1,
    WEATHER_PROTO_PROLOGUE = 2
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

#ifdef __cplusplus
}
#endif

#endif /* WEATHER_H */
