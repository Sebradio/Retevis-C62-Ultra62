/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "hwconfig.h"
#include "rtx/OpMode_TETRAPOL.hpp"

#ifdef CONFIG_TETRAPOL

#include <string.h>
#ifdef __ZEPHYR__
#include <zephyr/kernel.h>
#endif
#include "core/replay.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "interfaces/radio.h"
#include "protocols/TETRAPOL/Tetrapol.h"
#include "rtx/rtx.h"

#define HALF_SAMPLES    1440u
#define SETTLE_SAMPLES  3840u /* 80 ms at 48 kHz after retune */
#define PCM_FIFO_SLOTS  12u
#define PCM_PREFILL     4u    /* 80 ms prebuffer for smooth speech & weak-signal gate */
#define SPK_IDLE_MS     500u  /* Keep speaker open across short pauses */

#ifdef CONFIG_TETRAPOL_SECTION
#define TP_DMA_ATTR __attribute__((section(CONFIG_TETRAPOL_SECTION), aligned(4)))
#else
#define TP_DMA_ATTR
#endif

/* Share DMR's 48 kHz baseband DMA buffer (mutually exclusive modes) */
#ifdef CONFIG_DMR_RX
extern int16_t dmrBaseband[2 * HALF_SAMPLES];
#define tpSamples dmrBaseband
#else
static int16_t tpSamples[2 * HALF_SAMPLES] TP_DMA_ATTR;
#endif

#ifdef __ZEPHYR__
/* Share mbelib-neo's PSRAM writer stack & PCM FIFO (mutually exclusive modes) */
extern k_thread_stack_t mbeOpenrtxWriterStack[];
extern const size_t     mbeOpenrtxWriterStackSize;
extern int16_t          mbeOpenrtxPcmFifo[PCM_FIFO_SLOTS * TETRAPOL_FRAME_SAMPLES];

static struct k_mutex   spkMutex;
static bool             spkMutexInited;
static unsigned         fifoHead;
static unsigned         fifoTail;
static volatile bool    spkRun;
static volatile bool    spkActive;
static volatile bool    spkDrop;
static struct k_thread  spkThread;
static stream_sample_t  spkPcm[2 * TETRAPOL_FRAME_SAMPLES];

static void spkEnsureMutex(void)
{
    if (!spkMutexInited) {
        k_mutex_init(&spkMutex);
        spkMutexInited = true;
    }
}

static void spkPushFrame(const int16_t pcm[TETRAPOL_FRAME_SAMPLES])
{
    if (!spkRun || pcm == NULL)
        return;

    spkEnsureMutex();
#ifdef CONFIG_REPLAY
    replay_record(OPMODE_TETRAPOL, pcm, TETRAPOL_FRAME_SAMPLES);
#endif
    k_mutex_lock(&spkMutex, K_FOREVER);
    unsigned count = fifoHead - fifoTail;
    if (count >= PCM_FIFO_SLOTS)
        fifoTail++; /* drop oldest to keep low latency */
    unsigned slot = fifoHead % PCM_FIFO_SLOTS;
    memcpy(&mbeOpenrtxPcmFifo[slot * TETRAPOL_FRAME_SAMPLES], pcm,
           TETRAPOL_FRAME_SAMPLES * sizeof(int16_t));
    fifoHead++;
    k_mutex_unlock(&spkMutex);
}

static void spkFlush(void)
{
    spkEnsureMutex();
    k_mutex_lock(&spkMutex, K_FOREVER);
    fifoTail = fifoHead;
    spkDrop  = true;
    k_mutex_unlock(&spkMutex);
}

static unsigned spkQueued(void)
{
    k_mutex_lock(&spkMutex, K_FOREVER);
    unsigned n = fifoHead - fifoTail;
    k_mutex_unlock(&spkMutex);
    return n;
}

static void spkThreadFn(void *a, void *b, void *c)
{
    (void)a;
    (void)b;
    (void)c;

    while (spkRun) {
        if (spkQueued() < PCM_PREFILL) {
            k_msleep(10);
            continue;
        }

        pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
        if (audioPath_getStatus(path) != PATH_OPEN) {
            audioPath_release(path);
            spkFlush();
            k_msleep(20);
            continue;
        }

        memset(spkPcm, 0, sizeof(spkPcm));
        streamId stream = audioStream_start(path, spkPcm,
                                            2 * TETRAPOL_FRAME_SAMPLES,
                                            TETRAPOL_AUDIO_RATE,
                                            STREAM_OUTPUT | BUF_CIRC_DOUBLE);
        if (stream < 0) {
            audioPath_release(path);
            k_msleep(20);
            continue;
        }

        spkDrop = false;
        outputStream_sync(stream, false);
        long long lastSound = getTick();

        while (spkRun && !spkDrop && audioPath_getStatus(path) == PATH_OPEN) {
            stream_sample_t *out = outputStream_getIdleBuffer(stream);
            if (out == NULL)
                break;

            bool got = false;
            k_mutex_lock(&spkMutex, K_FOREVER);
            if (fifoHead != fifoTail) {
                memcpy(out,
                       &mbeOpenrtxPcmFifo[(fifoTail % PCM_FIFO_SLOTS) * TETRAPOL_FRAME_SAMPLES],
                       TETRAPOL_FRAME_SAMPLES * sizeof(*out));
                fifoTail++;
                got = true;
            }
            k_mutex_unlock(&spkMutex);

            if (got) {
                lastSound = getTick();
            } else {
                memset(out, 0, TETRAPOL_FRAME_SAMPLES * sizeof(*out));
                if ((getTick() - lastSound) > (long long)SPK_IDLE_MS)
                    break;
            }

            if (!outputStream_sync(stream, true))
                break;
        }

        audioStream_stop(stream);
        audioPath_release(path);
    }

    spkActive = false;
}

static void spkStart(void)
{
    spkEnsureMutex();
    if (spkActive)
        return;
    k_mutex_lock(&spkMutex, K_FOREVER);
    fifoHead = 0u;
    fifoTail = 0u;
    spkDrop  = false;
    k_mutex_unlock(&spkMutex);
    spkRun    = true;
    spkActive = true;
    k_thread_create(&spkThread, mbeOpenrtxWriterStack, mbeOpenrtxWriterStackSize,
                    spkThreadFn, NULL, NULL, NULL,
                    K_LOWEST_APPLICATION_THREAD_PRIO - 4, 0, K_NO_WAIT);
    k_thread_name_set(&spkThread, "tpolspk");
}

static void spkStop(void)
{
    if (!spkActive)
        return;
    spkRun  = false;
    spkDrop = true;
    k_thread_join(&spkThread, K_FOREVER);
    spkActive = false;
}
#else
static void spkPushFrame(const int16_t pcm[TETRAPOL_FRAME_SAMPLES]) { (void)pcm; }
static void spkFlush(void) {}
static void spkStart(void) {}
static void spkStop(void) {}
#endif /* __ZEPHYR__ */

OpMode_TETRAPOL::OpMode_TETRAPOL()
    : startRx(false), rxPath(-1), rxStream(-1),
      homeFreq(0), curFreq(0), following(false), settleSamples(0)
{
}

OpMode_TETRAPOL::~OpMode_TETRAPOL()
{
    disable();
}

void OpMode_TETRAPOL::enable()
{
    homeFreq      = 0;
    curFreq       = 0;
    following     = false;
    settleSamples = SETTLE_SAMPLES;
    tetrapol_setAudioCallback(spkPushFrame);
    spkStart();
    startRx = true;
}

void OpMode_TETRAPOL::disable()
{
    startRx = false;
    tetrapol_setAudioCallback(NULL);
    stopSampling();
    spkStop();
    radio_disableRtx();
    following = false;
    homeFreq  = 0;
    curFreq   = 0;
}

void OpMode_TETRAPOL::startSampling()
{
    if (rxStream >= 0 || rxPath >= 0)
        stopSampling();

    rxPath = audioPath_request(SOURCE_RTX, SINK_MCU, PRIO_RX);
    if (rxPath < 0)
        return;

    rxStream = audioStream_start(rxPath, tpSamples, 2 * HALF_SAMPLES,
                                 TETRAPOL_SAMPLE_RATE,
                                 STREAM_INPUT | BUF_CIRC_DOUBLE);
}

void OpMode_TETRAPOL::stopSampling()
{
    if (rxStream >= 0)
        audioStream_terminate(rxStream);
    if (rxPath >= 0)
        audioPath_release(rxPath);
    rxStream = -1;
    rxPath   = -1;
}

void OpMode_TETRAPOL::update(rtxStatus_t *const status, const bool newCfg)
{
    /* Detect user-initiated frequency change (compare against homeFreq, NOT curFreq,
     * so routine UI config syncs never abort an active CCH->TCH followed call!) */
    if (homeFreq == 0 || (newCfg && status->rxFrequency != homeFreq)) {
        homeFreq      = status->rxFrequency;
        curFreq       = homeFreq;
        following     = false;
        settleSamples = SETTLE_SAMPLES;
        spkFlush();
        tetrapol_reset(homeFreq);
    } else if (newCfg && following && curFreq != 0 &&
               status->rxFrequency != curFreq) {
        /* UI re-sent homeFreq while following TCH: keep hardware tuned on curFreq */
        status->rxFrequency = curFreq;
        radio_updateConfiguration();
    }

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

    if (settleSamples > 0u) {
        settleSamples -= (block.len < settleSamples) ? (uint32_t)block.len : settleSamples;
        return;
    }

    uint32_t nowMs = (uint32_t)getTick();
    tetrapol_processSamples(block.data, block.len, nowMs);

    /* Process CCH <-> TCH call following retune requests */
    tetrapolFollowReq_t req;
    if (tetrapol_takeFollowReq(&req)) {
        if (req.active && !following && req.targetFreqHz != 0u &&
            req.targetFreqHz != curFreq) {
            curFreq             = req.targetFreqHz;
            following           = true;
            status->rxFrequency = curFreq;
            radio_updateConfiguration();
            settleSamples = SETTLE_SAMPLES;
            spkFlush();
            tetrapol_retuneReset(curFreq, req.hasScr ? (int)req.scr : -1, true);
        } else if (req.returnHome && following && homeFreq != 0u) {
            curFreq             = homeFreq;
            following           = false;
            status->rxFrequency = homeFreq;
            radio_updateConfiguration();
            settleSamples = SETTLE_SAMPLES;
            spkFlush();
            tetrapol_onReturnHome(homeFreq);
        }
    }
}

#endif /* CONFIG_TETRAPOL */
