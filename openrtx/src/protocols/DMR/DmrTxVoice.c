/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "protocols/DMR/DmrTxVoice.h"

#ifdef CONFIG_DMR_TX_VOICE

#include <math.h>
#include <pthread.h>
#include <string.h>
#include <mbelib-neo/mbelib.h>
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "core/roger_beep.h"
#include "core/state.h"
#include "hwconfig.h" /* CONFIG_DMR_SECTION */
#ifdef CONFIG_DMR_TX
#include "protocols/DMR/DmrCrypt.h"
#include "protocols/DMR/DmrTx.h"
#include "protocols/DMR/DmrVoice.h"
#endif
#ifdef CONFIG_REMOTE_AUDIO
#include "interfaces/remote_audio.h"
#endif
#ifdef __ZEPHYR__
#include <zephyr/kernel.h>
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846 /* Hidden by Zephyr's _ANSI_SOURCE */
#endif

#define FRAME_SAMPLES 160 /* 20 ms at 8 kHz */

static volatile uint8_t txBpKey = 0;

void dmrTxVoice_setBpKey(uint8_t keyId)
{
    txBpKey = keyId;
}
/*
 * The microphone is taken at the DSP's 48 kHz and brought to 8 kHz here,
 * through a low-pass filter: the audio driver's own 8 kHz keeps every sixth
 * sample with no filter, and the microphone's sound above 4 kHz folded back
 * into the speech as a harsh, gargling noise.
 */
#define MIC_RATE 48000
#define DECIM (MIC_RATE / 8000)
#define MIC_FRAME (FRAME_SAMPLES * DECIM)
#define FIR_TAPS 160       /* Hamming windowed sinc */
#define FIR_CUTOFF 3600.0f /* Hz: -6 dB; flat to 3.3 kHz, -32 dB at 4 kHz */
/*
 * High-pass filter (280 Hz, 2nd-order Butterworth, DM32-style): removes
 * handling rumble, wind and low hum that waste AMBE/IMBE vocoder bits.
 */
#define HPF_HZ 280.0f
/* Above this, the level is eased toward full scale rather than clipped */
#define SOFT_KNEE 0.72f
/*
 * Automatic gain on the microphone (TX-only, tuned for crisp digital voice):
 * max 16x prevents background hiss pumping between words; target 0.65 gives
 * strong, clear modulation; gentle noise gate silences room noise.
 */
#define AGC_PEAK 0.65f
#define AGC_MIN 1.0f
#define AGC_MAX 16.0f
#define AGC_START 6.0f
#define AGC_RISE 1.02f
#define AGC_PEAKS 25
#define MIC_GATE_THRESH 0.0045f
#define QUEUE_FRAMES \
    48 /* 960 ms: the speech left at the end and a roger beep */
/*
 * The encoder keeps about 22 kB on the stack in its quantizer, 36 kB at
 * most down its deepest calls (clang -fstack-usage, x86-64): as the
 * decoder's thread (DmrSpeech.c), 48 kB, in PSRAM
 */
#define THREAD_STACK (48 * 1024)

#ifdef CONFIG_DMR_SECTION
#define LARGE __attribute__((section(CONFIG_DMR_SECTION)))
#else
#define LARGE
#endif

/* Queue from the encoding thread to the rtx thread */
static pthread_mutex_t queueMutex = PTHREAD_MUTEX_INITIALIZER;
/* Each frame's bits before FEC: 49 for AMBE+2 (DMR/NXDN/YSF), 88 for IMBE */
#define VOICE_BITS_MAX 88
typedef char ambeBits[49];
typedef char voiceBits[VOICE_BITS_MAX];
static voiceBits queue[QUEUE_FRAMES] LARGE;
static unsigned queueHead;
static unsigned queueCount;
enum txVoiceCodec {
    CODEC_AMBE2450 = 0,
    CODEC_IMBE4400 = 1,
    CODEC_AMBE2400 = 2,
};
static enum txVoiceCodec codecMode;

/* Encoding thread only. The encoder is made once and kept: mbelib-neo's
 * allocator on the C62 never frees (lib/mbelib-neo/openrtx_alloc.c) */
static mbe_ambe2450_encoder *encoder;
static bool encoderFailed;
#ifdef CONFIG_P25_TX_VOICE
static mbe_imbe4400_encoder *imbeEncoder;
static bool imbeEncoderFailed;
#endif
#ifdef CONFIG_DSTAR_TX_VOICE
static mbe_ambe2400_encoder *dstarEncoder;
static bool dstarEncoderFailed;
#endif
#ifdef __ZEPHYR__
/* Shared DTCM vocoder scratchpad and 48 kB PSRAM stack (openrtx_alloc.c):
 * RX speech decoders stop before TX voice starts, never concurrent. */
extern mbe_parms mbeDtcmCur, mbeDtcmPrev, mbeDtcmEnh;
extern uint8_t mbeOpenrtxThreadStack[THREAD_STACK];
extern void mbe_openrtxInitOnce(void);
#define curMp mbeDtcmCur
#define prevMp mbeDtcmPrev
#define prevMpEnhanced mbeDtcmEnh
#else
static mbe_parms curMp LARGE, prevMp LARGE, prevMpEnhanced LARGE;
#endif
static float in[FRAME_SAMPLES] LARGE;
static stream_sample_t micBuf[2 * MIC_FRAME] LARGE __attribute__((aligned(4)));
/* In RAM: the filter runs on every sample (about 1.3 M multiplies a second) */
static float firTaps[FIR_TAPS];
static float firHist[2 * FIR_TAPS]; /* Each sample twice: no wrapping */
static unsigned firPos;
static unsigned firPhase;
static float hpB0, hpB1, hpB2, hpA1, hpA2; /* High-pass, normalised */
static float hpX1, hpX2, hpY1, hpY2;
static unsigned inFill;

/* Ending a call (dmrTxVoice_finish()): the encoding thread's side */
static uint16_t tail[ROGER_BEEP_MAX_FRAMES]; /* Tones, Hz, one per frame */
static volatile size_t tailLen;
/*
 * Level of the tones: AD of AMBE+2 tone frames (TIA-102.BABA-1 7.2), 127 for
 * -2.5 dB of full scale, 0.71 dB a step: 110 is about -14.6 dB, a sine of a
 * third of full scale, as loud as the speech after the gain
 */
#define TONE_AD 110
/* Tone IDs of single tones: 31.25 Hz each, from 7 to 122 */
#define TONE_STEP_HZ 31.25f
#define TONE_ID_MIN 7
#define TONE_ID_MAX 122
static volatile bool finishRequest; /* Set by the rtx thread */
static volatile bool finished;      /* The last frame is queued */
static voiceBits quietFrame LARGE;  /* Silence encoded: pads the last burst */
static ambeBits silentBits; /* DMR's silence frame: fills a burst late */
static volatile bool quietKnown;

static volatile uint32_t statFrames;
static volatile uint32_t statUnderruns;
static volatile uint32_t statEncodeUs;
static volatile uint32_t statMicPeak; /* Before the gain */
static volatile uint64_t statMicSquares;
static volatile uint32_t statMicSamples;
static volatile float statGain;
static float agcPeaks[AGC_PEAKS];
static unsigned agcPos;
static float agcGain;

static pthread_t thread;
static pthread_attr_t attr;
static pathId micPath = -1;
#ifdef CONFIG_REMOTE_AUDIO
static bool remote; /* This call's speech is the computer's, at 8 kHz */
#endif
static volatile bool running;
static volatile bool stopRequest;

static void push(const char *f, size_t nbits)
{
    pthread_mutex_lock(&queueMutex);
    /* On overflow drop the oldest frame */
    if (queueCount == QUEUE_FRAMES) {
        queueHead = (queueHead + 1) % QUEUE_FRAMES;
        queueCount--;
    }
    unsigned dst = (queueHead + queueCount) % QUEUE_FRAMES;
    if (nbits < sizeof(voiceBits))
        memset(queue[dst], 0, sizeof(voiceBits));
    memcpy(queue[dst], f, nbits);
    queueCount++;
    pthread_mutex_unlock(&queueMutex);
}

/** The low-pass filter, cut off at FIR_CUTOFF, unity gain */
static void firInit(void)
{
    float sum = 0;
    for (int n = 0; n < FIR_TAPS; n++) {
        float t = (float)n - (float)(FIR_TAPS - 1) / 2.0f;
        float x = 2.0f * (float)M_PI * FIR_CUTOFF / MIC_RATE * t;
        float sinc = (fabsf(x) < 1e-6f) ? 1.0f : sinf(x) / x;
        float w = 0.54f - 0.46f * cosf(2.0f * (float)M_PI * n / (FIR_TAPS - 1));
        firTaps[n] = sinc * w;
        sum += firTaps[n];
    }
    for (int n = 0; n < FIR_TAPS; n++)
        firTaps[n] /= sum;
    memset(firHist, 0, sizeof(firHist));
    firPos = firPhase = 0;

    /* RBJ's high-pass biquad, Q 1/sqrt(2) */
    float w0 = 2.0f * (float)M_PI * HPF_HZ / 8000.0f;
    float alpha = sinf(w0) / (2.0f * 0.70710678f);
    float c = cosf(w0);
    float a0 = 1.0f + alpha;
    hpB0 = (1.0f + c) / 2.0f / a0;
    hpB1 = -(1.0f + c) / a0;
    hpB2 = hpB0;
    hpA1 = -2.0f * c / a0;
    hpA2 = (1.0f - alpha) / a0;
    hpX1 = hpX2 = hpY1 = hpY2 = 0;
    inFill = 0;
}

/** One 48 kHz sample in; true with an 8 kHz sample out in *y */
static bool decimate(stream_sample_t x, float *y)
{
    float v = (float)x / 32768.0f;
    firHist[firPos] = v;
    firHist[firPos + FIR_TAPS] = v;
    firPos = (firPos + 1) % FIR_TAPS;
    if (++firPhase < DECIM)
        return false;
    firPhase = 0;

    /* firHist[firPos] onwards: the last FIR_TAPS samples, oldest first */
    const float *h = &firHist[firPos];
    float acc = 0;
    for (int k = 0; k < FIR_TAPS; k++)
        acc += firTaps[k] * h[k];

    /* Then the high-pass filter */
    float out = hpB0 * acc + hpB1 * hpX1 + hpB2 * hpX2 - hpA1 * hpY1
              - hpA2 * hpY2;
    hpX2 = hpX1;
    hpX1 = acc;
    hpY2 = hpY1;
    hpY1 = out;
    *y = out;
    return true;
}

/** The high-pass filter alone: for speech already at 8 kHz */
static float highPass(float acc)
{
    float out = hpB0 * acc + hpB1 * hpX1 + hpB2 * hpX2 - hpA1 * hpY1
              - hpA2 * hpY2;
    hpX2 = hpX1;
    hpX1 = acc;
    hpY2 = hpY1;
    hpY1 = out;
    return out;
}

/** A level eased above SOFT_KNEE toward full scale, never past it */
static float softLimit(float v)
{
    float a = (v < 0) ? -v : v;
    if (a <= SOFT_KNEE)
        return v;
    float over = (a - SOFT_KNEE) / (1.0f - SOFT_KNEE);
    float eased = SOFT_KNEE + (1.0f - SOFT_KNEE) * over / (1.0f + over);
    return (v < 0) ? -eased : eased;
}

/** Encode the frame in in[] as it is (no gain), and queue it */
static void encodeRaw(bool quiet);

/** Encode the frame of 8 kHz microphone samples in in[] */
static void encode(void)
{
    for (unsigned i = 0; i < FRAME_SAMPLES; i++) {
        int32_t raw = (int32_t)(in[i] * 32768.0f);
        uint32_t mag = (uint32_t)(raw < 0 ? -raw : raw);
        if (mag > statMicPeak)
            statMicPeak = mag;
        statMicSquares += (uint64_t)((int64_t)raw * raw);
        statMicSamples++;
    }

    /* Gentle voice presence boost (pre-emphasis 1..3 kHz) for vocoder clarity */
    static float preEmphPrev = 0.0f;
    float framePeak = 0.0f;
    for (unsigned i = 0; i < FRAME_SAMPLES; i++) {
        float x = in[i];
        float y = (x - 0.32f * preEmphPrev) * 1.15f;
        preEmphPrev = x;
        in[i] = y;
        float a = (y < 0) ? -y : y;
        if (a > framePeak)
            framePeak = a;
    }

    /* Soft microphone noise gate: avoids pumping room noise into AMBE babble */
    float gateScale = 1.0f;
    if (framePeak < MIC_GATE_THRESH) {
        gateScale = (framePeak / MIC_GATE_THRESH);
        gateScale *= gateScale;
    }

    /* Gain: 0 = Auto AGC, 1 = 4x, 2 = 8x, 3 = 16x */
    uint8_t micMode = state.settings.digMicGain;
    float gain;
    if (micMode == 0u) {
        float max = framePeak;
        if (framePeak >= MIC_GATE_THRESH) {
            agcPeaks[agcPos] = max;
            agcPos = (agcPos + 1) % AGC_PEAKS;
        }
        for (unsigned i = 0; i < AGC_PEAKS; i++)
            if (agcPeaks[i] > max)
                max = agcPeaks[i];
        float want = (max > MIC_GATE_THRESH) ? AGC_PEAK / max : AGC_START;
        if (want > AGC_MAX)
            want = AGC_MAX;
        if (want < AGC_MIN)
            want = AGC_MIN;
        if (want < agcGain)
            agcGain = want;
        else if (want > AGC_RISE * agcGain)
            agcGain *= AGC_RISE;
        else
            agcGain = want;
        gain = agcGain;
    } else {
        static const float fixedGain[4] = { 8.0f, 4.0f, 8.0f, 16.0f };
        gain = (micMode <= 3u) ? fixedGain[micMode] : 16.0f;
        agcGain = gain;
    }
    statGain = gain;

    float totalGain = gain * gateScale;
    for (unsigned i = 0; i < FRAME_SAMPLES; i++)
        in[i] = softLimit(in[i] * totalGain);

    encodeRaw(false);
}

static void encodeRaw(bool quiet)
{
    voiceBits f;
    size_t nbits = (codecMode == CODEC_IMBE4400) ? 88u : 49u;
    int rc;
#ifdef __ZEPHYR__
    uint32_t start = k_cycle_get_32();
#endif
#ifdef CONFIG_P25_TX_VOICE
    if (codecMode == CODEC_IMBE4400)
        rc = mbe_encodeImbe4400Parms(imbeEncoder, in, f, &curMp, &prevMp);
    else
#endif
#ifdef CONFIG_DSTAR_TX_VOICE
    if (codecMode == CODEC_AMBE2400)
        rc = mbe_encodeAmbe2400Parms(dstarEncoder, in, f, &curMp, &prevMp);
    else
#endif
        rc = mbe_encodeAmbe2450Parms(encoder, in, f, &curMp, &prevMp);
    if (rc < 0)
        return;
    mbe_moveMbeParms(&curMp, &prevMp);
#ifdef __ZEPHYR__
    uint32_t us = k_cyc_to_us_floor32(k_cycle_get_32() - start);
    if (us > statEncodeUs)
        statEncodeUs = us;
#endif
    if (quiet && !quietKnown) {
        memcpy(quietFrame, f, nbits);
        quietKnown = true;
    }
    push(f, nbits);
    statFrames++;
}

/**
 * An AMBE+2 tone frame (TIA-102.BABA-1 7.2, Table 10), as mbelib-neo's
 * encoder packs them (ambe2450_enc_pack_tone()): u0 = 63 then AD(6..1), the
 * tone ID four times from bit 12, AD(0) at bit 44. Decoders play it as a
 * clean tone: a speech encoder given a tone makes a buzz of it.
 *
 * @param hz: frequency, 0 for silence (the lowest level).
 * @param ambeD: the frame's 49 bits.
 */
static void toneFrame(uint16_t hz, ambeBits ambeD)
{
    int ad = (hz != 0) ? TONE_AD : 0;
    int id = (int)((float)hz / TONE_STEP_HZ + 0.5f);
    if (id < TONE_ID_MIN)
        id = TONE_ID_MIN;
    if (id > TONE_ID_MAX)
        id = TONE_ID_MAX;

    memset(ambeD, 0, sizeof(ambeBits));
    for (int i = 0; i < 6; i++) {
        ambeD[i] = 1;
        ambeD[6 + i] = (char)((ad >> (6 - i)) & 1);
    }
    for (int i = 0; i < 32; i++)
        ambeD[12 + i] = (char)((id >> (7 - (i % 8))) & 1);
    ambeD[44] = (char)(ad & 1);
}

/**
 * The end of a call: silence encoded to flush the encoder (its analysis lags
 * by 10 ms), which also fills the last voice burst, then the roger beep as
 * tone frames.
 */
static void encodeTail(void)
{
    memset(in, 0, sizeof(in));
    encodeRaw(true);

    size_t len = tailLen;
    if (codecMode != CODEC_AMBE2450) {
        float phase = 0.0f;
        for (size_t i = 0; i < len; i++) {
            if (tail[i] == 0) {
                memset(in, 0, sizeof(in));
                phase = 0.0f;
            } else {
                float step = 2.0f * (float)M_PI * (float)tail[i] / 8000.0f;
                for (unsigned k = 0; k < FRAME_SAMPLES; k++) {
                    in[k] = 0.35f * sinf(phase);
                    phase += step;
                    if (phase >= 2.0f * (float)M_PI)
                        phase -= 2.0f * (float)M_PI;
                }
            }
            encodeRaw(false);
        }
        return;
    }
    for (size_t i = 0; i < len; i++) {
        ambeBits f;
        toneFrame(tail[i], f);
        push(f, sizeof(ambeBits));
        statFrames++;
    }
}

/**
 * DMR's silence frame as bits, for a burst the encoder is late for. Here, on
 * the encoding thread: mbelib-neo's decoder needs more stack than the rtx
 * thread's (it overflowed there).
 */
#ifdef CONFIG_DMR_TX
static void silentInit(void)
{
    static uint8_t speech[216], burst[264];
    static dmrAmbeFrame frames[DMR_VOICE_FRAMES];

    dmrTx_silence(speech);
    memcpy(&burst[0], &speech[0], 108);
    memset(&burst[108], 0, 48);
    memcpy(&burst[156], &speech[108], 108);
    dmrVoice_frames(burst, frames);
    mbe_decodeAmbe3600x2450Frame(frames[0], silentBits, NULL);
}
#endif

#ifdef CONFIG_REMOTE_AUDIO
/**
 * The computer's speech (remote_audio.h): 20 ms frames already at 8 kHz,
 * high-passed and encoded as the microphone's are.
 */
static void encodeRemote(void)
{
    static int16_t pcm[FRAME_SAMPLES];

    while (!stopRequest) {
        if (finishRequest) {
            encodeTail();
            finished = true;
            return;
        }
        remoteAudio_read(pcm, FRAME_SAMPLES);
        for (unsigned i = 0; i < FRAME_SAMPLES; i++)
            in[i] = highPass((float)pcm[i] / 32768.0f);
        encode();
    }
    finished = true;
}
#endif

static void *encodeThread(void *arg)
{
    (void)arg;
#ifdef CONFIG_DMR_TX
    if (codecMode == CODEC_AMBE2450)
        silentInit();
#endif
    firInit();
#ifdef CONFIG_REMOTE_AUDIO
    if (remote) {
        encodeRemote();
        return NULL;
    }
#endif

    streamId stream = audioStream_start(micPath, micBuf, 2 * MIC_FRAME,
                                        MIC_RATE,
                                        STREAM_INPUT | BUF_CIRC_DOUBLE);
    if (stream < 0) {
        finished = true;
        return NULL;
    }

    while (!stopRequest && audioPath_getStatus(micPath) == PATH_OPEN) {
        if (finishRequest) {
            encodeTail();
            finished = true;
            break;
        }
        dataBlock_t audio = inputStream_getData(stream);
        if (audio.data == NULL || audio.len == 0)
            break;
        /* Each block is one half of the buffer: 20 ms, one frame */
        for (size_t i = 0; i < audio.len; i++) {
            float y;
            if (!decimate(audio.data[i], &y))
                continue;
            in[inFill++] = y;
            if (inFill == FRAME_SAMPLES) {
                encode();
                inFill = 0;
            }
        }
    }

    audioStream_terminate(stream);
    /* Ended otherwise (stopped, the path taken): nothing more will come */
    finished = true;
    return NULL;
}

static bool startCommon(enum txVoiceCodec mode)
{
    if (running)
        return true;

#ifdef __ZEPHYR__
    mbe_openrtxInitOnce();
#endif
    codecMode = mode;
    switch (mode) {
        case CODEC_IMBE4400:
#ifdef CONFIG_P25_TX_VOICE
            if (imbeEncoderFailed)
                return false;
            if (imbeEncoder == NULL) {
                imbeEncoder = mbe_imbe4400EncoderAlloc();
                if (imbeEncoder == NULL) {
                    imbeEncoderFailed = true;
                    return false;
                }
            }
            mbe_imbe4400EncoderReset(imbeEncoder);
            break;
#else
            return false;
#endif
        case CODEC_AMBE2400:
#ifdef CONFIG_DSTAR_TX_VOICE
            if (dstarEncoderFailed)
                return false;
            if (dstarEncoder == NULL) {
                dstarEncoder = mbe_ambe2400EncoderAlloc();
                if (dstarEncoder == NULL) {
                    dstarEncoderFailed = true;
                    return false;
                }
            }
            mbe_ambe2400EncoderReset(dstarEncoder);
            break;
#else
            return false;
#endif
        case CODEC_AMBE2450:
#if defined(CONFIG_DMR_VOICE) || defined(CONFIG_YSF_VOICE)
            if (encoderFailed)
                return false;
            if (encoder == NULL) {
                encoder = mbe_ambe2450EncoderAlloc();
                if (encoder == NULL) {
                    encoderFailed = true;
                    return false;
                }
            }
            mbe_ambe2450EncoderReset(encoder);
            break;
#else
            return false;
#endif
        default:
            return false;
    }
    mbe_initMbeParms(&curMp, &prevMp, &prevMpEnhanced);

    pthread_mutex_lock(&queueMutex);
    queueHead = queueCount = 0;
    pthread_mutex_unlock(&queueMutex);
    statFrames = statUnderruns = statEncodeUs = 0;
    statMicPeak = statMicSamples = 0;
    statMicSquares = 0;
    memset(agcPeaks, 0, sizeof(agcPeaks));
    agcPos = 0;
    agcGain = statGain = AGC_START;
    tailLen = 0;
    finishRequest = false;
    finished = false;
    quietKnown = false;

#ifdef CONFIG_REMOTE_AUDIO
    /* A computer's PTT: its speech, not the microphone */
    remote = remoteAudio_active();
    if (remote)
        micPath = -1;
    else
#endif
        micPath = audioPath_request(SOURCE_MIC, SINK_MCU, PRIO_TX);
#ifdef CONFIG_REMOTE_AUDIO
    if (micPath < 0 && !remote)
        return false;
#else
    if (micPath < 0)
        return false;
#endif

    stopRequest = false;
    pthread_attr_init(&attr);
#ifdef __ZEPHYR__
    pthread_attr_setstack(&attr, mbeOpenrtxThreadStack, THREAD_STACK);
#else
    pthread_attr_setstacksize(&attr, THREAD_STACK);
#endif
    running = pthread_create(&thread, &attr, encodeThread, NULL) == 0;
    if (!running) {
        audioPath_release(micPath);
        micPath = -1;
    }
    return running;
}

bool dmrTxVoice_start(void)
{
    return startCommon(CODEC_AMBE2450);
}

bool dmrTxVoice_startImbe(void)
{
    return startCommon(CODEC_IMBE4400);
}

bool dmrTxVoice_startDstar(void)
{
    return startCommon(CODEC_AMBE2400);
}

void dmrTxVoice_stop(void)
{
    if (!running)
        return;

    stopRequest = true;
    pthread_join(thread, NULL);
    running = false;
    audioPath_release(micPath);
    micPath = -1;
}

/**
 * Take n frames from the queue; the last ones of a call are padded with
 * silence.
 *
 * @return false if they are not ready.
 */
static bool takeRaw(void *dst, size_t elemSize, unsigned n)
{
    uint8_t *out = (uint8_t *)dst;
    pthread_mutex_lock(&queueMutex);
    bool last = finished && (queueCount > 0);
    bool ready = running && ((queueCount >= n) || last);
    if (ready) {
        for (unsigned i = 0; i < n; i++) {
            if (queueCount == 0) {
                if (quietKnown)
                    memcpy(out + i * elemSize, quietFrame, elemSize);
                else if (i > 0)
                    memcpy(out + i * elemSize, out + (i - 1) * elemSize,
                           elemSize);
                else
                    memset(out + i * elemSize, 0, elemSize);
                continue;
            }
            memcpy(out + i * elemSize, queue[queueHead], elemSize);
            queueHead = (queueHead + 1) % QUEUE_FRAMES;
            queueCount--;
        }
    }
    pthread_mutex_unlock(&queueMutex);
    return ready;
}

static bool take(ambeBits *bits, unsigned n)
{
    return takeRaw(bits, sizeof(ambeBits), n);
}

bool dmrTxVoice_frames49(char bits[5][49])
{
    if (codecMode != CODEC_AMBE2450 || !takeRaw(bits, 49, 5)) {
        statUnderruns++;
        return false;
    }
    return true;
}

#ifdef CONFIG_P25_TX_VOICE
static void linearToImbe(int lin, uint8_t *vec, uint8_t *bit)
{
    static const uint8_t base[8] = { 0, 23, 46, 69, 92, 107, 122, 137 };
    static const uint8_t len[8] = { 23, 23, 23, 23, 15, 15, 15, 7 };

    for (int u = 0; u < 8; u++) {
        if (lin < (int)(base[u] + len[u])) {
            *vec = (uint8_t)u;
            *bit = (uint8_t)((len[u] - 1) - (lin - base[u]));
            return;
        }
    }
    *vec = 7u;
    *bit = 0u;
}

static void imbePackFrame(const char imbeFr[8][23], uint8_t out[18])
{
    memset(out, 0, 18);
    for (int d = 0; d < 72; d++) {
        int col = d / 3;
        int pair = d % 3;
        int linA = (2 * pair) * 24 + col;
        int linB = (2 * pair + 1) * 24 + col;
        int linMsb = ((col & 1) == 0) ? linA : linB;
        int linLsb = ((col & 1) == 0) ? linB : linA;
        uint8_t vM, bM, vL, bL;
        linearToImbe(linMsb, &vM, &bM);
        linearToImbe(linLsb, &vL, &bL);
        uint8_t dibit =
            (uint8_t)(((imbeFr[vM][bM] & 1) << 1) | (imbeFr[vL][bL] & 1));
        out[d >> 2] |= (uint8_t)(dibit << (6 - 2 * (d & 3)));
    }
}

bool dmrTxVoice_framesImbe(uint8_t frames[9][18])
{
    static voiceBits bits[9];
    static char imbeFr[8][23];

    if (codecMode != CODEC_IMBE4400 || !takeRaw(bits, 88, 9)) {
        statUnderruns++;
        return false;
    }
    for (int i = 0; i < 9; i++) {
        mbe_encodeImbe7200x4400Frame(bits[i], imbeFr);
        imbePackFrame(imbeFr, frames[i]);
    }
    return true;
}
#else
bool dmrTxVoice_framesImbe(uint8_t frames[9][18])
{
    (void)frames;
    return false;
}
#endif

#ifdef CONFIG_DSTAR_TX_VOICE
bool dmrTxVoice_framesDstar(uint8_t bytes[9])
{
    static char bits[49];
    static char ambeFr[4][24];

    if (codecMode != CODEC_AMBE2400 || !takeRaw(bits, 49, 1)) {
        statUnderruns++;
        return false;
    }
    mbe_encodeAmbe3600x2400Frame(bits, ambeFr);
    mbe_encodeDStarDVData(ambeFr, bytes);
    return true;
}
#else
bool dmrTxVoice_framesDstar(uint8_t bytes[9])
{
    (void)bytes;
    return false;
}
#endif

#ifdef CONFIG_DMR_TX
bool dmrTxVoice_frames72(uint8_t *vch)
{
    /* Static: the rtx thread calls this, and its stack is small */
    static ambeBits bits[4];
    static dmrAmbeFrame frame;

    if (!take(bits, 4)) {
        statUnderruns++;
        return false;
    }
    for (int i = 0; i < 4; i++) {
        mbe_encodeAmbe3600x2450Frame(bits[i], frame);
        dmrVoice_packFrame(frame, &vch[i * DMR_VOICE_FRAME_BITS]);
    }
    return true;
}

bool dmrTxVoice_burst(uint8_t *speech, const uint8_t *key, uint32_t mi,
                      unsigned pos)
{
    /* Static: the rtx thread calls this, and its stack is small */
    static ambeBits bits[DMR_VOICE_FRAMES];
    static dmrAmbeFrame frames[DMR_VOICE_FRAMES];

    bool ready = take(bits, DMR_VOICE_FRAMES);

    if (!ready) {
        statUnderruns++;
        /* Clear calls send DMR's silence burst; encrypted ones encrypt it */
        if (key == NULL && txBpKey == 0)
            return false;
        for (int i = 0; i < DMR_VOICE_FRAMES; i++)
            memcpy(bits[i], silentBits, sizeof(ambeBits));
    }

    for (int i = 0; i < DMR_VOICE_FRAMES; i++) {
        if (key != NULL)
            dmrCrypt_frame(key, mi, pos * DMR_VOICE_FRAMES + i, bits[i]);
        else if (txBpKey != 0)
            dmrCrypt_basicPrivacy(txBpKey, bits[i]);
        mbe_encodeAmbe3600x2450Frame(bits[i], frames[i]);
    }
    dmrVoice_pack(frames, speech);
    return true;
}
#else
bool dmrTxVoice_frames72(uint8_t *vch)
{
    (void)vch;
    return false;
}

bool dmrTxVoice_burst(uint8_t *speech, const uint8_t *key, uint32_t mi,
                      unsigned pos)
{
    (void)speech;
    (void)key;
    (void)mi;
    (void)pos;
    return false;
}
#endif

void dmrTxVoice_finish(const uint16_t *tones, size_t n)
{
    if (!running || finishRequest)
        return;
    if (n > ROGER_BEEP_MAX_FRAMES)
        n = ROGER_BEEP_MAX_FRAMES;
    if (n > 0)
        memcpy(tail, tones, n * sizeof(uint16_t));
    tailLen = n;
    finishRequest = true;
}

bool dmrTxVoice_drained(void)
{
    if (!running)
        return true;
    pthread_mutex_lock(&queueMutex);
    bool empty = (queueCount == 0);
    pthread_mutex_unlock(&queueMutex);
    return finished && empty;
}

void dmrTxVoice_stats(uint32_t *frames, uint32_t *underruns, uint32_t *encodeUs)
{
    *frames = statFrames;
    *underruns = statUnderruns;
    *encodeUs = statEncodeUs;
}

void dmrTxVoice_micLevel(uint32_t *peak, uint32_t *rms, uint32_t *gain)
{
    *gain = (uint32_t)(statGain + 0.5f);
    *peak = statMicPeak;
    uint32_t n = statMicSamples;
    uint64_t mean = n ? statMicSquares / n : 0;
    uint32_t r = 0;
    while ((uint64_t)(r + 1) * (r + 1) <= mean)
        r++;
    *rms = r;
}

#else  /* CONFIG_DMR_TX_VOICE */

void dmrTxVoice_finish(const uint16_t *tones, size_t n)
{
    (void)tones;
    (void)n;
}

bool dmrTxVoice_drained(void)
{
    return true;
}

bool dmrTxVoice_start(void)
{
    return false;
}

bool dmrTxVoice_startImbe(void)
{
    return false;
}

bool dmrTxVoice_startDstar(void)
{
    return false;
}

void dmrTxVoice_stop(void)
{
}

bool dmrTxVoice_burst(uint8_t *speech, const uint8_t *key, uint32_t mi,
                      unsigned pos)
{
    (void)speech;
    (void)key;
    (void)mi;
    (void)pos;
    return false;
}

bool dmrTxVoice_frames72(uint8_t *vch)
{
    (void)vch;
    return false;
}

bool dmrTxVoice_frames49(char bits[5][49])
{
    (void)bits;
    return false;
}

bool dmrTxVoice_framesImbe(uint8_t frames[9][18])
{
    (void)frames;
    return false;
}

bool dmrTxVoice_framesDstar(uint8_t bytes[9])
{
    (void)bytes;
    return false;
}

void dmrTxVoice_stats(uint32_t *frames, uint32_t *underruns, uint32_t *encodeUs)
{
    *frames = *underruns = *encodeUs = 0;
}

void dmrTxVoice_micLevel(uint32_t *peak, uint32_t *rms, uint32_t *gain)
{
    *peak = *rms = *gain = 0;
}

#endif /* CONFIG_DMR_TX_VOICE */
