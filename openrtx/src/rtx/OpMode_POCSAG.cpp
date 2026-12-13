/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "hwconfig.h"
#include "interfaces/delays.h"
#include "interfaces/radio.h"
#include "protocols/POCSAG/Pocsag.h"
#include "rtx/rtx.h"
#include "rtx/OpMode_POCSAG.hpp"

#ifdef CONFIG_POCSAG

#define HALF_SAMPLES 1440

#ifdef CONFIG_POCSAG_SECTION
#define POCSAG_DMA_ATTR __attribute__((section(CONFIG_POCSAG_SECTION), aligned(4)))
#else
#define POCSAG_DMA_ATTR
#endif

#ifdef CONFIG_DMR_RX
extern int16_t dmrBaseband[2 * HALF_SAMPLES];
#define pocsagSamples dmrBaseband
#else
static int16_t pocsagSamples[2 * HALF_SAMPLES] POCSAG_DMA_ATTR;
#endif

OpMode_POCSAG::OpMode_POCSAG()
    : startRx(false), rxPath(-1), rxStream(-1)
{
}

OpMode_POCSAG::~OpMode_POCSAG()
{
    disable();
}

void OpMode_POCSAG::enable()
{
    pocsag_resetDecoder();
    startRx = true;
}

void OpMode_POCSAG::disable()
{
    startRx = false;
    stopSampling();
    radio_disableRtx();
}

void OpMode_POCSAG::startSampling()
{
    if (rxStream >= 0 || rxPath >= 0)
        stopSampling();

    rxPath = audioPath_request(SOURCE_RTX, SINK_MCU, PRIO_RX);
    if (rxPath < 0)
        return;

    rxStream = audioStream_start(rxPath, pocsagSamples, 2 * HALF_SAMPLES,
                                 POCSAG_SAMPLE_RATE,
                                 STREAM_INPUT | BUF_CIRC_DOUBLE);
}

void OpMode_POCSAG::stopSampling()
{
    if (rxStream >= 0)
        audioStream_terminate(rxStream);
    if (rxPath >= 0)
        audioPath_release(rxPath);
    rxStream = -1;
    rxPath = -1;
}

void OpMode_POCSAG::update(rtxStatus_t *const status, const bool newCfg)
{
    (void)newCfg;

    if (status->opStatus != RX) {
        radio_disableRtx();
        radio_enableRx();
        status->opStatus = RX;
        startRx = true;
    }
    if (startRx) {
        startSampling();
        startRx = false;
    }

    enum PathStatus path = audioPath_getStatus(rxPath);
    if (path == PATH_SUSPENDED) {
        sleepFor(0, 10);
        return;
    }

    dataBlock_t block = { NULL, 0 };
    if (path == PATH_OPEN && rxStream >= 0)
        block = inputStream_getData(rxStream);

    if (block.data == NULL) {
        stopSampling();
        startRx = true;
        sleepFor(0, 10);
        return;
    }

    pocsag_processSamples(block.data, block.len);
}

#endif /* CONFIG_POCSAG */
