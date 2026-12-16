/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/DmrSpeech.h"

#ifdef CONFIG_DMR_VOICE

#include <math.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <mbelib-neo/mbelib.h>
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "rtx/rtx.h"
#include "core/replay.h"
#include "core/state.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "protocols/DMR/DmrCrypt.h"
#include "protocols/DMR/DmrVoice.h"
#ifdef CONFIG_TETRA_CALLREC
#include "protocols/TETRA/TetraCallRec.h"
#endif
#ifdef __ZEPHYR__
#include <zephyr/kernel.h>
#endif

/* lib/mbelib-neo/openrtx_alloc.c: one-time PSRAM cache clear, shared DTCM
 * scratchpad, and shared PSRAM stacks/FIFO (mutually exclusive with P25) */
void mbe_openrtxInitOnce(void);

static volatile uint8_t bpKey = 0;

void dmrSpeech_setBpKey(uint8_t keyId)
{
    bpKey = keyId;
}

#define FRAME_SAMPLES 160  /* 20 ms at 8 kHz */
#define QUEUE_FRAMES 24    /* 480 ms: four voice bursts */
#define PREBUFFER_FRAMES 6 /* 120 ms: a burst comes every 60 ms */
#define SILENCE_FRAMES 50  /* One second */
/*
 * mbelib-neo keeps up to about 25 kB on the stack (gcc -fstack-usage,
 * Cortex-M33: synthesis 8.7 kB under the mute or tone path's 7.9 kB, and
 * more); 6 kB overflowed on the first frame. In PSRAM, not from the heap
 */
#define THREAD_STACK (48 * 1024)
#define FOLLOW_HOLD_MS 1000 /* Keep to a timeslot this long after it */
/*
 * mbelib-neo's float output is int16 / 7, at the levels of DVSI's decoders:
 * scaled by 7 to int16, then a gentle gain brings quiet talkers up
 */
#define NEO_SCALE 7.0f
#define GAIN_START 1.0f
#define GAIN_MAX 4.0f
#define GAIN_PEAK 24000.0f /* Gain set to bring the peaks to this */
#define GAIN_PEAKS 25      /* Over the peaks of the last 25 frames */

/* Large state in PSRAM where the platform has it: the RAM heap is small */
#ifdef CONFIG_DMR_SECTION
#define LARGE __attribute__((section(CONFIG_DMR_SECTION)))
#else
#define LARGE
#endif

/* Queue from the rtx thread to the playback thread */
static pthread_mutex_t queueMutex = PTHREAD_MUTEX_INITIALIZER;
/* A frame, and how to decrypt it (Enhanced Privacy) if it is encrypted */
struct frame {
    dmrAmbeSoftFrame f; /* With each bit's reliability */
    bool enc;
    uint8_t bp;         /* Motorola Basic Privacy key 1..255 (0 = clear) */
    uint8_t idx;        /* In the superframe, 0 to 17 */
    uint32_t mi;
    uint32_t queuedAt;  /* Tick it was queued, ms */
};
static struct frame queue[QUEUE_FRAMES] LARGE;
_Static_assert(sizeof(dmrSoftBit) == sizeof(mbe_soft_bit),
               "dmrSoftBit is laid out as mbe_soft_bit");
static uint8_t key[DMR_CRYPT_KEY_BYTES]; /* Of the encrypted frames queued */
static unsigned queueHead;
static unsigned queueCount;

static volatile uint8_t followSlot = 0xff;    /* rtx thread writes, UI reads */
static volatile uint8_t recMode = OPMODE_DMR; /* Replay's mode */
static volatile long long followLast;

/*
 * Playback thread only. Shared DTCM scratchpad in lib/mbelib-neo/openrtx_alloc.c
 * (8 kB of the C62's 16 kB zero-wait DTCM; mutually exclusive with P25Speech)
 */
extern mbe_parms mbeDtcmCur, mbeDtcmPrev, mbeDtcmEnh;
extern float mbeDtcmAout[FRAME_SAMPLES];
extern void mbe_openrtxLock(void);
extern void mbe_openrtxUnlock(void);
#define curMp mbeDtcmCur
#define prevMp mbeDtcmPrev
#define prevMpEnhanced mbeDtcmEnh
#define aout mbeDtcmAout
/* The gain, live and for a saved call's playback */
struct gainState {
    float peaks[GAIN_PEAKS];
    unsigned pos;
    float gain;
};
static struct gainState live;
static stream_sample_t pcm[2 * FRAME_SAMPLES];

static volatile uint32_t statFrames;
static volatile uint32_t statErrors;
static volatile uint32_t statPlayed;
static volatile uint32_t statBusy;
static volatile uint32_t statDecodeUs;
static volatile uint32_t statDropped;   /* Frames lost to a full queue */
static volatile uint32_t statLate;      /* Output halves with none ready */
static volatile uint32_t statDelayMs;   /* Longest time queued, this period */
static volatile uint32_t statDecodeSum; /* Decode times, this period, us */
static volatile uint32_t statDecodeN;

#ifdef __ZEPHYR__
extern uint8_t mbeOpenrtxThreadStack[THREAD_STACK];
/*
 * The stack in internal RAM while the speech runs (DMR or NXDN mode), out
 * of the heap, if it has the room; else the shared one in PSRAM. Its
 * deepest path is 25.7 kB (a tone frame and a mute, -fcallgraph-info on
 * mbelib-neo); speech itself takes about 13
 */
#define SRAM_STACK (30 * 1024)
static void *sramStack;
#endif
static pthread_t thread;
static pthread_attr_t attr;
static volatile bool running;
static volatile bool stopRequest;

static unsigned queued(void)
{
    pthread_mutex_lock(&queueMutex);
    unsigned n = queueCount;
    pthread_mutex_unlock(&queueMutex);
    return n;
}

static bool pop(struct frame *f)
{
    bool ok = false;
    pthread_mutex_lock(&queueMutex);
    if (queueCount > 0) {
        *f = queue[queueHead];
        queueHead = (queueHead + 1) % QUEUE_FRAMES;
        queueCount--;
        ok = true;
    }
    pthread_mutex_unlock(&queueMutex);
    return ok;
}

static void flush(void)
{
    pthread_mutex_lock(&queueMutex);
    queueHead = queueCount = 0;
    pthread_mutex_unlock(&queueMutex);
}

/**
 * The gain for a frame, as DSD: down at once to keep the loudest of the
 * last half second at GAIN_PEAK, up by 5% a frame at most, to GAIN_MAX.
 */
static float frameGain(struct gainState *g, const float *in)
{
    float max = 0;
    for (unsigned i = 0; i < FRAME_SAMPLES; i++) {
        float a = fabsf(in[i]);
        if (a > max)
            max = a;
    }
    g->peaks[g->pos] = max;
    g->pos = (g->pos + 1) % GAIN_PEAKS;
    for (unsigned i = 0; i < GAIN_PEAKS; i++)
        if (g->peaks[i] > max)
            max = g->peaks[i];

    float want = (max > 0) ? GAIN_PEAK / max : GAIN_MAX;
    if (want > GAIN_MAX)
        want = GAIN_MAX;
    if (want < g->gain)
        g->gain = want;
    else if (want > 1.05f * g->gain)
        g->gain *= 1.05f;
    else
        g->gain = want;
    return g->gain;
}

/** Synthesized speech to int16, scaled and gained */
static void toPcm(struct gainState *g, float *a, stream_sample_t *out)
{
    static const float boostTbl[4] = { 1.0f, 1.41421356f, 2.0f, 2.0f };
    float boost = boostTbl[state.settings.digRxBoost & 3u];
    for (unsigned i = 0; i < FRAME_SAMPLES; i++)
        a[i] *= NEO_SCALE;
    float k = frameGain(g, a) * boost;
    for (unsigned i = 0; i < FRAME_SAMPLES; i++) {
        float v = a[i] * k;
        out[i] = (v > 32767.0f)  ? 32767 :
                 (v < -32768.0f) ? -32768 :
                                   (stream_sample_t)v;
    }
}

/** Decode one frame into 160 samples */
static void decode(struct frame *fr, stream_sample_t *out)
{
    mbe_process_result result;
    char ambeD[49];

#ifdef __ZEPHYR__
    uint32_t start = k_cycle_get_32();
#endif
    /*
     * Soft decisions: the FEC weighs each bit by how sure the demodulator
     * was of it, and corrects more of a weak signal than hard decisions do
     */
    const mbe_soft_bit(*soft)[24] = (const mbe_soft_bit(*)[24])fr->f;
    int errs;
    mbe_openrtxLock();
    if (fr->enc) {
        /* The FEC first, then the 49 bits decrypted, then the speech */
        memset(&result, 0, sizeof(result));
        mbe_decodeAmbe3600x2450SoftFrame(soft, ambeD, &result);
        dmrCrypt_frame(key, fr->mi, fr->idx, ambeD);
        errs = mbe_processAmbe2450Dataf(aout, &result, ambeD, &curMp, &prevMp,
                                        &prevMpEnhanced);
    } else if (fr->bp != 0) {
        memset(&result, 0, sizeof(result));
        mbe_decodeAmbe3600x2450SoftFrame(soft, ambeD, &result);
        dmrCrypt_basicPrivacy(fr->bp, ambeD);
        errs = mbe_processAmbe2450Dataf(aout, &result, ambeD, &curMp, &prevMp,
                                        &prevMpEnhanced);
    } else {
        errs = mbe_processAmbe3600x2450SoftFramef(
            aout, &result, soft, ambeD, &curMp, &prevMp, &prevMpEnhanced);
    }
    mbe_openrtxUnlock();
#ifdef __ZEPHYR__
    uint32_t us = k_cyc_to_us_floor32(k_cycle_get_32() - start);
    if (us > statDecodeUs)
        statDecodeUs = us;
    statDecodeSum += us;
    statDecodeN++;
#endif
    if (errs > 0)
        statErrors += (uint32_t)errs;
#ifdef CONFIG_TETRA_CALLREC
    /* Saved as these 49 bits, decrypted: played again by mbelib alone */
    callRec_ambe(recMode, ambeD);
#endif
    /*
     * A tone frame with errors is speech garbled into one: it beeps. A tone
     * sent (DTMF) decodes without errors on a usable signal; on a C62
     * recording the beeps were tone frames with 3 and 5 errors. Muted.
     */
    if ((result.flags & MBE_PROCESS_FLAG_TONE) && result.total_errors >= 2)
        memset(aout, 0, sizeof(aout));
    toPcm(&live, aout, out);
}

/**
 * Play queued speech until a second of silence, then release the speaker.
 */
/*
 * The emergency alarm (dmrSpeech_alert()): a two-tone siren mixed into the
 * speaker, 960 then 640 Hz, a quarter of a second each, for three seconds
 */
#define ALERT_FRAMES 150    /* 3 s */
#define ALERT_SWITCH 12     /* Frames of each tone */
#define ALERT_LEVEL 9000    /* Peak */
#define BEEP_FRAMES 10      /* 200 ms: 80 ms 1200 Hz, 40 ms gap, 80 ms 1500 Hz */
static volatile uint16_t alertFrames;
static volatile uint16_t beepFrames;
static uint32_t alertPhase; /* Playback thread only */

/** Sine of a phase, 0 to 2^32 one turn: a 16-step table, enough for an alarm */
static int32_t alertSine(uint32_t phase)
{
    static const int16_t sine[16] = { 0,     383,  707,  924,  1000, 924,
                                      707,   383,  0,    -383, -707, -924,
                                      -1000, -924, -707, -383 };
    return sine[phase >> 28];
}

/**
 * Mix the next frame of the alarm, if one is sounding, into a frame.
 *
 * @return true if a frame of it was mixed.
 */
static bool mixAlert(stream_sample_t *out)
{
    uint16_t left = alertFrames;
    if (left != 0) {
        unsigned n = ALERT_FRAMES - left;
        uint32_t hz = ((n / ALERT_SWITCH) % 2 == 0) ? 960 : 640;
        uint32_t inc = (uint32_t)(((uint64_t)hz << 32) / 8000);
        for (unsigned i = 0; i < FRAME_SAMPLES; i++) {
            int32_t v = out[i] + alertSine(alertPhase) * ALERT_LEVEL / 1000;
            alertPhase += inc;
            out[i] = (v > 32767) ? 32767 : (v < -32768) ? -32768 : v;
        }
        alertFrames = left - 1;
        return true;
    }

    uint16_t bLeft = beepFrames;
    if (bLeft != 0) {
        unsigned n = BEEP_FRAMES - bLeft;
        uint32_t hz = (n < 4u) ? 1200u : (n >= 6u) ? 1500u : 0u;
        if (hz != 0u) {
            uint32_t inc = (uint32_t)(((uint64_t)hz << 32) / 8000);
            for (unsigned i = 0; i < FRAME_SAMPLES; i++) {
                int32_t v = out[i] + alertSine(alertPhase) * ALERT_LEVEL / 1000;
                alertPhase += inc;
                out[i] = (v > 32767) ? 32767 : (v < -32768) ? -32768 : v;
            }
        }
        beepFrames = bLeft - 1;
        return true;
    }

    return false;
}

/*
 * The speaker is fed by a writer thread of its own, above everything that
 * decodes: at each 20 ms boundary of the output it copies a decoded frame
 * from a FIFO into the free half, at once. The decoder (this thread) fills
 * the FIFO at its own pace. Decoding a frame takes 11 ms on average and up
 * to 32 ms: done between the output's boundaries (as before), every frame
 * over 20 ms let the driver play a half again, and the next frame went into
 * the half being played. The speech chopped and stopped, on a clean signal,
 * with every frame counted as played in time.
 */
#define PCM_FIFO 12   /* Frames decoded ahead: 240 ms */
#define PCM_PREFILL 3 /* Before the speaker starts */
#define WRITER_STACK 2048
#define WRITER_PRIORITY (K_LOWEST_APPLICATION_THREAD_PRIO - 4)

extern int16_t mbeOpenrtxPcmFifo[PCM_FIFO * FRAME_SAMPLES];
static volatile unsigned fifoHead; /* Written by the decoder */
static volatile unsigned fifoTail; /* Written by the writer */

/* Red on the call: what is queued and decoded is dropped at once */
static volatile bool dropRequest; /* Set by the UI, taken by the decoder */
static volatile bool dropFifo;    /* Set by the decoder, taken by the writer */

static volatile pathId writerPath;
static volatile bool writerStop;
static volatile bool writerDone;
static volatile bool writerOn; /* Its stream is running */
static volatile bool decoding; /* The decoder has frames to decode */

static unsigned fifoCount(void)
{
    return fifoHead - fifoTail;
}

/** Decode one queued frame into the FIFO */
static bool decodeOne(void)
{
    struct frame f;
    if (fifoCount() >= PCM_FIFO || !pop(&f))
        return false;
    uint32_t waited = (uint32_t)getTick() - f.queuedAt;
    if (waited > statDelayMs)
        statDelayMs = waited;
    stream_sample_t *out =
        &mbeOpenrtxPcmFifo[(fifoHead % PCM_FIFO) * FRAME_SAMPLES];
    decode(&f, out);
    if (dropRequest)
        return false;
#ifdef CONFIG_REPLAY
    replay_record(recMode, out, FRAME_SAMPLES);
#endif
    __asm__ volatile("" ::: "memory"); /* The samples before the count */
    fifoHead++;
    return true;
}

/** The writer: the speaker's stream, fed from the FIFO */
static void writeSpeaker(void)
{
    memset(pcm, 0, sizeof(pcm));
    streamId stream = audioStream_start(writerPath, pcm, 2 * FRAME_SAMPLES,
                                        8000, STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (stream < 0)
        return;
    outputStream_sync(stream, false);
    writerOn = true;

    while (!writerStop && audioPath_getStatus(writerPath) == PATH_OPEN) {
        stream_sample_t *out = outputStream_getIdleBuffer(stream);
        if (out == NULL)
            break;
        if (dropFifo) {
            fifoTail = fifoHead;
            dropFifo = false;
        }
        if (fifoCount() > 0) {
            memcpy(out,
                   &mbeOpenrtxPcmFifo[(fifoTail % PCM_FIFO) * FRAME_SAMPLES],
                   FRAME_SAMPLES * sizeof(*out));
            __asm__ volatile("" ::: "memory");
            fifoTail++;
            statPlayed++;
        } else {
            memset(out, 0, FRAME_SAMPLES * sizeof(*out));
            if (decoding)
                statLate++; /* Frames waiting, none decoded in time */
        }
        mixAlert(out);
        if (!outputStream_sync(stream, true))
            break;
    }
    audioStream_stop(stream);
    writerOn = false;
}

#ifdef __ZEPHYR__
extern k_thread_stack_t mbeOpenrtxWriterStack[];
extern const size_t mbeOpenrtxWriterStackSize;
static struct k_thread writer;

static void writerMain(void *a, void *b, void *c)
{
    (void)a;
    (void)b;
    (void)c;
    writeSpeaker();
    writerDone = true;
}

static void writerInit(void)
{
}

static void writerStart(void)
{
    k_thread_create(&writer, mbeOpenrtxWriterStack, mbeOpenrtxWriterStackSize,
                    writerMain, NULL, NULL, NULL, WRITER_PRIORITY, 0,
                    K_NO_WAIT);
    k_thread_name_set(&writer, "dmrspk");
}

static void writerJoin(void)
{
    k_thread_join(&writer, K_FOREVER);
}
#else
static pthread_t writerThread;

static void *writerMain(void *arg)
{
    (void)arg;
    writeSpeaker();
    writerDone = true;
    return NULL;
}

static void writerInit(void)
{
}

static void writerStart(void)
{
    pthread_create(&writerThread, NULL, writerMain, NULL);
}

static void writerJoin(void)
{
    pthread_join(writerThread, NULL);
}
#endif

static void playBurst(void)
{
    pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_RX);
    if (audioPath_getStatus(path) != PATH_OPEN) {
        /* The speaker is taken (a replay playing): the speech is let go */
        statBusy++;
        audioPath_release(path);
        flush();
        sleepFor(0, 100);
        return;
    }

    mbe_initMbeParms(&curMp, &prevMp, &prevMpEnhanced);
    memset(&live, 0, sizeof(live));
    live.gain = GAIN_START;
    fifoHead = fifoTail = 0;
    dropRequest = false;
    dropFifo = false;
    decoding = true;
    for (int i = 0; i < PCM_PREFILL; i++)
        decodeOne(); /* A start, before the speaker runs */

    writerPath = path;
    writerStop = false;
    writerDone = false;
    writerStart();
    platform_ledOn(GREEN);

    /* Decode as frames come, until a second without speech or alarm */
    long long lastSound = getTick();
    while (!stopRequest && !writerDone
           && audioPath_getStatus(path) == PATH_OPEN) {
        if (dropRequest) {
            dropRequest = false;
            flush();
            dropFifo = true;
        }
        if (decodeOne()) {
            lastSound = getTick();
            continue;
        }
        unsigned waiting = queued();
        decoding = waiting > 0;
        if (waiting == 0 && fifoCount() == 0 && alertFrames == 0
            && beepFrames == 0
            && getTick() - lastSound >= SILENCE_FRAMES * 20)
            break;
        if (alertFrames != 0 || beepFrames != 0)
            lastSound = getTick();
        sleepFor(0, (waiting > 0) ? 2 : 5); /* FIFO full, or nothing yet */
    }

    writerStop = true;
    writerJoin();
    decoding = false;
    audioPath_release(path);
    platform_ledOff(GREEN);
}

static void *playback(void *arg)
{
    (void)arg;
#ifdef __ZEPHYR__
    /*
     * Above the UI and the other OpenRTX threads (the lowest priority, no
     * time slicing): decoding takes about half the CPU, so a screen redraw
     * at the same priority held it back until frames came late, and it never
     * caught up: speech chopped and stopping, on a clean signal. Still
     * below the DMR and NXDN receivers
     * (SPEECH_PRIORITY + 1 levels above), which lose samples if held back.
     */
    k_thread_priority_set(k_current_get(), DMR_SPEECH_PRIORITY);
#endif
    while (!stopRequest) {
        if (dropRequest) {
            dropRequest = false;
            flush();
        }
        if (queued() >= PREBUFFER_FRAMES || alertFrames != 0 || beepFrames != 0)
            playBurst();
        else
            sleepFor(0, 10);
    }
    return NULL;
}

void dmrSpeech_start(void)
{
    if (running)
        return;
    writerInit();

    flush();
    followSlot = 0xff;
    stopRequest = false;
    mbe_openrtxInitOnce();

    pthread_attr_init(&attr);
#ifdef __ZEPHYR__
    sramStack = malloc(SRAM_STACK);
    if (sramStack != NULL)
        pthread_attr_setstack(&attr, sramStack, SRAM_STACK);
    else
        pthread_attr_setstack(&attr, mbeOpenrtxThreadStack, THREAD_STACK);
#else
    pthread_attr_setstacksize(&attr, THREAD_STACK);
#endif
    running = pthread_create(&thread, &attr, playback, NULL) == 0;
#ifdef __ZEPHYR__
    if (!running) {
        free(sramStack);
        sramStack = NULL;
    }
#endif
}

void dmrSpeech_stop(void)
{
    if (!running)
        return;

    stopRequest = true;
    pthread_join(thread, NULL);
    running = false;
#ifdef __ZEPHYR__
    free(sramStack);
    sramStack = NULL;
#endif
}

void dmrSpeech_drop(void)
{
    if (!running)
        return;
    flush();
    dropFifo = true;
    dropRequest = true;
}

/**
 * One decoder plays one stream: keep to the timeslot first heard until it
 * has been quiet a moment, or two calls would be interleaved.
 *
 * @return false if the slot's speech is not to be played.
 */
static bool follow(uint8_t slot)
{
    long long now = getTick();
    if (followSlot != 0xff && slot != followSlot
        && now - followLast < FOLLOW_HOLD_MS)
        return false;
    if (slot != followSlot)
        flush();
    followSlot = slot;
    followLast = now;
    return true;
}

/** Queue a frame; on overflow the oldest goes. Queue mutex held. */
static void push(const dmrAmbeSoftFrame f, bool enc, uint8_t bp, uint8_t idx,
                 uint32_t mi)
{
    if (queueCount == QUEUE_FRAMES) {
        queueHead = (queueHead + 1) % QUEUE_FRAMES;
        queueCount--;
        statDropped++;
    }
    struct frame *q = &queue[(queueHead + queueCount) % QUEUE_FRAMES];
    memcpy(q->f, f, sizeof(dmrAmbeSoftFrame));
    q->queuedAt = (uint32_t)getTick();
    q->enc = enc;
    q->bp = bp;
    q->idx = idx;
    q->mi = mi;
    queueCount++;
    statFrames++;
}

void dmrSpeech_frames(const uint8_t *bits, const uint8_t *soft, unsigned n)
{
    if (!running || !follow(0))
        return;

    for (unsigned i = 0; i < n; i++) {
        dmrAmbeSoftFrame f;
        dmrVoice_softFrame(
            &bits[i * DMR_VOICE_FRAME_BITS],
            (soft != NULL) ? &soft[i * DMR_VOICE_FRAME_BITS] : NULL, f);
        pthread_mutex_lock(&queueMutex);
        push(f, false, 0, 0, 0);
        pthread_mutex_unlock(&queueMutex);
    }
}

void dmrSpeech_setMode(uint8_t mode)
{
    recMode = mode;
}

void dmrSpeech_burst(uint8_t slot, const uint8_t *bits, const uint8_t *soft)
{
    dmrSpeech_burstCrypt(slot, bits, soft, NULL, 0, 0);
}

void dmrSpeech_burstBp(uint8_t slot, const uint8_t *bits, const uint8_t *soft,
                       uint8_t bpKeyId)
{
    if (!running)
        return;

    if (!follow(slot))
        return;

    dmrAmbeSoftFrame frames[DMR_VOICE_FRAMES];
    dmrVoice_softFrames(bits, soft, frames);

    pthread_mutex_lock(&queueMutex);
    for (int i = 0; i < DMR_VOICE_FRAMES; i++)
        push(frames[i], false, bpKeyId, 0, 0);
    pthread_mutex_unlock(&queueMutex);
}

void dmrSpeech_burstCrypt(uint8_t slot, const uint8_t *bits,
                          const uint8_t *soft, const uint8_t *cryptKey,
                          uint32_t mi, uint8_t pos)
{
    if (!running)
        return;

    if (!follow(slot))
        return;

    dmrAmbeSoftFrame frames[DMR_VOICE_FRAMES];
    dmrVoice_softFrames(bits, soft, frames);

    pthread_mutex_lock(&queueMutex);
    if (cryptKey != NULL)
        memcpy(key, cryptKey, sizeof(key));
    for (int i = 0; i < DMR_VOICE_FRAMES; i++)
        push(frames[i], cryptKey != NULL, 0,
             (uint8_t)(pos * DMR_VOICE_FRAMES + i), mi);
    pthread_mutex_unlock(&queueMutex);
}

void dmrSpeech_alert(void)
{
    alertFrames = ALERT_FRAMES;
}

void dmrSpeech_beep(void)
{
    beepFrames = BEEP_FRAMES;
}

uint8_t dmrSpeech_followedSlot(void)
{
    uint8_t s = followSlot;
    if (s == 0xff)
        return 0xff;
    if (getTick() - followLast >= FOLLOW_HOLD_MS)
        return 0xff;
    return s;
}

void dmrSpeech_stats(uint32_t *frames, uint32_t *errors, uint32_t *played,
                     uint32_t *busy, uint32_t *decodeUs)
{
    *frames = statFrames;
    *errors = statErrors;
    *played = statPlayed;
    *busy = statBusy;
    *decodeUs = statDecodeUs;
}

void dmrSpeech_queueStats(uint32_t *dropped, uint32_t *late, uint32_t *delayMs,
                          uint32_t *decodeAvgUs)
{
    *dropped = statDropped;
    *late = statLate;
    *delayMs = statDelayMs;
    *decodeAvgUs = statDecodeN ? statDecodeSum / statDecodeN : 0;
    statDelayMs = 0;
    statDecodeSum = 0;
    statDecodeN = 0;
}

/* A saved call played again (TetraCallRec.c): its own decoder state */
static mbe_parms replayCur LARGE, replayPrev LARGE, replayEnh LARGE;
static float replayOut[FRAME_SAMPLES] LARGE;
static struct gainState replayGain;

void dmrSpeech_replayStart(void)
{
    mbe_openrtxInitOnce();
    mbe_initMbeParms(&replayCur, &replayPrev, &replayEnh);
    memset(&replayGain, 0, sizeof(replayGain));
    replayGain.gain = GAIN_START;
}

void dmrSpeech_replayFrame(const char *ambeD, stream_sample_t *out)
{
    mbe_process_result result;
    char bits[49];
    memcpy(bits, ambeD, sizeof(bits));
    memset(&result, 0, sizeof(result));
    mbe_openrtxLock();
    mbe_processAmbe2450Dataf(replayOut, &result, bits, &replayCur, &replayPrev,
                             &replayEnh);
    mbe_openrtxUnlock();
    toPcm(&replayGain, replayOut, out);
}

#else  /* CONFIG_DMR_VOICE */

void dmrSpeech_replayStart(void)
{
}

void dmrSpeech_replayFrame(const char *ambeD, int16_t *out)
{
    (void)ambeD;
    memset(out, 0, 160 * sizeof(*out));
}

void dmrSpeech_start(void)
{
}

void dmrSpeech_stop(void)
{
}

void dmrSpeech_drop(void)
{
}

void dmrSpeech_burst(uint8_t slot, const uint8_t *bits, const uint8_t *soft)
{
    (void)slot;
    (void)bits;
    (void)soft;
}

void dmrSpeech_burstBp(uint8_t slot, const uint8_t *bits, const uint8_t *soft,
                       uint8_t bpKeyId)
{
    (void)slot;
    (void)bits;
    (void)soft;
    (void)bpKeyId;
}

void dmrSpeech_burstCrypt(uint8_t slot, const uint8_t *bits,
                          const uint8_t *soft, const uint8_t *cryptKey,
                          uint32_t mi, uint8_t pos)
{
    (void)slot;
    (void)bits;
    (void)soft;
    (void)cryptKey;
    (void)mi;
    (void)pos;
}

void dmrSpeech_frames(const uint8_t *bits, const uint8_t *soft, unsigned n)
{
    (void)bits;
    (void)soft;
    (void)n;
}

void dmrSpeech_setMode(uint8_t mode)
{
    (void)mode;
}

void dmrSpeech_alert(void)
{
}

void dmrSpeech_beep(void)
{
}

uint8_t dmrSpeech_followedSlot(void)
{
    return 0xff;
}

void dmrSpeech_stats(uint32_t *frames, uint32_t *errors, uint32_t *played,
                     uint32_t *busy, uint32_t *decodeUs)
{
    *frames = *errors = *played = *busy = *decodeUs = 0;
}

void dmrSpeech_queueStats(uint32_t *dropped, uint32_t *late, uint32_t *delayMs,
                          uint32_t *decodeAvgUs)
{
    *dropped = *late = *delayMs = *decodeAvgUs = 0;
}

#endif /* CONFIG_DMR_VOICE */
