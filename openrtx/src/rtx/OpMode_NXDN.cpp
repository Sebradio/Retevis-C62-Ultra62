/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <string.h>
#ifdef __ZEPHYR__
#include <zephyr/kernel.h>
#endif
#include "hwconfig.h"
#include "interfaces/audio.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "interfaces/radio.h"
#include "protocols/DMR/DmrSpeech.h"
#include "protocols/NXDN/NxdnLink.h"
#include "protocols/NXDN/NxdnStatus.h"
#include "protocols/NXDN/NxdnTrunk.h"
#include "interfaces/cps_io.h"
#ifdef C62_BASEBAND_DUMP_TRIGGER
#include "drivers/audio/baseband_dump_c62.h"
#endif
#include "core/state.h"
#ifdef PLATFORM_C62
#include "drivers/audio/csk6_codec.h"
#endif
#include "core/replay.h"
#include "rtx/rtx.h"
#include "rtx/OpMode_NXDN.hpp"
#ifdef CONFIG_NXDN_TX
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "protocols/DMR/DmrMod.h"
#include "protocols/DMR/DmrTxVoice.h"
#include "protocols/M17/DSP.hpp"
#include "protocols/NXDN/NxdnTx.h"
#include "rtx/OpMode_DMR.hpp"
#ifdef CONFIG_ROGER_BEEP
#include "core/roger_beep.h"
#endif
#endif
#ifdef CONFIG_TETRA_LOG
#include "protocols/TETRA/TetraLog.h"
#endif

/* 30 ms per half buffer */
#define HALF_SAMPLES 1440

/* Samples dropped after starting: the receiver and audio path settle */
#define SETTLE_SAMPLES (NXDN_DEMOD_IN_RATE / 10)
/* After a retune of the follower: the synthesiser only */
#define RETUNE_SETTLE_SAMPLES (NXDN_DEMOD_IN_RATE / 25)
/* Measuring a frequency for the follower: after the retune, ms (at 5 ms
 * the BK4819 read ~10 dB low) */
#define MEASURE_MS 12

/* Signal summary in the log this often, ms */
#define LOG_SIGNAL_MS 10000

/* The receive log is the TETRA one: NXDN lines start with "nxdn" */
#ifdef CONFIG_TETRA_LOG
#define NLOG(...) tetraLog_printf(getTick(), __VA_ARGS__)
#else
#define NLOG(...) \
    do {          \
    } while (0)
#endif

/*
 * Large state: static, there is only one NXDN mode. The sample buffer is
 * DMR's (OpMode_DMR.cpp, the same size): one mode runs at a time
 */
extern int16_t dmrBaseband[2 * HALF_SAMPLES];
#define baseband dmrBaseband
#ifdef CONFIG_DMR_SECTION
static struct nxdnLink receiver __attribute__((section(CONFIG_DMR_SECTION)));
#else
static struct nxdnLink receiver;
#endif
#ifdef CONFIG_DMR_SECTION
static struct nxdnTrunk trunk __attribute__((section(CONFIG_DMR_SECTION)));
#else
static struct nxdnTrunk trunk;
#endif
static uint32_t rxHz;
static rtxStatus_t *rtxCfg; /* The receiver's configuration, for retunes */
/* Set by the event callback, acted on in update() (not while the receiver
 * is in the middle of a frame) */
static bool followRequest;
static bool measureRequest; /* Measure the candidates for the call */
static enum nxdnTrunkAction namedAction; /* Of a call named on the traffic
                                            channel */
static bool leaveRequest;                /* The followed call is encrypted */
static bool trafficVoice;    /* Voice on the traffic channel since the last
                               look */
static uint32_t stopsSeen;
static bool trunkCleared;    /* The PSRAM state cleared once */
#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
static uint32_t busyCycles;  /* Spent in the receiver since the last log */
static uint32_t busySamples; /* Samples it processed meanwhile */
#endif
#ifdef CONFIG_TETRA_LOG
static long long lastSignalLog;
static bool encryptedLogged;
/* Logged once each, until they change */
static uint32_t loggedSite;
static uint16_t loggedCc1, loggedCc2, loggedCch;
static uint16_t loggedNoneCh, loggedNoneDst;
#endif

static const char *cipherName(uint8_t cipher)
{
    switch (cipher) {
        case NXDN_CIPHER_SCRAMBLER:
            return "scrambler";
        case NXDN_CIPHER_DES:
            return "DES";
        case NXDN_CIPHER_AES:
            return "AES";
        default:
            return "none";
    }
}

/** Log line for a call event */
static void logCall(const struct nxdnEvent *ev)
{
#ifdef CONFIG_TETRA_LOG
    const struct nxdnCall *c = &ev->u.call.call;
    char ids[48] = "", ran[12] = "";

    if (c->ids)
        snprintf(ids, sizeof(ids), " %s %u from %u", c->group ? "TG" : "to",
                 c->dst, c->src);
    if (c->ranKnown)
        snprintf(ran, sizeof(ran), " RAN%u", c->ran);

    switch (ev->u.call.what) {
        case NXDN_CALL_START:
        case NXDN_CALL_UPDATE:
            NLOG(
                "nxdn%s call%s%s%s%s%s", ran, c->ids ? ids : " (not named yet)",
                c->lateEntry ? " (joined late)" : "",
                (c->ids && c->cipher != NXDN_CIPHER_NONE) ? ", encrypted " : "",
                (c->ids && c->cipher != NXDN_CIPHER_NONE) ?
                    cipherName(c->cipher) :
                    "",
                c->emergency ? ", emergency" : "");
            break;
        case NXDN_CALL_END:
            NLOG("nxdn call end%s", ids);
            break;
    }
#else
    (void)ev;
    (void)cipherName;
#endif
}

/** A call started or was named: what it is, for the call history */
static void callSeen(const struct nxdnEvent *ev)
{
#ifdef CONFIG_REPLAY
    const struct nxdnCall *c = &ev->u.call.call;
    struct replayTag tag;
    memset(&tag, 0, sizeof(tag));
    tag.mode = OPMODE_NXDN;
    tag.hz = rxHz;
    strncpy(tag.channel, state.channel.name, sizeof(tag.channel) - 1);
    tag.ids = c->ids;
    tag.group = c->group;
    tag.src = c->src;
    tag.dst = c->dst;
    replay_setTag(&tag);
#else
    (void)ev;
#endif
}

#ifdef CONFIG_TETRA_LOG
static const char *mhz(uint32_t hz)
{
    static char buf[2][16];
    static unsigned next;
    next = (next + 1) % 2;
    snprintf(buf[next], sizeof(buf[next]), "%lu.%05lu",
             (unsigned long)(hz / 1000000), (unsigned long)(hz % 1000000 / 10));
    return buf[next];
}
#endif

/** A control channel message: to the follower, and the log */
static void controlMessage(const struct nxdnEvent *ev)
{
    struct nxdnCcMsg m;
    if (!nxdnTrunk_parse(ev->u.control.msg, trunk.dfa, &m))
        return;
    /* The NXDN settings: assignments not followed, or not on this RAN */
    uint8_t ranShown = nxdnStatus_ranFilter();
    if ((m.type == NXDN_MSG_VCALL_ASSGN || m.type == NXDN_MSG_VCALL_ASSGN_DUP)
        && (!nxdnStatus_follow()
            || (ranShown != 0 && ev->u.control.ran != ranShown - 1)))
        return;
    enum nxdnTrunkAction a = nxdnTrunk_control(&trunk, &m, ev->u.control.ran,
                                               getTick());

#ifdef CONFIG_TETRA_LOG
    switch (m.type) {
        case NXDN_MSG_SITE_INFO:
            if (m.location != loggedSite || m.cc1 != loggedCc1
                || m.cc2 != loggedCc2) {
                loggedSite = m.location;
                loggedCc1 = m.cc1;
                loggedCc2 = m.cc2;
                NLOG("nxdn site %06lx RAN%u on %s: control channels %u, %u%s",
                     (unsigned long)m.location, ev->u.control.ran,
                     mhz(trunk.ccHz), m.cc1, m.cc2,
                     m.dfa ? ", direct frequencies" : "");
            }
            break;
        case NXDN_MSG_CCH_INFO:
            if (m.cc1 != loggedCch) {
                loggedCch = m.cc1;
                NLOG("nxdn control channel info: %u%s, %u (on %s)", m.cc1,
                     m.cc1Current ? " (this one)" : "", m.cc2, mhz(trunk.ccHz));
            }
            break;
        case NXDN_MSG_VCALL_ASSGN:
        case NXDN_MSG_VCALL_ASSGN_DUP:
            if (a == NXDN_TRUNK_FOLLOW) {
                NLOG("nxdn assigned %s %u from %u%s, channel %u: following "
                     "to %s",
                     m.group ? "TG" : "to", m.dst, m.src,
                     m.emergency ? " (emergency)" : "", m.channel,
                     mhz(trunk.trafficHz));
                loggedNoneCh = 0;
            } else if (a == NXDN_TRUNK_MEASURE) {
                NLOG("nxdn assigned %s %u from %u%s, channel %u: not known "
                     "yet, looking on %u list channels",
                     m.group ? "TG" : "to", m.dst, m.src,
                     m.emergency ? " (emergency)" : "", m.channel, trunk.nCand);
                loggedNoneCh = 0;
            } else if (!trunk.away && !trunk.hunting
                       && nxdnTrunk_channelHz(&trunk, m.channel) == 0
                       && (m.channel != loggedNoneCh
                           || m.dst != loggedNoneDst)) {
                loggedNoneCh = m.channel;
                loggedNoneDst = m.dst;
                NLOG("nxdn assigned %s %u from %u, channel %u: no list "
                     "channel left to look on",
                     m.group ? "TG" : "to", m.dst, m.src, m.channel);
            }
            break;
        default:
            break;
    }
#endif
    if (a == NXDN_TRUNK_FOLLOW)
        followRequest = true;
    else if (a == NXDN_TRUNK_MEASURE)
        measureRequest = true;
}

static void onEvent(void *user, const struct nxdnEvent *ev)
{
    (void)user;
    if (ev->type == NXDN_EV_CONTROL) {
        controlMessage(ev);
        return;
    }

    /*
     * On a traffic channel: what keeps the follower there, and whether
     * the call there is the one assigned. A call heard before its names
     * takes them from its assignment; an encrypted one is left for
     * something to hear. While a frequency is being tried, what is heard
     * there is not shown or played: it may be another call
     */
    struct nxdnEvent named;
    if (trunk.away) {
        bool ranOk = receiver.ranKnown && receiver.ran == trunk.ran;
        if (ev->type == NXDN_EV_VOICE)
            trafficVoice = true;
        if (ev->type == NXDN_EV_CALL && ev->u.call.what != NXDN_CALL_END) {
            const struct nxdnCall *c = &ev->u.call.call;
            if (c->ids) {
                bool trying = trunk.hunting;
                enum nxdnTrunkAction a = nxdnTrunk_named(&trunk, c->dst, ranOk,
                                                         getTick());
                if (a != NXDN_TRUNK_STAY)
                    namedAction = a;
                if (trying && a == NXDN_TRUNK_STAY && trunk.learnt)
                    NLOG("nxdn learnt channel %u = %s (%u known)",
                         trunk.call.channel, mhz(trunk.trafficHz), trunk.nMap);
                if (a == NXDN_TRUNK_STAY && c->cipher != NXDN_CIPHER_NONE)
                    leaveRequest = true;
            } else {
                named = *ev;
                named.u.call.call.ids = true;
                named.u.call.call.group = trunk.call.group;
                named.u.call.call.src = trunk.call.src;
                named.u.call.call.dst = trunk.call.dst;
                named.u.call.call.emergency = trunk.call.emergency;
                ev = &named;
            }
        }
        if ((trunk.hunting || namedAction != NXDN_TRUNK_STAY)
            && ev->type != NXDN_EV_LOCK)
            return;
    }

    /* False for a call stopped on the keypad: not logged or played */
    if (!nxdnStatus_onEvent(ev, getTick()))
        return;

    switch (ev->type) {
        case NXDN_EV_LOCK:
            NLOG("nxdn %s", ev->u.lock.locked ? "locked" : "lock lost");
#ifdef C62_BASEBAND_DUMP_TRIGGER
            /* A recording of what made it lock (baseband_dump_c62.h) */
            if (ev->u.lock.locked)
                baseband_dump_trigger();
#endif
            break;
        case NXDN_EV_CALL:
            logCall(ev);
#ifdef CONFIG_TETRA_LOG
            if (ev->u.call.what == NXDN_CALL_START)
                encryptedLogged = false;
#endif
            if (ev->u.call.what != NXDN_CALL_END)
                callSeen(ev);
            break;
        case NXDN_EV_VOICE:
            /* Encrypted speech would be noise: not played */
            if (ev->u.voice.encrypted) {
#ifdef CONFIG_TETRA_LOG
                if (!encryptedLogged)
                    NLOG("nxdn speech encrypted: not played");
                encryptedLogged = true;
#endif
                break;
            }
            dmrSpeech_frames(ev->u.voice.bits, ev->u.voice.soft,
                             ev->u.voice.frames);
            break;
        case NXDN_EV_CONTROL:
            break;
    }
}

#ifdef CONFIG_NXDN_TX
/*
 * Transmission (C62_NXDN_TX): on PTT or VOX, a conventional group call to the
 * talkgroup, from the unit ID and on the RAN of Settings > NXDN: the header
 * twice, voice frames while keyed and until the speech said by then is
 * sent and the roger beep (whole superframes), then TX_REL; a talk permit
 * tone in the speaker first when keyed with PTT. The voice frames carry the
 * microphone's speech (DmrTxVoice.h), or silence without C62_DMR_VOICE or
 * while the encoder is behind; the headers give it 160 ms to get ahead.
 * Not on a trunked control channel, nor while following. Staying within
 * your licence is up to you.
 */
#define TX_FINISH_MAX_MS 3000
/* Outer deviation: NXDN48 +-1050 Hz, NXDN96 +-2400 Hz (same as M17) */
#define M17_RRC_GAIN 23000.0f
#define NXDN_OVER_M17 (1050.0f / 2400.0f)
#define NXDN96_OVER_M17 1.0f

/* DMR's transmit buffer (OpMode_DMR.cpp): two periods of 40 ms fit */
extern int16_t dmrTxBuffer[2 * DMR_MOD_PERIOD_SAMPLES];
static_assert(NXDN_MOD_SAMPLES <= DMR_MOD_PERIOD_SAMPLES,
              "NXDN periods in DMR's transmit buffer");

static struct nxdnMod txMod;
static struct nxdnTxCall txCall;
static uint8_t txFrame[384];
static uint8_t txVch[NXDN_TX_VOICE_FRAMES * NXDN_VCH_BITS];
static unsigned txHalf;   /* Half of txFrame sent next */
static unsigned txSeq;    /* Frames built in this call */
static unsigned txVoice;  /* Voice frames among them */
static unsigned txSilent; /* Voice frames sent with silence */
static bool txFinishing;  /* Let go: the rest of the speech going out */
static bool txEnding;     /* TX_REL next */
static bool txDone;       /* TX_REL built */
static bool txSpacer;     /* NXDN96: send 40 ms IDLE frame after voice burst */
static long long txFinishStart;
static long long txStart;
static uint32_t txFreq;
static pathId txPath = -1;
static streamId txStream = -1;
static stream_sample_t *txIdle;
static bool txByPtt; /* Keyed with PTT, not VOX */

/**
 * @return true while PTT or VOX keys the transmitter (VOX: not while an
 * NXDN signal is heard).
 */
static bool txKeyed(const rtxStatus_t *rtx)
{
    bool ptt = platform_getPttStatus();
    bool vox = false;
#ifdef CONFIG_VOX
    vox = dmrTxVox(rtx, receiver.locked || trunk.ccSeen);
#endif
    if ((rtx->opStatus != TX) && (ptt || vox))
        txByPtt = ptt;
    return ptt || vox;
}

static bool txFailed;

/** @return true if PTT or VOX asks for a transmission allowed here */
static bool txWanted(const rtxStatus_t *rtx)
{
    bool keyed = txKeyed(rtx);
    if (!keyed)
        txFailed = false;
    if (!keyed || txFailed)
        return false;

    if (trunk.ccSeen || trunk.away) {
        txFailed = true;
        rtx_setTxRefuse(TX_REFUSE_TRUNKED);
#ifdef CONFIG_DMR_TX
        dmrTxBonk();
#endif
        return false;
    }

    if (rtx->txDisable != 0u) {
        txFailed = true;
        rtx_setTxRefuse(TX_REFUSE_RX_ONLY);
#ifdef CONFIG_DMR_TX
        dmrTxBonk();
#endif
        return false;
    }

#ifndef C62_BENCH_TX_DEFAULTS
    if (state.settings.nxdnTxId == 0u) {
        txFailed = true;
        rtx_setTxRefuse(TX_REFUSE_NO_ID);
#ifdef CONFIG_DMR_TX
        dmrTxBonk();
#endif
        return false;
    }
#endif

    uint8_t admit = state.settings.nxdnAdmit;
    if (admit == 1u && receiver.locked) {
        txFailed = true;
        rtx_setTxRefuse(TX_REFUSE_BUSY);
#ifdef CONFIG_DMR_TX
        dmrTxBonk();
#endif
        return false;
    }
    if (admit == 2u && receiver.locked) {
        bool chNxdn = (state.channel.mode == OPMODE_NXDN);
        uint8_t chRan = chNxdn ? state.channel.nxdn.ran : 0u;
        uint8_t effRan = (chRan != 0u) ? (uint8_t)((chRan - 1u) & 0x3fu)
                                       : nxdnTx_ran(state.settings.nxdnTxRan);
        if (!receiver.ranKnown || receiver.ran == effRan) {
            txFailed = true;
            rtx_setTxRefuse(TX_REFUSE_BUSY);
#ifdef CONFIG_DMR_TX
            dmrTxBonk();
#endif
            return false;
        }
    }

    return true;
}

#ifdef __ZEPHYR__
static int txPrio;
static bool txPrioRaised;
#endif

/** Start a call: the transmitter on, the modulator's output stream open */
static bool txBegin(const rtxStatus_t *rtx)
{
    bool rate96 = (state.settings.nxdn96 != 0u);
    float dc = 0;
    for (size_t i = 0; i < M17::rrc_taps_48k.size(); i += DMR_MOD_SPS)
        dc += M17::rrc_taps_48k[i];
    float outer = 3.0f * M17_RRC_GAIN * dc * (rate96 ? NXDN96_OVER_M17 : NXDN_OVER_M17);
#ifdef CONFIG_TX_BASEBAND_INVERT
    /* The modulator inverts, as for M17 and DMR */
    outer = -outer;
#endif
    nxdnMod_initRate(&txMod, outer, rate96);

    bool chNxdn = (state.channel.mode == OPMODE_NXDN);
    uint16_t chTg = chNxdn ? state.channel.nxdn.txTg : 0u;
    uint8_t chRan = chNxdn ? state.channel.nxdn.ran : 0u;
    txCall.group = true;
    txCall.rate96 = rate96;
    txCall.dst = (chTg != 0u) ? chTg : nxdnTx_talkgroup(state.settings.nxdnTxTg);
    txCall.src = nxdnTx_unitId(state.settings.nxdnTxId);
    txCall.ran = (chRan != 0u) ? (uint8_t)((chRan - 1u) & 0x3fu)
                               : nxdnTx_ran(state.settings.nxdnTxRan);
    txHalf = 0;
    txSeq = 0;
    txVoice = 0;
    txSilent = 0;
    txFinishing = false;
    txEnding = false;
    txDone = false;
    txSpacer = false;
    txStart = getTick();
    txFreq = rtx->txFrequency;
#ifdef __ZEPHYR__
    if (!txPrioRaised) {
        txPrio = k_thread_priority_get(k_current_get());
        k_thread_priority_set(k_current_get(), txPrio - 1);
        txPrioRaised = true;
    }
#endif

    memset(dmrTxBuffer, 0, sizeof(dmrTxBuffer));
    /* Release shared PSRAM speech stack/DTCM before starting TX encoder */
    dmrSpeech_stop();
    bool voice = dmrTxVoice_start();
    radio_enableTx();
    txPath = audioPath_request(SOURCE_MCU, SINK_RTX, PRIO_TX);
    if (txPath < 0)
        return false;
    txStream = audioStream_start(txPath, dmrTxBuffer, 2 * NXDN_MOD_SAMPLES,
                                 NXDN_MOD_RATE,
                                 STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (txStream < 0)
        return false;
    txIdle = outputStream_getIdleBuffer(txStream);
    if (txIdle == NULL)
        return false;
    NLOG("nxdn tx on %lu.%05lu: TG %u from %u, RAN %u, %s",
         (unsigned long)(rtx->txFrequency / 1000000),
         (unsigned long)(rtx->txFrequency % 1000000 / 10), txCall.dst,
         txCall.src, txCall.ran, voice ? "speech" : "silence");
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
    uint32_t frames, underruns, encodeUs;
    dmrTxVoice_stats(&frames, &underruns, &encodeUs);
    NLOG("nxdn tx off: %u frames, %lu ms; speech %lu frames, %u voice "
         "frames silent, encode up to %lu us",
         txSeq, (unsigned long)(getTick() - txStart), (unsigned long)frames,
         txSilent, (unsigned long)encodeUs);
}

/**
 * Build the call's next frame.
 *
 * @return false once the call is over.
 */
static bool txNextFrame(const rtxStatus_t *rtx)
{
    /* Let go (or VOX quiet): the speech said by then and the roger beep go
     * out, then the call ends at the end of a superframe */
    if (!txFinishing && !txKeyed(rtx)) {
#ifdef CONFIG_ROGER_BEEP
        static uint16_t tones[ROGER_BEEP_MAX_FRAMES];
        size_t n = rogerBeep_frames(state.settings.rogerBeep, tones,
                                    ROGER_BEEP_MAX_FRAMES);
        dmrTxVoice_finish(tones, n);
#else
        dmrTxVoice_finish(NULL, 0);
#endif
        txFinishing = true;
        txFinishStart = getTick();
    }

    unsigned headers = txCall.rate96 ? (NXDN_TX_HEADERS * 2u) : NXDN_TX_HEADERS;
    if (txSeq < headers) {
        nxdnTx_headerFrame(txFrame, &txCall);
    } else if (!txEnding) {
        unsigned part = txVoice % 4;
        if (!dmrTxVoice_frames72(txVch)) {
            nxdnTx_silence(txVch);
            txSilent++;
        }
        nxdnTx_voiceFrame(txFrame, &txCall, part, txVch);
        txVoice++;
        if ((part == 3) && txFinishing
            && (dmrTxVoice_drained()
                || (getTick() - txFinishStart > TX_FINISH_MAX_MS)))
            txEnding = true;
    } else if (!txDone) {
        nxdnTx_endFrame(txFrame, &txCall);
        txDone = true;
    } else {
        return false;
    }
    txSeq++;
    return true;
}

/**
 * Send the next half frame, one 40 ms period.
 *
 * @return false once the call is over.
 */
static bool txNext(const rtxStatus_t *rtx)
{
    if (txIdle == NULL) {
        txFailed = true;
        return false;
    }
    if (txCall.rate96) {
        if (txSpacer) {
            txSpacer = false;
            nxdnTx_idleFrame(txFrame, &txCall);
        } else {
            if (!txNextFrame(rtx))
                return false;
            /* Pair each 4-EHR voice burst (80 ms speech) with a 40 ms IDLE frame */
            if (txSeq > (NXDN_TX_HEADERS * 2u) && !txDone)
                txSpacer = true;
        }
        nxdnMod_period(&txMod, txFrame, txIdle);
        if (!outputStream_sync(txStream, true)) {
            txFailed = true;
            return false;
        }
        txIdle = outputStream_getIdleBuffer(txStream);
        return true;
    }
    if (txHalf == 0 && !txNextFrame(rtx))
        return false;
    nxdnMod_period(&txMod, &txFrame[192 * txHalf], txIdle);
    if (!outputStream_sync(txStream, true)) {
        txFailed = true;
        return false;
    }
    txIdle = outputStream_getIdleBuffer(txStream);
    txHalf ^= 1;
    return true;
}
#endif

OpMode_NXDN::OpMode_NXDN()
    : startRx(false)
    , startTx(false)
    , dataErrors(0)
    , settle(SETTLE_SAMPLES)
    , freq(0)
    , homeFreq(0)
    , basebandPath(-1)
    , basebandId(-1)
{
}

OpMode_NXDN::~OpMode_NXDN()
{
    disable();
}

void OpMode_NXDN::reset()
{
    settle = SETTLE_SAMPLES;
    nxdnLink_setRate96(&receiver, state.settings.nxdn96 != 0u);
    nxdnLink_reset(&receiver);
    nxdnStatus_reset(freq);

    /* A trunked system's channels: the list's NXDN ones, where its traffic
     * channels are looked for */
    if (!trunkCleared) {
        memset(&trunk, 0, sizeof(trunk)); /* PSRAM: not zeroed at boot */
        trunkCleared = true;
    }
    nxdnTrunk_init(&trunk, freq);
    channel_t ch;
    for (uint16_t i = 0; freq != 0 && cps_readChannel(&ch, i) == 0; i++) {
        if (ch.mode == OPMODE_NXDN)
            nxdnTrunk_addKnown(&trunk, ch.rx_frequency);
    }
    followRequest = false;
    measureRequest = false;
    namedAction = NXDN_TRUNK_STAY;
    leaveRequest = false;
    trafficVoice = false;
    stopsSeen = nxdnStatus_stops();
#ifdef CONFIG_TETRA_LOG
    loggedSite = 0;
    loggedCc1 = loggedCc2 = loggedCch = 0;
    loggedNoneCh = loggedNoneDst = 0;
#endif
#ifdef CONFIG_TETRA_LOG
    if (freq != 0)
        NLOG("nxdn start on %lu.%05lu", (unsigned long)(freq / 1000000),
             (unsigned long)(freq % 1000000 / 10));
    lastSignalLog = getTick();
#endif
}

#ifdef __ZEPHYR__
/* Above the speech decoder while receiving, as in DMR (OpMode_DMR.cpp) */
static int rxPrio;
static bool rxPrioRaised;
#endif
static bool cfgPending;

void OpMode_NXDN::enable()
{
    static bool initialised;

    if (!initialised) {
        nxdnLink_init(&receiver, onEvent, NULL);
        initialised = true;
    }
    freq = 0;
    homeFreq = 0;
    cfgPending = false;
    reset();
    startRx = true;
#ifdef CONFIG_NXDN_TX
    txFailed = false;
#endif
    dmrSpeech_setMode(OPMODE_NXDN);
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

void OpMode_NXDN::disable()
{
    startRx = false;
    startTx = false;
#ifdef CONFIG_NXDN_TX
    txFailed = false;
    if (txStream >= 0 || txPath >= 0) {
        txEnd();
        platform_ledOff(RED);
    }
#ifdef CONFIG_VOX
    dmrTxVoxOff();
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
    nxdnLink_reset(&receiver);
    nxdnStatus_reset(0);
}

void OpMode_NXDN::startSampling()
{
    basebandPath = audioPath_request(SOURCE_RTX, SINK_MCU, PRIO_RX);
    basebandId = audioStream_start(basebandPath, baseband, 2 * HALF_SAMPLES,
                                   NXDN_DEMOD_IN_RATE,
                                   STREAM_INPUT | BUF_CIRC_DOUBLE);
}

void OpMode_NXDN::stopSampling()
{
    if (basebandId >= 0)
        audioStream_terminate(basebandId);
    if (basebandPath >= 0)
        audioPath_release(basebandPath);
    basebandId = -1;
    basebandPath = -1;
}

/**
 * Listen where the follower says: a traffic channel (or a frequency it may
 * be on), or back on the control channel. The call followed is shown from
 * its assignment until the traffic channel names it, and ends on the way
 * back.
 */
void OpMode_NXDN::retune()
{
    uint32_t hz = nxdnTrunk_target(&trunk);
    if (hz == 0 || rtxCfg == NULL)
        return;

    /* The signal where it was, for the log */
    int there = radio_getRssi();
    (void)there;
    /* The receiver forgets the signal: a call on it ends */
    bool ranKnown = receiver.ranKnown;
    uint8_t ran = receiver.ran;
    nxdnLink_reset(&receiver);

    rtxCfg->rxFrequency = hz;
    radio_updateConfiguration();
    freq = hz;
    rxHz = hz;
    settle = RETUNE_SETTLE_SAMPLES;
    trafficVoice = false;
    leaveRequest = false;
    namedAction = NXDN_TRUNK_STAY;

    struct nxdnStatus st;
    nxdn_getStatus(&st);
    if (trunk.away && !st.current.active) {
        struct nxdnEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = NXDN_EV_CALL;
        ev.u.call.what = NXDN_CALL_START;
        struct nxdnCall *c = &ev.u.call.call;
        c->ids = true;
        c->group = trunk.call.group;
        c->src = trunk.call.src;
        c->dst = trunk.call.dst;
        c->emergency = trunk.call.emergency;
        c->ranKnown = ranKnown || trunk.ccSeen;
        c->ran = ranKnown ? ran : trunk.ran;
        nxdnStatus_onEvent(&ev, getTick());
        callSeen(&ev);
    } else if (!trunk.away && st.current.active) {
        struct nxdnEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = NXDN_EV_CALL;
        ev.u.call.what = NXDN_CALL_END;
        ev.u.call.call = st.current.call;
        nxdnStatus_onEvent(&ev, getTick());
        logCall(&ev);
    }

    if (trunk.away && trunk.hunting)
        NLOG("nxdn trying %s (%d dBm) for channel %u", mhz(hz),
             trunk.candDbm[trunk.candAt], trunk.call.channel);
    else if (!trunk.away)
        NLOG("nxdn back to the control channel %s: %s (%d dBm there)", mhz(hz),
             trunk.why ? trunk.why : "", there);
    nxdnStatus_setTrunk(trunk.ccSeen && !trunk.away, hz, trunk.away ? hz : 0,
                        trunk.location);
}

/**
 * Measure the frequencies the call may be on, a few ms each, then try the
 * strongest
 */
void OpMode_NXDN::measure()
{
    int16_t dbm[NXDN_TRUNK_HUNT];
    for (uint8_t i = 0; i < trunk.nCand; i++) {
        rtxCfg->rxFrequency = trunk.cand[i];
        radio_updateConfiguration();
        delayMs(MEASURE_MS);
        dbm[i] = (int16_t)radio_getRssi();
    }
    enum nxdnTrunkAction a = nxdnTrunk_measured(&trunk, dbm, getTick());
#ifdef CONFIG_TETRA_LOG
    char list[96] = "";
    size_t at = 0;
    for (uint8_t i = 0; i < trunk.nCand && i < 4 && at < sizeof(list); i++)
        at += snprintf(list + at, sizeof(list) - at, "%s%s %d", i ? ", " : "",
                       mhz(trunk.cand[i]), trunk.candDbm[i]);
    NLOG("nxdn measured: %s", trunk.nCand ? list : "none strong enough");
#endif
    if (a == NXDN_TRUNK_FOLLOW) {
        retune();
        return;
    }
    /* Back on the control channel: its frames were cut */
    rtxCfg->rxFrequency = freq;
    radio_updateConfiguration();
    nxdnLink_reset(&receiver);
    settle = RETUNE_SETTLE_SAMPLES;
}

/** The follower, once per block of samples */
void OpMode_NXDN::follow()
{
    long long now = getTick();

    /* An assignment just heard: tune first. The lock now is the control
     * channel's, not the traffic channel's */
    if (measureRequest) {
        measureRequest = false;
        followRequest = false;
        if (trunk.hunting) {
            measure();
            return;
        }
    }
    if (followRequest) {
        followRequest = false;
        if (trunk.away) {
            retune();
            return;
        }
    }

    if (trunk.away) {
        bool ranOk = receiver.ranKnown && receiver.ran == trunk.ran;
        nxdnTrunk_traffic(&trunk, receiver.locked,
                          receiver.locked && receiver.control, ranOk,
                          trafficVoice, now);
        trafficVoice = false;
    }

    /* The call named there is not the one assigned */
    if (namedAction != NXDN_TRUNK_STAY) {
        if (trunk.why)
            NLOG("nxdn not on %s: %s", mhz(freq), trunk.why);
        namedAction = NXDN_TRUNK_STAY;
        retune();
        return;
    }

    /* Red on a followed call, or an encrypted one: back, and not again
     * while it goes on */
    uint32_t stops = nxdnStatus_stops();
    if (trunk.away && !nxdnStatus_follow())
        leaveRequest = true;
    if (stops != stopsSeen || leaveRequest) {
        stopsSeen = stops;
        if (leaveRequest && nxdnStatus_follow())
            NLOG("nxdn TG %u is encrypted: not followed", trunk.call.dst);
        else if (leaveRequest)
            NLOG("nxdn following turned off");
        leaveRequest = false;
        if (nxdnTrunk_leave(&trunk, now) == NXDN_TRUNK_RETURN) {
            retune();
            return;
        }
    }

    bool trying = trunk.away && trunk.hunting;
    uint32_t was = freq;
    enum nxdnTrunkAction a = nxdnTrunk_tick(&trunk, now);
    if (a != NXDN_TRUNK_STAY) {
        if (trying && trunk.away)
            NLOG("nxdn not on %s: %s", mhz(was), trunk.why ? trunk.why : "");
        retune();
    } else {
        nxdnStatus_setTrunk(trunk.ccSeen && !trunk.away, freq,
                            trunk.away ? trunk.trafficHz : 0, trunk.location);
    }
}

void OpMode_NXDN::update(rtxStatus_t *const rtx, const bool newCfg)
{
    if (newCfg)
        cfgPending = true;

    switch (rtx->opStatus) {
        case OFF:
            radio_disableRtx();
#ifdef CONFIG_NXDN_TX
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
#ifdef CONFIG_NXDN_TX
            if (txWanted(rtx)) {
                stopSampling();
                nxdnLink_reset(&receiver);
                platform_ledOff(GREEN);
                rtx->opStatus = TX;
                startTx = true;
                return;
            }
#endif
            break;

#ifdef CONFIG_NXDN_TX
        case TX:
            if (startTx) {
                startTx = false;
#ifdef CONFIG_ROGER_BEEP
                /* Not for VOX: it would delay the start of what is said */
                if (txByPtt)
                    dmrTxTalkPermit(state.settings.talkPermit);
#endif
                platform_ledOn(RED);
                if (!txBegin(rtx)) {
                    NLOG("nxdn tx: no output stream");
                    txFailed = true;
                    txEnd();
                    dmrSpeech_setMode(OPMODE_NXDN);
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
                dmrSpeech_setMode(OPMODE_NXDN);
                dmrSpeech_start();
                platform_ledOff(RED);
                rtx->opStatus = OFF;
                startRx = true;
                return;
            }
            if (!txNext(rtx)) {
                txEnd();
                dmrSpeech_setMode(OPMODE_NXDN);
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

    /*
     * A new frequency: a new signal. Other settings changes put the
     * radio back on the channel tuned (the home frequency): while
     * following a call, back to its traffic channel
     */
    rtxCfg = rtx;
    bool applyCfg = cfgPending;
    cfgPending = false;
    if ((applyCfg || homeFreq == 0) && rtx->rxFrequency != homeFreq) {
        homeFreq = rtx->rxFrequency;
        freq = homeFreq;
        reset();
    } else if (applyCfg && freq != 0 && rtx->rxFrequency != freq) {
        rtx->rxFrequency = freq;
        radio_updateConfiguration();
    }
    rxHz = freq;

    if (audioPath_getStatus(basebandPath) != PATH_OPEN) {
        sleepFor(0, 10);
        return;
    }

    /* A failed read means samples were lost: the frames' timing jumped */
    dataBlock_t block = inputStream_getData(basebandId);
    if (block.data == NULL) {
        if (dataErrors++ == 0) {
            nxdnLink_reset(&receiver);
            NLOG("nxdn samples lost: resync");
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

    bool want96 = (state.settings.nxdn96 != 0u);
    if (receiver.demod.rate96 != want96) {
        nxdnLink_setRate96(&receiver, want96);
        nxdnLink_reset(&receiver);
    }

#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
    uint32_t start = k_cycle_get_32();
#endif
    nxdnLink_process(&receiver, block.data, (unsigned)block.len);
#if defined(__ZEPHYR__) && defined(CONFIG_TETRA_LOG)
    /* Processing time against the samples' time, for the log */
    busyCycles += k_cycle_get_32() - start;
    busySamples += (uint32_t)block.len;
#endif
    nxdnStatus_setLink(&receiver);
    follow();

#ifdef CONFIG_TETRA_LOG
    if (getTick() - lastSignalLog >= LOG_SIGNAL_MS) {
        lastSignalLog = getTick();
        unsigned load = 0;
#ifdef __ZEPHYR__
        if (busySamples != 0) {
            uint64_t sampleCycles = (uint64_t)busySamples
                                  * sys_clock_hw_cycles_per_sec()
                                  / NXDN_DEMOD_IN_RATE;
            load = (unsigned)((uint64_t)busyCycles * 100 / sampleCycles);
        }
        busyCycles = 0;
        busySamples = 0;
#endif
        NLOG("nxdn signal %d dBm, %s, symbol error %u%%, frames %lu ok %lu "
             "bad%s, cpu %u%%",
             radio_getRssi(), receiver.locked ? "locked" : "no lock",
             (unsigned)(receiver.error * 100.0f),
             (unsigned long)receiver.goodFrames,
             (unsigned long)receiver.badFramesTotal,
             receiver.demod.inverted ? ", inverted" : "", load);
        if (trunk.ccSeen)
            NLOG("nxdn trunked: %s %s, site %06lx, %u channels learnt",
                 trunk.away ? "following on" : "control channel", mhz(freq),
                 (unsigned long)trunk.location, trunk.nMap);
#ifdef CONFIG_DMR_VOICE
        uint32_t frames, errors, played, busy, decodeUs;
        dmrSpeech_stats(&frames, &errors, &played, &busy, &decodeUs);
        if (frames != 0)
            NLOG("nxdn speech: %lu frames, %lu bit errors, %lu played, "
                 "%lu busy, decode up to %lu us",
                 (unsigned long)frames, (unsigned long)errors,
                 (unsigned long)played, (unsigned long)busy,
                 (unsigned long)decodeUs);
        uint32_t dropped, late, delayMs, decodeAvgUs;
        dmrSpeech_queueStats(&dropped, &late, &delayMs, &decodeAvgUs);
        if (frames != 0)
            NLOG("nxdn speech queue: %lu dropped, %lu late, waited up to "
                 "%lu ms, decode %lu us on average",
                 (unsigned long)dropped, (unsigned long)late,
                 (unsigned long)delayMs, (unsigned long)decodeAvgUs);
#ifdef PLATFORM_C62
        {
            uint32_t under, minQ, gap;
            csk6codec_speakerStats(&under, &minQ, &gap);
            if (frames != 0)
                NLOG("nxdn speaker: %lu underruns in all, DSP queue down to "
                     "%lu ms, writes up to %lu ms apart",
                     (unsigned long)under, (unsigned long)minQ,
                     (unsigned long)gap);
        }
#endif
#endif
    }
#endif

    struct nxdnStatus s;
    nxdn_getStatus(&s);
    if (nxdn_shownCall(&s, getTick()) != NULL)
        platform_ledOn(GREEN);
    else
        platform_ledOff(GREEN);
}
