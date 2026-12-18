/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#ifdef __ZEPHYR__
#include <zephyr/kernel.h>
#endif
#include <string.h>
#include "hwconfig.h"
#include "interfaces/audio.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "interfaces/radio.h"
#include "protocols/DMR/DmrLink.h"
#ifdef C62_BASEBAND_DUMP_TRIGGER
#include "drivers/audio/baseband_dump_c62.h"
#endif
#ifdef CONFIG_DMR_TX
#include "protocols/DMR/DmrMod.h"
#include "protocols/DMR/DmrTx.h"
#include "protocols/DMR/DmrTxVoice.h"
#include "protocols/M17/DSP.hpp"
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "core/state.h"
#ifdef CONFIG_ROGER_BEEP
#include "core/roger_beep.h"
#endif
#ifdef CONFIG_VOX
#include "core/vox.h"
#endif
#endif
#if defined(PLATFORM_C62) && (defined(CONFIG_DMR_TX) || defined(CONFIG_DMR_VOICE))
#include "drivers/audio/csk6_codec.h"
#endif
#include "protocols/DMR/DmrCrypt.h"
#include "protocols/DMR/DmrSpeech.h"
#include "protocols/DMR/DmrStatus.h"
#include "core/state.h"
#include "core/replay.h"
#include "rtx/rtx.h"
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#endif
#include "rtx/OpMode_DMR.hpp"
#ifdef CONFIG_TETRA_LOG
#include "protocols/TETRA/TetraLog.h"
#endif

/* 30 ms per half buffer: one timeslot */
#define HALF_SAMPLES 1440

/* Samples dropped after starting: the receiver and audio path settle */
#define SETTLE_SAMPLES (DMR_DEMOD_IN_RATE / 10)

/* Signal summary in the log this often, ms */
#define LOG_SIGNAL_MS 10000

/*
 * The receive log is the TETRA one (same UART and history): DMR lines start
 * with "dmr".
 */
#ifdef CONFIG_TETRA_LOG
#define DLOG(...) tetraLog_printf(getTick(), __VA_ARGS__)
#else
#define DLOG(...) \
    do {          \
    } while (0)
#endif

/*
 * Large state: static, there is only one DMR mode. The sample buffer is
 * also NXDN's (OpMode_NXDN.cpp): one mode runs at a time, and RAM is short
 */
#ifdef CONFIG_DMR_SECTION
int16_t dmrBaseband[2 * HALF_SAMPLES]
    __attribute__((section(CONFIG_DMR_SECTION), aligned(4)));
#else
int16_t dmrBaseband[2 * HALF_SAMPLES] __attribute__((aligned(4)));
#endif
#define baseband dmrBaseband
#ifdef CONFIG_DMR_SECTION
static struct dmrLink receiver __attribute__((section(CONFIG_DMR_SECTION)));
#else
static struct dmrLink receiver;
#endif
#ifdef CONFIG_DMR_TX
/*
 * Transmission (C62_DMR_TX): on PTT or VOX, a group call as a mobile in
 * simplex, to the talkgroup, from the ID and on the colour code of Settings
 * > DMR: the voice LC header three times, voice superframes while keyed and
 * until the speech said by then and the roger beep are sent, then the
 * terminator twice. The voice bursts carry the microphone's speech
 * (DmrTxVoice.h), or silence without C62_DMR_VOICE or while the encoder is
 * behind; the headers give it 180 ms to get ahead. A talk permit tone plays
 * in the speaker before a call keyed with PTT.
 * The carrier stays on for the whole call, on any frequency the radio tunes:
 * staying within your licence is up to you.
 */
#define TX_HEADERS 3
#define TX_TERMINATORS 2
/* Longest wait, once let go, for the rest of the speech and the roger beep */
#define TX_FINISH_MAX_MS 3000
/* Outer deviation 1944 Hz, as M17's 2400 Hz is reached (Modulator.cpp:
 * symbols times 23000 through its filter), scaled */
#define M17_RRC_GAIN 23000.0f
#define DMR_OVER_M17 (1944.0f / 2400.0f)

/* Shared with NXDN's transmitter (OpMode_NXDN.cpp): one mode at a time */
#ifdef CONFIG_DMR_SECTION
int16_t dmrTxBuffer[2 * DMR_MOD_PERIOD_SAMPLES]
    __attribute__((section(CONFIG_DMR_SECTION), aligned(4)));
#else
int16_t dmrTxBuffer[2 * DMR_MOD_PERIOD_SAMPLES];
#endif
#define txBuffer dmrTxBuffer
static struct dmrMod txMod;
static struct dmrTxCall txCall;
static unsigned txSeq;   /* Bursts sent in this call */
static unsigned txLeft;  /* Terminators still to send, once ending */
static bool txEnding;
static uint8_t txCc;     /* Colour code of this call */
static bool txFinishing; /* Let go: the rest of the speech going out */
static long long txFinishStart;
static bool txByPtt;     /* Keyed with PTT, not VOX */
static bool txEncrypted; /* Encrypted (Enhanced Privacy) */
static uint8_t txKey[DMR_CRYPT_KEY_BYTES];
static uint8_t txKeyId;
static uint32_t txMi; /* This superframe's MI */
#ifdef CONFIG_ROGER_BEEP
#ifdef CONFIG_DMR_SECTION
static int16_t txSound[TALK_PERMIT_MAX_SAMPLES]
    __attribute__((section(CONFIG_DMR_SECTION)));
#else
static int16_t txSound[TALK_PERMIT_MAX_SAMPLES];
#endif
#endif
#ifdef CONFIG_VOX
static bool voxKeyed;      /* VOX has the transmitter keyed */
static bool voxMonitoring; /* The microphone is kept captured */
static bool voxWaitQuiet;  /* After VOX_MAX_MS: not again until quiet */
static long long voxLoud;  /* Last time the microphone was loud enough */
static long long voxStart; /* When VOX keyed up */
static long long voxBusy;  /* Last time a DMR signal was heard */
#endif
static long long txStart;
static uint32_t txFreq;
static long long txLast;   /* When the last burst was handed over */
static long long txGapMax; /* Longest between two, ms: 60 if on time */
#ifdef __ZEPHYR__
static int txPrio; /* The rtx thread's own priority, raised during a call */
static bool txPrioRaised;
#endif
static pathId txPath = -1;
static streamId txStream = -1;
static stream_sample_t *txIdle;
static bool txFailed;
static void txEnd(void);
#endif

#ifdef __ZEPHYR__
/*
 * Receiving, the rtx thread is above the speech decoder too: they had the
 * same priority, no time slicing, and the decoder (about half the CPU, a
 * burst's three frames at a time) kept the receiver from its samples for
 * longer than its buffer holds. Samples were lost, the bursts' timing
 * jumped, two syncs in a row were missed and the lock went, on a strong
 * signal, with garbled frames (beeps) around it.
 */
static int rxPrio;
static bool rxPrioRaised;
#endif

#ifdef CONFIG_TETRA_LOG
static long long lastSignalLog;
static uint32_t busyCycles;  /* Spent in the receiver since the last log */
static uint32_t busySamples; /* Samples it processed meanwhile */
#endif

static const char *syncName(enum dmrSync s)
{
    switch (s) {
        case DMR_SYNC_BS:
            return "base station";
        case DMR_SYNC_MS:
            return "mobile";
        case DMR_SYNC_TDMA1:
            return "direct TS1";
        case DMR_SYNC_TDMA2:
            return "direct TS2";
        default:
            return "none";
    }
}

/** Log line for a call event */
static void logCall(const struct dmrEvent *ev)
{
#ifdef CONFIG_TETRA_LOG
    const struct dmrCall *c = &ev->u.call.call;
    char slot[8], ids[48] = "";

    if (c->slot != 0)
        snprintf(slot, sizeof(slot), "TS%u", c->slot);
    else
        snprintf(slot, sizeof(slot), "simplex");
    if (c->ids)
        snprintf(ids, sizeof(ids), " %s %lu from %lu", c->group ? "TG" : "to",
                 (unsigned long)c->dst, (unsigned long)c->src);

    switch (ev->u.call.what) {
        case DMR_CALL_START:
            DLOG("dmr %s CC%u call%s%s%s", slot, c->colourCode,
                 c->ids ? ids : " (not named yet)",
                 c->encrypted ? ", encrypted" : "",
                 (c->options & DMR_OPT_EMERGENCY) ? ", emergency" : "");
            break;
        case DMR_CALL_UPDATE:
            DLOG("dmr %s CC%u call%s%s%s", slot, c->colourCode, ids,
                 c->lateEntry ? " (joined late)" : "",
                 c->encrypted ? ", encrypted" : "");
            break;
        case DMR_CALL_END:
            DLOG("dmr %s call end%s", slot, ids);
            break;
    }
#else
    (void)ev;
#endif
}

/**
 * The Enhanced Privacy key of the channel in use: the channel list's DMR
 * channel of this name and frequency, if it has one (a VFO has no name, and
 * no key).
 *
 * @param hz: the channel's frequency.
 * @param key: destination, 5 bytes.
 * @param keyId: destination.
 * @return true if the channel has a key.
 */
static bool channelKey(uint32_t hz, uint8_t key[DMR_CRYPT_KEY_BYTES],
                       uint8_t *keyId)
{
#ifdef CONFIG_CHLIST
    if (state.channel.name[0] == '\0')
        return false;
    for (size_t i = 0; i < chlist_channelCount(); i++) {
        struct chlistChannel c;
        if (chlist_channel(i, &c) && c.mode == OPMODE_DMR && c.rxHz == hz
            && strncmp(c.name, state.channel.name, sizeof(state.channel.name))
                   == 0)
            return chlist_dmrKey(i, key, keyId);
    }
#else
    (void)hz;
    (void)key;
    (void)keyId;
#endif
    return false;
}

/** Per-channel Motorola Basic Privacy key (1..255 from chlist extra byte), or global setting */
static uint8_t effectiveBpKey(uint32_t hz, bool *perChannel = nullptr)
{
    if (perChannel != NULL)
        *perChannel = false;
#ifdef CONFIG_CHLIST
    if (state.channel.name[0] != '\0') {
        for (size_t i = 0; i < chlist_channelCount(); i++) {
            struct chlistChannel c;
            if (chlist_channel(i, &c) && c.mode == OPMODE_DMR
                && (c.rxHz == hz || c.txHz == hz)
                && strncmp(c.name, state.channel.name,
                           sizeof(state.channel.name)) == 0) {
                if (c.extra != 0u) {
                    if (perChannel != NULL)
                        *perChannel = true;
                    return c.extra;
                }
                break;
            }
        }
    }
#else
    (void)hz;
#endif
    return state.settings.dmrBpKey;
}

/* Remember recent Basic Privacy frequency (60 s TTL) for instant late-entry decrypt */
static uint32_t  lastBpFreq;
static long long lastBpTick;

/* The frequency received, for channelKey() from the receiver's events */
static uint32_t rxHz;

/* An encrypted call's privacy logged, for each timeslot (index 0 to 2) */
static bool privacyLogged[3];
/* An emergency call's alarm sounded, for each timeslot */
static bool emergencyAlerted[3];
/* Incoming private call alert sounded, for each timeslot */
static bool privAlerted[3];

/* Private-call reply window (DMR-11): 10 s after receiving a private call */
#define PRIV_REPLY_MS 10000LL
static uint32_t privRxSrc;
static long long privRxTick;

/* Repeater/BS frequency ring (DMR-01): 4 entries, 10 min TTL, persists across reset */
#define BS_RING_SIZE 4u
#define BS_TTL_MS    (10LL * 60LL * 1000LL)
static struct {
    uint32_t freq;
    long long tick;
} bsRing[BS_RING_SIZE];
static unsigned bsRingNext;

static void bsRecord(uint32_t hz, long long now)
{
    if (hz == 0u)
        return;
    for (unsigned i = 0; i < BS_RING_SIZE; i++) {
        if (bsRing[i].freq == hz) {
            bsRing[i].tick = now;
            return;
        }
    }
    bsRing[bsRingNext].freq = hz;
    bsRing[bsRingNext].tick = now;
    bsRingNext = (bsRingNext + 1u) % BS_RING_SIZE;
}

#ifdef CONFIG_DMR_TX
static bool bsActive(uint32_t hz, long long now)
{
    if (hz == 0u)
        return false;
    for (unsigned i = 0; i < BS_RING_SIZE; i++) {
        if (bsRing[i].freq == hz && (now - bsRing[i].tick) < BS_TTL_MS)
            return true;
    }
    return false;
}
#endif

/**
 * A call started or was named: what it is, for the call history, and the
 * alarm once for an emergency call.
 */
static void callSeen(const struct dmrEvent *ev)
{
    const struct dmrCall *c = &ev->u.call.call;
    if (c->slot > 2)
        return;

#ifdef CONFIG_REPLAY
    struct replayTag tag;
    memset(&tag, 0, sizeof(tag));
    tag.mode = OPMODE_DMR;
    tag.hz = rxHz;
    strncpy(tag.channel, state.channel.name, sizeof(tag.channel) - 1);
    tag.ids = c->ids;
    tag.group = c->group;
    tag.src = c->src;
    tag.dst = c->dst;
    replay_setTag(&tag);
#endif

    if (c->ids && (c->options & DMR_OPT_EMERGENCY)
        && !emergencyAlerted[c->slot]) {
        emergencyAlerted[c->slot] = true;
        DLOG("dmr TS%u emergency call from %lu", c->slot,
             (unsigned long)c->src);
        dmrSpeech_alert();
    }

    uint32_t myId = state.settings.dmrTxId;
    if (c->ids && !c->group && myId != 0u && c->dst == myId) {
        privRxSrc = c->src;
        privRxTick = getTick();
        if (!privAlerted[c->slot]) {
            privAlerted[c->slot] = true;
            DLOG("dmr TS%u private call from %lu", c->slot,
                 (unsigned long)c->src);
            dmrSpeech_beep();
        }
    }
}

/**
 * Log an encrypted call's privacy once: what its PI header says, and
 * whether the channel's key decrypts it.
 */
static void logPrivacy(const struct dmrEvent *ev, bool keyed)
{
    uint8_t slot = ev->u.voice.slot;
    if (slot > 2 || privacyLogged[slot])
        return;
    privacyLogged[slot] = true;
    if (!ev->u.voice.miKnown) {
        DLOG("dmr TS%u privacy: no PI header heard (joined late, or not "
             "DMRA privacy)",
             slot);
        return;
    }
    DLOG("dmr TS%u privacy: alg %02x, key ID %u, MI %08lx: %s", slot,
         ev->u.voice.alg, ev->u.voice.keyId, (unsigned long)ev->u.voice.mi,
         ((ev->u.voice.alg & 0x07) != 0x01) ? "not RC4, not decrypted" :
         keyed ? "decrypted with the channel's key" :
                 "no key on this channel");
}

static void onEvent(void *user, const struct dmrEvent *ev)
{
    (void)user;
    bool wanted = dmrStatus_onEvent(ev, getTick());

    switch (ev->type) {
        case DMR_EV_LOCK:
            if (ev->u.lock.locked) {
                if (ev->u.lock.sync == DMR_SYNC_BS)
                    bsRecord(rxHz, getTick());
                DLOG("dmr lock: %s", syncName(ev->u.lock.sync));
            } else {
                /* With the signal level: a strong one means the signal was
                 * still there, and the receiver lost it */
                rssi_t rssi = radio_getRssi();
                DLOG("dmr lock lost (%d dBm)", (int)rssi);
#ifdef C62_BASEBAND_DUMP_TRIGGER
                /* A recording of a lock lost on a strong signal, a few
                 * seconds before and after it (baseband_dump_c62.h); not
                 * the end of a transmission */
                if (rssi > -80)
                    baseband_dump_trigger();
#endif
            }
            break;
        case DMR_EV_CALL:
            if (ev->u.call.what != DMR_CALL_UPDATE
                && ev->u.call.call.slot <= 2) {
                privacyLogged[ev->u.call.call.slot] = false;
                emergencyAlerted[ev->u.call.call.slot] = false;
                privAlerted[ev->u.call.call.slot] = false;
            }
            if (wanted)
                logCall(ev);
            if (wanted && ev->u.call.what != DMR_CALL_END)
                callSeen(ev);
            break;
        case DMR_EV_VOICE: {
            uint8_t key[DMR_CRYPT_KEY_BYTES], keyId;
            bool keyed = channelKey(rxHz, key, &keyId);
            bool keyMatch = keyed && (keyId == 0u || ev->u.voice.keyId == keyId);
            bool isRc4Ep = ev->u.voice.miKnown && (ev->u.voice.alg & 0x07) == 0x01;
            bool bpPerCh = false;
            uint8_t bp = effectiveBpKey(rxHz, &bpPerCh);
            long long now = getTick();
            bool recentBp = (rxHz != 0u) && (rxHz == lastBpFreq)
                         && ((now - lastBpTick) < 60000LL);

            /* Allow encrypted calls through even when dmrHideEnc is on if we have a key */
            bool canDecrypt = (isRc4Ep && keyMatch) || (!isRc4Ep && bp != 0u);
            if (!wanted && !(ev->u.voice.encrypted && canDecrypt))
                break;

            if (ev->u.voice.encrypted && isRc4Ep && keyMatch) {
                logPrivacy(ev, true);
                dmrStatus_setDecrypted(ev->u.voice.slot, true);
                dmrSpeech_burstCrypt(ev->u.voice.slot, ev->u.voice.bits,
                                     ev->u.voice.soft, key, ev->u.voice.mi,
                                     ev->u.voice.pos);
                break;
            }

            /* Motorola Basic Privacy: decrypt immediately when flagged encrypted,
             * when a per-channel BP key is set, on late-entry (no LC yet), or on
             * a frequency where BP was seen in the last 60 s (no 360ms garble). */
            bool useBp = (bp != 0u) && !isRc4Ep &&
                         (ev->u.voice.encrypted || bpPerCh ||
                          !ev->u.voice.hasIds || recentBp);
            if (useBp) {
                if (ev->u.voice.encrypted && rxHz != 0u) {
                    lastBpFreq = rxHz;
                    lastBpTick = now;
                }
                dmrStatus_setDecrypted(ev->u.voice.slot, true);
                dmrSpeech_burstBp(ev->u.voice.slot, ev->u.voice.bits,
                                  ev->u.voice.soft, bp);
                break;
            }

            if (!ev->u.voice.encrypted) {
                dmrSpeech_burst(ev->u.voice.slot, ev->u.voice.bits,
                                ev->u.voice.soft);
            } else {
                logPrivacy(ev, false);
            }
            break;
        }
        case DMR_EV_DATA:
            if (ev->u.data.dataType == DMR_DT_CSBK && ev->u.data.crcOk)
                DLOG("dmr TS%u CC%u CSBK opcode %u", ev->u.data.slot,
                     ev->u.data.colourCode, ev->u.data.csbko);
            break;
        case DMR_EV_ALIAS:
            if (wanted) {
                dmrStatus_setAlias(ev->u.alias.slot, ev->u.alias.text);
                DLOG("dmr TS%u alias: %s", ev->u.alias.slot, ev->u.alias.text);
            }
            break;
    }
}

OpMode_DMR::OpMode_DMR()
    : startRx(false)
    , startTx(false)
    , dataErrors(0)
    , settle(SETTLE_SAMPLES)
    , freq(0)
    , basebandPath(-1)
    , basebandId(-1)
{
}

OpMode_DMR::~OpMode_DMR()
{
    disable();
}

void OpMode_DMR::reset()
{
    settle = SETTLE_SAMPLES;
    privRxSrc = 0u;
    dmrLink_reset(&receiver);
    dmrStatus_reset(freq);
#ifdef CONFIG_TETRA_LOG
    if (freq != 0)
        DLOG("dmr start on %lu.%05lu", (unsigned long)(freq / 1000000),
             (unsigned long)(freq % 1000000 / 10));
    lastSignalLog = getTick();
#endif
}

void OpMode_DMR::enable()
{
    static bool initialised;

    if (!initialised) {
        dmrLink_init(&receiver, onEvent, NULL);
        initialised = true;
    }
    freq = 0;
    reset();
    startRx = true;
#ifdef CONFIG_DMR_TX
    txFailed = false;
#endif
    dmrSpeech_setMode(OPMODE_DMR);
    dmrSpeech_setBpKey(state.settings.dmrBpKey);
    dmrSpeech_start();
#ifdef __ZEPHYR__
    if (!rxPrioRaised) {
        rxPrio = k_thread_priority_get(k_current_get());
        /* Above the speech decoder (DmrSpeech.h) */
        k_thread_priority_set(k_current_get(), (rxPrio > DMR_RX_PRIORITY) ?
                                                   DMR_RX_PRIORITY :
                                                   rxPrio);
        rxPrioRaised = true;
    }
#endif
}

void OpMode_DMR::disable()
{
    startRx = false;
    startTx = false;
#ifdef CONFIG_DMR_TX
    txFailed = false;
    if (txStream >= 0 || txPath >= 0) {
        txEnd();
        platform_ledOff(RED);
    }
#ifdef CONFIG_VOX
    if (voxMonitoring)
        audio_setMicMonitor(false);
    voxMonitoring = false;
    voxKeyed = false;
#endif
#endif
#ifdef __ZEPHYR__
    if (rxPrioRaised) {
        k_thread_priority_set(k_current_get(), rxPrio);
        rxPrioRaised = false;
    }
#endif
    dmrSpeech_stop();
    stopSampling();
    radio_disableRtx();
    platform_ledOff(GREEN);
    dmrLink_reset(&receiver);
    dmrStatus_reset(0);
}

void OpMode_DMR::startSampling()
{
    basebandPath = audioPath_request(SOURCE_RTX, SINK_MCU, PRIO_RX);
    basebandId = audioStream_start(basebandPath, baseband, 2 * HALF_SAMPLES,
                                   DMR_DEMOD_IN_RATE,
                                   STREAM_INPUT | BUF_CIRC_DOUBLE);
}

void OpMode_DMR::stopSampling()
{
    if (basebandId >= 0)
        audioStream_terminate(basebandId);
    if (basebandPath >= 0)
        audioPath_release(basebandPath);
    basebandId = -1;
    basebandPath = -1;
}

#ifdef CONFIG_DMR_TX
#ifdef CONFIG_VOX
/**
 * VOX, as in FM (OpMode_FM.cpp): keys up when the microphone is loud
 * enough, not while a DMR signal is heard or just after, and unkeys after
 * the hang time without speech or after VOX_MAX_MS.
 *
 * @param rtx: the rtx status.
 * @param busy: a DMR signal is heard.
 * @return true while VOX wants the transmitter keyed.
 */
static bool voxUpdate(const rtxStatus_t *rtx, bool busy)
{
    uint8_t level = state.settings.voxLevel;
    long long now = getTick();
    bool on = (level != 0) && (rtx->txDisable == 0);

    if (on != voxMonitoring) {
        audio_setMicMonitor(on);
        voxMonitoring = on;
    }
    if (!on) {
        voxKeyed = false;
        voxWaitQuiet = false;
        return false;
    }

    if (busy)
        voxBusy = now;

    bool loud = platform_getMicLevel() >= vox_threshold(level);
    if (voxKeyed) {
        if (loud)
            voxLoud = now;
        if ((now - voxLoud) > (long long)vox_hangMs(state.settings.voxDelay))
            voxKeyed = false;
        else if ((now - voxStart) > VOX_MAX_MS) {
            voxKeyed = false;
            voxWaitQuiet = true;
        }
        return voxKeyed;
    }

    if (voxWaitQuiet) {
        if (!loud)
            voxWaitQuiet = false;
        return false;
    }

    if (loud && (rtx->opStatus != TX) && !busy
        && ((now - voxBusy) > VOX_RX_GUARD_MS)) {
        voxKeyed = true;
        voxLoud = now;
        voxStart = now;
    }
    return voxKeyed;
}
#endif

/**
 * @param rtx: the rtx status.
 * @return true while PTT or VOX keys the transmitter.
 */
static bool txKeyed(const rtxStatus_t *rtx)
{
    bool ptt = platform_getPttStatus();
    bool vox = false;
#ifdef CONFIG_VOX
    vox = voxUpdate(rtx, receiver.locked);
#endif
    if ((rtx->opStatus != TX) && (ptt || vox))
        txByPtt = ptt;
    return ptt || vox;
}

#ifdef CONFIG_VOX
bool dmrTxVox(const rtxStatus_t *rtx, bool busy)
{
    return voxUpdate(rtx, busy);
}

void dmrTxVoxOff(void)
{
    if (voxMonitoring)
        audio_setMicMonitor(false);
    voxMonitoring = false;
    voxKeyed = false;
}
#endif

/** Play a short low error bonk on the speaker when TX is refused */
void dmrTxBonk(void)
{
    static const int16_t sine16[16] = {
        0, 3444, 6364, 8315, 9000, 8315, 6364, 3444,
        0, -3444, -6364, -8315, -9000, -8315, -6364, -3444
    };
    static stream_sample_t buf[2 * 240]; /* Two halves of 30 ms at 8 kHz */
    const size_t half = sizeof(buf) / sizeof(buf[0]) / 2;
    const size_t total = 800; /* 100 ms at 8 kHz */
    const uint32_t inc = (uint32_t)(((uint64_t)320u << 32) / 8000u);

    pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_PROMPT);
    if (audioPath_getStatus(path) != PATH_OPEN) {
        audioPath_release(path);
        return;
    }
    memset(buf, 0, sizeof(buf));
    streamId stream = audioStream_start(path, buf, 2 * half, 8000,
                                        STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (stream < 0) {
        audioPath_release(path);
        return;
    }
    outputStream_sync(stream, false);
    uint32_t phase = 0;
    for (size_t pos = 0; pos < total + 2 * half; pos += half) {
        stream_sample_t *out = outputStream_getIdleBuffer(stream);
        if (out == NULL)
            break;
        for (size_t i = 0; i < half; i++) {
            if (pos + i < total) {
                out[i] = sine16[phase >> 28];
                phase += inc;
            } else {
                out[i] = 0;
            }
        }
        outputStream_sync(stream, true);
    }
    audioStream_stop(stream);
    audioPath_release(path);
}

/** Effective TX colour code: channel CC, RX-follow CC, or Settings CC */
static uint8_t effectiveTxCc(const struct dmrStatus *st)
{
    if (state.channel.mode == OPMODE_DMR
        && (state.channel.dmr.txFlags & DMR_CH_CC_SET) != 0u)
        return state.channel.dmr.txColorCode & 0x0fu;
    if (state.settings.dmrTxCcFollowRx && st != NULL && st->ccKnown)
        return st->colourCode & 0x0fu;
    return dmrTx_colourCode(state.settings.dmrTxCc);
}

/** @return true if PTT or VOX asks for a transmission allowed here */
static bool txWanted(const rtxStatus_t *rtx)
{
    bool keyed = txKeyed(rtx);
    if (!keyed)
        txFailed = false;
    if (!keyed || txFailed)
        return false;

    if (rtx->txDisable != 0u) {
        txFailed = true;
        rtx_setTxRefuse(TX_REFUSE_RX_ONLY);
        dmrTxBonk();
        return false;
    }

    /* DMR-01: simplex-only guard against repeaters / split frequencies,
     * unless experimental Split/Repeater TX is enabled in Settings > DMR */
    long long now = getTick();
    if (state.settings.dmrRepeaterTx == 0u
        && (rtx->rxFrequency != rtx->txFrequency
            || bsActive(rtx->rxFrequency, now)
            || bsActive(rtx->txFrequency, now))) {
        txFailed = true;
        rtx_setTxRefuse(TX_REFUSE_REPEATER);
        dmrTxBonk();
        return false;
    }
    uint8_t bpNow = effectiveBpKey(rtx->txFrequency);
    dmrTxVoice_setBpKey(bpNow);
    dmrSpeech_setBpKey(bpNow);

#ifndef C62_BENCH_TX_DEFAULTS
    /* DMR-05: require a configured DMR radio ID */
    if (state.settings.dmrTxId == 0u) {
        txFailed = true;
        rtx_setTxRefuse(TX_REFUSE_NO_ID);
        dmrTxBonk();
        return false;
    }
#endif

    /* DMR-06: admit criteria (1 = channel free, 2 = colour code free) */
    uint8_t admit = state.settings.dmrAdmit;
    if (admit == 1u && receiver.locked) {
        txFailed = true;
        rtx_setTxRefuse(TX_REFUSE_BUSY);
        dmrTxBonk();
        return false;
    }
    if (admit == 2u && receiver.locked) {
        struct dmrStatus st;
        dmr_getStatus(&st);
        if (!st.ccKnown || st.colourCode == effectiveTxCc(&st)) {
            txFailed = true;
            rtx_setTxRefuse(TX_REFUSE_BUSY);
            dmrTxBonk();
            return false;
        }
    }

    return true;
}

#ifdef CONFIG_ROGER_BEEP
/**
 * Play a talk permit tone in the radio's own speaker, blocking until it
 * ends, before the transmitter keys up (as OpMode_FM.cpp's playLocal()).
 *
 * @param style: talk permit style, 0 for none.
 */
static void playTalkPermit(uint8_t style)
{
    static stream_sample_t buf[2 * 240]; /* Two halves of 30 ms */
    const size_t half = sizeof(buf) / sizeof(buf[0]) / 2;

    size_t n = talkPermit_render(style, txSound, TALK_PERMIT_MAX_SAMPLES);
    if (n == 0)
        return;

    pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_PROMPT);
    if (audioPath_getStatus(path) != PATH_OPEN) {
        audioPath_release(path);
        return;
    }
    memset(buf, 0, sizeof(buf));
    streamId stream = audioStream_start(path, buf, 2 * half, TALK_PERMIT_RATE,
                                        STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (stream < 0) {
        audioPath_release(path);
        return;
    }
    outputStream_sync(stream, false);
    /* The sound, then two halves of silence so that all of it plays */
    for (size_t pos = 0; pos < n + 2 * half; pos += half) {
        stream_sample_t *out = outputStream_getIdleBuffer(stream);
        if (out == NULL)
            break;
        for (size_t i = 0; i < half; i++)
            out[i] = (pos + i < n) ? txSound[pos + i] : 0;
        outputStream_sync(stream, true);
    }
    audioStream_stop(stream);
    audioPath_release(path);
}

void dmrTxTalkPermit(uint8_t style)
{
    playTalkPermit(style);
}
#endif

/** Start a call: the transmitter on, the modulator's output stream open */
static bool txBegin(const rtxStatus_t *rtx)
{
    float dc = 0;
    for (size_t i = 0; i < M17::rrc_taps_48k.size(); i += DMR_MOD_SPS)
        dc += M17::rrc_taps_48k[i];
    float outer = 3.0f * M17_RRC_GAIN * dc * DMR_OVER_M17;
#ifdef CONFIG_TX_BASEBAND_INVERT
    /* The modulator inverts, as for M17 (OpMode_M17.cpp invertTxPhase) */
    outer = -outer;
#endif
    dmrMod_init(&txMod, outer);

    struct dmrStatus st;
    dmr_getStatus(&st);
    long long now = getTick();
    bool chDmr = (state.channel.mode == OPMODE_DMR);
    uint32_t chTg = chDmr ? state.channel.dmr.txTg : 0u;
    uint8_t chFlags = chDmr ? state.channel.dmr.txFlags : 0u;

    if (privRxSrc != 0u && (now - privRxTick) < PRIV_REPLY_MS) {
        txCall.group = false;
        txCall.dst = privRxSrc;
    } else if (chTg != 0u) {
        txCall.dst = chTg;
        txCall.group = ((chFlags & DMR_CH_PRIVATE) == 0u);
    } else {
        txCall.dst = dmrTx_talkgroup(state.settings.dmrTxTg);
        txCall.group = !state.settings.dmrTxPrivate
                    && ((chFlags & DMR_CH_PRIVATE) == 0u);
    }
    txCall.src = dmrTx_radioId(state.settings.dmrTxId);
    txCc = effectiveTxCc(&st);
    /* Enhanced Privacy (channel RC4 key) or Motorola Basic Privacy */
    txEncrypted = channelKey(rtx->txFrequency, txKey, &txKeyId);
    uint8_t txBp = txEncrypted ? 0u : effectiveBpKey(rtx->txFrequency);
    dmrTxVoice_setBpKey(txBp);
    txCall.privacy = txEncrypted || (txBp != 0u);
#ifdef __ZEPHYR__
    txMi = k_cycle_get_32() ^ ((uint32_t)getTick() << 16);
#else
    txMi = (uint32_t)getTick() * 2654435761u;
#endif
    if (txMi == 0)
        txMi = 1;
    txSeq = 0;
    txLeft = TX_TERMINATORS;
    txEnding = false;
    txFinishing = false;
    txStart = getTick();
    txFreq = rtx->txFrequency;
    txLast = 0;
    txGapMax = 0;
#ifdef __ZEPHYR__
    /*
     * Above the speech encoder (same priority, no time slicing) while
     * sending: a burst late by more than a period goes out repeated or
     * garbled. The encoder's thread is at the lowest priority already
     */
    if (!txPrioRaised) {
        txPrio = k_thread_priority_get(k_current_get());
        k_thread_priority_set(k_current_get(), txPrio - 1);
        txPrioRaised = true;
    }
#endif

    memset(txBuffer, 0, sizeof(txBuffer));
    /* Release shared PSRAM speech stack/DTCM before starting TX encoder */
    dmrSpeech_stop();
    bool voice = dmrTxVoice_start();
    radio_enableTx();
    txPath = audioPath_request(SOURCE_MCU, SINK_RTX, PRIO_TX);
    if (txPath < 0)
        return false;
    txStream = audioStream_start(txPath, txBuffer, 2 * DMR_MOD_PERIOD_SAMPLES,
                                 DMR_MOD_RATE, STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (txStream < 0)
        return false;
    txIdle = outputStream_getIdleBuffer(txStream);
    if (txIdle == NULL)
        return false;
    DLOG("dmr tx on %lu.%05lu: TG %lu from %lu, CC%u, %s",
         (unsigned long)(rtx->txFrequency / 1000000),
         (unsigned long)(rtx->txFrequency % 1000000 / 10),
         (unsigned long)txCall.dst, (unsigned long)txCall.src, txCc,
         voice ? "speech" : "silence");
    if (txEncrypted)
        DLOG("dmr tx encrypted: Enhanced Privacy, key ID %u, MI %08lx", txKeyId,
             (unsigned long)txMi);
    return true;
}

/** End the call: the stream, the transmitter */
static void txEnd(void)
{
    if (txStream >= 0)
        audioStream_stop(txStream);
    if (txPath >= 0)
        audioPath_release(txPath);
    txStream = -1;
    txPath = -1;
    txIdle = NULL;
    radio_disableRtx();
    dmrTxVoice_stop();
#ifdef __ZEPHYR__
    if (txPrioRaised) {
        k_thread_priority_set(k_current_get(), txPrio);
        txPrioRaised = false;
    }
#endif
    uint32_t frames, underruns, encodeUs, micPeak, micRms, micGain;
    dmrTxVoice_stats(&frames, &underruns, &encodeUs);
    dmrTxVoice_micLevel(&micPeak, &micRms, &micGain);
    DLOG("dmr tx off: %u bursts, %lu ms, gap up to %lu ms", txSeq,
         (unsigned long)(getTick() - txStart), (unsigned long)txGapMax);
    DLOG("dmr tx speech: %lu frames, %lu bursts silent, encode up to %lu us",
         (unsigned long)frames, (unsigned long)underruns,
         (unsigned long)encodeUs);
    DLOG("dmr tx mic: peak %lu, rms %lu, gain x%lu", (unsigned long)micPeak,
         (unsigned long)micRms, (unsigned long)micGain);
}

/**
 * Send the call's next burst, one 60 ms period.
 *
 * @return false once the call is over.
 */
static bool txNext(const rtxStatus_t *rtx)
{
    uint8_t bits[DMR_BURST_BITS];

    /* Let go (or VOX quiet): the speech said by then and the roger beep go
     * out, then the call ends at the end of a superframe */
    if (!txFinishing && !txKeyed(rtx)) {
        size_t n = 0;
#ifdef CONFIG_ROGER_BEEP
        static uint16_t tones[ROGER_BEEP_MAX_FRAMES];
        n = rogerBeep_frames(state.settings.rogerBeep, tones,
                             ROGER_BEEP_MAX_FRAMES);
        dmrTxVoice_finish(tones, n);
#else
        dmrTxVoice_finish(NULL, n);
#endif
        txFinishing = true;
        txFinishStart = getTick();
    }

    if (txSeq < TX_HEADERS) {
        /* Encrypted: the last header is the PI header, with the MI */
        if (txEncrypted && txSeq == TX_HEADERS - 1)
            dmrTx_piBurst(bits, txCc, DMR_CRYPT_ALG_RC4, txKeyId, txMi,
                          txCall.dst);
        else
            dmrTx_lcBurst(bits, txCc, DMR_DT_VOICE_LC_HEADER, &txCall);
    } else if (!txEnding) {
        static uint8_t speech[216];
        unsigned n = (txSeq - TX_HEADERS) % 6;
        /* Each superframe after the first: the next MI */
        if (txEncrypted && n == 0 && txSeq != TX_HEADERS)
            txMi = dmrCrypt_nextMi(txMi);
        if (!dmrTxVoice_burst(speech, txEncrypted ? txKey : NULL, txMi, n))
            dmrTx_silence(speech);
        dmrTx_voiceBurst(bits, txCc, n, &txCall, speech);
        if ((n == 5) && txFinishing
            && (dmrTxVoice_drained()
                || (getTick() - txFinishStart > TX_FINISH_MAX_MS)))
            txEnding = true;
    } else if (txLeft > 0) {
        dmrTx_lcBurst(bits, txCc, DMR_DT_TERMINATOR_LC, &txCall);
        txLeft--;
    } else {
        return false;
    }

    if (txIdle == NULL) {
        txFailed = true;
        return false;
    }
    dmrMod_period(&txMod, bits, txIdle);
    if (!outputStream_sync(txStream, true)) {
        txFailed = true;
        return false;
    }
    txIdle = outputStream_getIdleBuffer(txStream);
    long long now = getTick();
    if (txLast != 0 && now - txLast > txGapMax)
        txGapMax = now - txLast;
    txLast = now;
    txSeq++;
    return true;
}
#endif

void OpMode_DMR::update(rtxStatus_t *const rtx, const bool newCfg)
{
    switch (rtx->opStatus) {
        case OFF:
            radio_disableRtx();
#ifdef CONFIG_DMR_TX
            if (txWanted(rtx)) {
                rtx->opStatus = TX;
                startTx = true;
                return;
            }
#endif
            if (startRx) {
                rtx->opStatus = RX;
                return;
            }
            sleepFor(0, 30);
            return;

        case RX:
#ifdef CONFIG_DMR_TX
            if (txWanted(rtx)) {
                stopSampling();
                dmrLink_reset(&receiver);
                platform_ledOff(GREEN);
                rtx->opStatus = TX;
                startTx = true;
                return;
            }
#endif
            break;

#ifdef CONFIG_DMR_TX
        case TX:
            if (startTx) {
                startTx = false;
#ifdef CONFIG_ROGER_BEEP
                /* Not for VOX: it would delay the start of what is said */
                if (txByPtt)
                    playTalkPermit(state.settings.talkPermit);
#endif
                platform_ledOn(RED);
                if (!txBegin(rtx)) {
                    DLOG("dmr tx: no output stream");
                    txFailed = true;
                    txEnd();
                    dmrSpeech_setMode(OPMODE_DMR);
                    dmrSpeech_start();
                    platform_ledOff(RED);
                    rtx->opStatus = OFF;
                    startRx = true;
                    return;
                }
            }
            if (rtx->txDisable || (newCfg && rtx->txFrequency != txFreq)) {
                txFailed = true;
                txEnd();
                dmrSpeech_setMode(OPMODE_DMR);
                dmrSpeech_start();
                platform_ledOff(RED);
                rtx->opStatus = OFF;
                startRx = true;
                return;
            }
            if (!txNext(rtx)) {
                txEnd();
                dmrSpeech_setMode(OPMODE_DMR);
                dmrSpeech_start();
                platform_ledOff(RED);
                rtx->opStatus = OFF;
                startRx = true;
            }
            return;
#endif

        default:
            /* Receive only */
            rtx->opStatus = OFF;
            startRx = true;
            return;
    }

    if (startRx) {
        startSampling();
        radio_enableRx();
        startRx = false;
    }

    /* A new frequency: a new signal */
    if (rtx->rxFrequency != freq) {
        freq = rtx->rxFrequency;
        reset();
    }
    rxHz = freq;

    if (audioPath_getStatus(basebandPath) != PATH_OPEN) {
        sleepFor(0, 10);
        return;
    }

    /* A failed read means samples were lost: the bursts' timing jumped */
    dataBlock_t block = inputStream_getData(basebandId);
    if (block.data == NULL) {
        if (dataErrors++ == 0) {
            dmrLink_reset(&receiver);
            DLOG("dmr samples lost: resync");
        } else {
            sleepFor(0, 10);
        }
        return;
    }
    dataErrors = 0;

    if (settle > 0) {
        settle -= (block.len < settle) ? block.len : settle;
        return;
    }

#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
    uint32_t start = k_cycle_get_32();
#endif
    dmrLink_process(&receiver, block.data, (unsigned)block.len);
#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
    /* Processing time against the samples' time, for the log */
    busyCycles += k_cycle_get_32() - start;
    busySamples += (uint32_t)block.len;
#endif
    dmrStatus_setDemod(receiver.error, dmrLink_inverted(&receiver),
                       receiver.goodBursts, receiver.badBursts);

#ifdef CONFIG_TETRA_LOG
    /* Each second of a lock: what changes when the speech goes bad */
    static long long lastSecondLog;
    static uint32_t secBad, secMisses, secFrames, secErrors;
    if (receiver.locked && getTick() - lastSecondLog >= 1000) {
        lastSecondLog = getTick();
        uint32_t f = 0, e = 0;
#ifdef CONFIG_DMR_VOICE
        uint32_t p, b, d;
        dmrSpeech_stats(&f, &e, &p, &b, &d);
#endif
        DLOG("dmr 1s: %d dBm, symbol error %u%%, dc %d, level %d, frac %d%%, "
             "+%lu bad bursts, +%lu syncs missed, +%lu frames, +%lu bit "
             "errors",
             radio_getRssi(), (unsigned)(receiver.error * 100.0f),
             (int)receiver.demod.dc, (int)receiver.demod.level,
             (int)(receiver.demod.frac * 100.0f),
             (unsigned long)(receiver.badBursts - secBad),
             (unsigned long)(receiver.demod.syncMisses - secMisses),
             (unsigned long)(f - secFrames), (unsigned long)(e - secErrors));
        secBad = receiver.badBursts;
        secMisses = receiver.demod.syncMisses;
        secFrames = f;
        secErrors = e;
    }

    if (getTick() - lastSignalLog >= LOG_SIGNAL_MS) {
        lastSignalLog = getTick();
        unsigned load = 0;
#ifdef __ZEPHYR__
        if (busySamples != 0) {
            uint64_t sampleCycles = (uint64_t)busySamples
                                  * sys_clock_hw_cycles_per_sec()
                                  / DMR_DEMOD_IN_RATE;
            load = (unsigned)((uint64_t)busyCycles * 100 / sampleCycles);
        }
        busyCycles = 0;
        busySamples = 0;
#endif
        DLOG("dmr signal %d dBm, %s, symbol error %u%%, bursts %lu ok %lu "
             "bad%s, cpu %u%%",
             radio_getRssi(), receiver.locked ? "locked" : "no lock",
             (unsigned)(receiver.error * 100.0f),
             (unsigned long)receiver.goodBursts,
             (unsigned long)receiver.badBursts,
             dmrLink_inverted(&receiver) ? ", inverted" : "", load);
        if (receiver.demod.syncMisses != 0)
            DLOG("dmr sync: %lu missed, the last: score %u%%, %u symbols "
                 "wrong, spread %u%%, level %u%% (passing: score 60%%, "
                 "4 wrong, spread 50%%)",
                 (unsigned long)receiver.demod.syncMisses,
                 (unsigned)(receiver.demod.missScore * 100.0f),
                 (unsigned)receiver.demod.missErrors,
                 (unsigned)(receiver.demod.missSpread * 100.0f),
                 (unsigned)(receiver.demod.missLevel * 100.0f));
#ifdef CONFIG_DMR_VOICE
        uint32_t frames, errors, played, busy, decodeUs;
        dmrSpeech_stats(&frames, &errors, &played, &busy, &decodeUs);
        if (frames != 0)
            DLOG("dmr speech: %lu frames, %lu bit errors, %lu played, "
                 "%lu busy, decode up to %lu us",
                 (unsigned long)frames, (unsigned long)errors,
                 (unsigned long)played, (unsigned long)busy,
                 (unsigned long)decodeUs);
        uint32_t dropped, late, delayMs, decodeAvgUs;
        dmrSpeech_queueStats(&dropped, &late, &delayMs, &decodeAvgUs);
        if (frames != 0)
            DLOG("dmr speech queue: %lu dropped, %lu late, waited up to "
                 "%lu ms, decode %lu us on average",
                 (unsigned long)dropped, (unsigned long)late,
                 (unsigned long)delayMs, (unsigned long)decodeAvgUs);
#ifdef PLATFORM_C62
        {
            uint32_t under, minQ, gap;
            csk6codec_speakerStats(&under, &minQ, &gap);
            if (frames != 0)
                DLOG("dmr speaker: %lu underruns in all, DSP queue down to "
                     "%lu ms, writes up to %lu ms apart",
                     (unsigned long)under, (unsigned long)minQ,
                     (unsigned long)gap);
        }
#endif
#endif
    }
#endif

    struct dmrStatus s;
    dmr_getStatus(&s);
    if (dmr_shownCall(&s, getTick()) != NULL)
        platform_ledOn(GREEN);
    else
        platform_ledOff(GREEN);
}
