/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "rtx/OpMode_WEATHER.hpp"
#include "protocols/WEATHER/Weather.h"
#include "interfaces/radio.h"
#include "interfaces/delays.h"

#define WEATHER_SAMPLE_RATE 48000
#define WEATHER_HALF_SAMPLES 480

extern int16_t dmrBaseband[2 * WEATHER_HALF_SAMPLES];

OpMode_WEATHER::OpMode_WEATHER() : rxPath(-1), rxStream(-1), sampling(false)
{
}

OpMode_WEATHER::~OpMode_WEATHER()
{
    disable();
}

void OpMode_WEATHER::enable()
{
    weather_init();
    sampling = false;
    rxPath   = -1;
    rxStream = -1;
}

void OpMode_WEATHER::disable()
{
    stopSampling();
    radio_disableAfOutput();
    radio_disableRtx();
}

void OpMode_WEATHER::startSampling()
{
    if (sampling)
        return;

    rxPath = audioPath_request(SOURCE_RTX, SINK_MCU, PRIO_RX);
    if (rxPath < 0)
        return;

    rxStream = audioStream_start(rxPath, dmrBaseband, 2 * WEATHER_HALF_SAMPLES,
                                 WEATHER_SAMPLE_RATE,
                                 STREAM_INPUT | BUF_CIRC_DOUBLE);
    if (rxStream < 0) {
        audioPath_release(rxPath);
        rxPath = -1;
        return;
    }

    sampling = true;
}

void OpMode_WEATHER::stopSampling()
{
    if (!sampling)
        return;

    audioStream_terminate(rxStream);
    audioPath_release(rxPath);
    rxStream = -1;
    rxPath   = -1;
    sampling = false;
}

void OpMode_WEATHER::update(rtxStatus_t *const status, const bool newCfg)
{
    if (status->opStatus != RX || newCfg) {
        stopSampling();
        radio_disableRtx();
        radio_enableRx();
        radio_enableAfOutput();
        status->opStatus = RX;
        startSampling();
    }

    if (!sampling) {
        radio_enableAfOutput();
        startSampling();
    }

    if (!sampling) {
        sleepFor(0, 10);
        return;
    }

    enum PathStatus path = audioPath_getStatus(rxPath);
    if (path == PATH_SUSPENDED) {
        sleepFor(0, 10);
        return;
    }

    dataBlock_t blk = { nullptr, 0 };
    if (path == PATH_OPEN && rxStream >= 0)
        blk = inputStream_getData(rxStream);

    if (blk.data == nullptr) {
        stopSampling();
        sleepFor(0, 10);
        return;
    }

    if (blk.len > 0)
        weather_pushSamples(blk.data, blk.len);
}
