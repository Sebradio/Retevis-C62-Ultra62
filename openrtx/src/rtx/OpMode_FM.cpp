/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/platform.h"
#include "interfaces/delays.h"
#include "hwconfig.h"
#include "interfaces/radio.h"
#include "core/state.h"
#include "core/ui.h"
#include "core/utils.h"
#include "core/roger_beep.h"
#include "core/fast_copy.h"
#include "core/spectrum.h"
#include "core/vox.h"
#include "core/bcast.h"
#include "core/dtmf.h"
#ifdef CONFIG_REMOTE_AUDIO
#include "interfaces/remote_audio.h"
#endif
#include "core/replay.h"
#include "interfaces/audio.h"
#include "core/audio_path.h"
#include "core/audio_stream.h"
#include <string.h>
#include "rtx/OpMode_FM.hpp"
#include "rtx/rtx.h"

#if defined(PLATFORM_TTWRPLUS)
#include "drivers/baseband/AT1846S.h"
#endif

/**
 * \internal
 * On MD-UV3x0 radios the volume knob does not regulate the amplitude of the
 * analog signal towards the audio amplifier but it rather serves to provide a
 * digital value to be fed into the HR_C6000 lineout DAC gain. We thus have to
 * provide the helper function below to keep the real volume level consistent
 * with the knob position.
 */
#if defined(PLATFORM_TTWRPLUS)
void _setVolume()
{
    static uint8_t oldVolume = 0xFF;
    uint8_t volume = platform_getVolumeLevel();

    if(volume == oldVolume)
        return;

    // AT1846S volume control is 4 bit
    AT1846S::instance().setRxAudioGain(volume / 16, volume / 16);
    oldVolume = volume;
}
#endif

#if defined(CONFIG_FAST_COPY) || defined(CONFIG_SPECTRUM)
static bool borrowed;
#endif
#ifdef CONFIG_SPECTRUM
static bool rxChanOpen;
#endif
static long long rfSqlCloseTick;
static bool txRefused;
static bool prevKeyed;

OpMode_FM::OpMode_FM() : rfSqlOpen(false), sqlOpen(false), enterRx(true)
{
}

OpMode_FM::~OpMode_FM()
{
}

void OpMode_FM::enable()
{
    // When starting, close squelch and prepare for entering in RX mode.
    rfSqlOpen      = false;
    sqlOpen        = false;
    enterRx        = true;
    rfSqlCloseTick = 0;
    txRefused      = false;
    prevKeyed      = false;
    #ifdef CONFIG_SPECTRUM
    rxChanOpen = false;
    #endif
}

/*
 * The receive audio path (rxAudioPath) is held while the channel is heard
 * or, with CONFIG_BCAST_FM, while the broadcast radio plays: sqlOpen only
 * tells the channel's squelch.
 */
static bool audioOpen;
#ifdef CONFIG_REMOTE_AUDIO
static bool remoteTx; // This transmission is the computer's
#endif
#ifdef CONFIG_DTMF
/* The DTMF key being sent, 0 for none */
static char dtmfSending;
#endif
/* The transceiver's own audio on (the path turns it on when opened) */
static bool afOn;

#ifdef CONFIG_VOX
static bool voxKeyed;       // VOX has the transmitter keyed
static bool voxMonitoring;  // The microphone is kept captured
static bool voxWaitQuiet;   // After VOX_MAX_MS: not again until quiet
static long long voxLoud;   // Last time the microphone was loud enough
static long long voxStart;  // When VOX keyed up
static long long lastRxOpen; // Last time the squelch was open

/**
 * VOX, on each update: keys up when the microphone is loud enough, not while
 * receiving or just after, and unkeys after the hang time without speech or
 * after VOX_MAX_MS.
 *
 * @return true while VOX wants the transmitter keyed.
 */
static bool voxUpdate(const rtxStatus_t *status, bool sqlOpen)
{
    uint8_t level = state.settings.voxLevel;
    long long now = getTick();
    bool on = (level != 0) && (status->txDisable == 0);

    if(on != voxMonitoring)
    {
        audio_setMicMonitor(on);
        voxMonitoring = on;
    }
    if(!on)
    {
        voxKeyed = false;
        voxWaitQuiet = false;
        return false;
    }

    if(sqlOpen)
        lastRxOpen = now;

    bool loud = platform_getMicLevel() >= vox_threshold(level);
    if(voxKeyed)
    {
        if(loud)
            voxLoud = now;
        if((now - voxLoud) > (long long) vox_hangMs(state.settings.voxDelay))
            voxKeyed = false;
        else if((now - voxStart) > VOX_MAX_MS)
        {
            voxKeyed = false;
            voxWaitQuiet = true;
        }
        return voxKeyed;
    }

    if(voxWaitQuiet)
    {
        if(!loud)
            voxWaitQuiet = false;
        return false;
    }

    if(loud && (status->opStatus == RX) && !sqlOpen
       && ((now - lastRxOpen) > VOX_RX_GUARD_MS))
    {
        voxKeyed = true;
        voxLoud = now;
        voxStart = now;
    }
    return voxKeyed;
}
#endif

void OpMode_FM::disable()
{
    // Clean shutdown.
    platform_ledOff(GREEN);
    platform_ledOff(RED);
    audioPath_release(rxAudioPath);
    audioPath_release(txAudioPath);
    audioOpen = false;
    afOn      = false;
    #ifdef CONFIG_REPLAY
    audio_setRxRecord(false);
    #endif
    #ifdef CONFIG_BCAST_FM
    bcast_halt();
    #endif
    #ifdef CONFIG_SPECTRUM
    spectrum_stop();
    if(borrowed)
        spectrum_run(false, false);
    rxChanOpen = false;
    #endif
    #if defined(CONFIG_FAST_COPY) || defined(CONFIG_SPECTRUM)
    borrowed = false;
    #endif
    radio_disableRtx();
    rfSqlOpen      = false;
    sqlOpen        = false;
    enterRx        = false;
    rfSqlCloseTick = 0;
    txRefused      = false;
    prevKeyed      = false;
    #ifdef CONFIG_VOX
    if(voxMonitoring)
        audio_setMicMonitor(false);
    voxMonitoring = false;
    voxKeyed = false;
    #endif
}

#ifdef CONFIG_ROGER_BEEP
/* Local sounds: 8 kHz */
#define LOCAL_RATE 8000
/* Longest local sound: 0.3 s */
#define LOCAL_MAX_SAMPLES (LOCAL_RATE * 3 / 10)

/* The sound being played, shared by all of them */
#ifdef CONFIG_FM_SOUND_SECTION
static int16_t localSound[LOCAL_MAX_SAMPLES]
    __attribute__((section(CONFIG_FM_SOUND_SECTION)));
#else
static int16_t localSound[LOCAL_MAX_SAMPLES];
#endif

/**
 * Play a sound in the radio's own speaker, blocking until it ends.
 *
 * @param tone: samples at LOCAL_RATE.
 * @param n: number of samples.
 */
static void playLocal(const int16_t *tone, size_t n)
{
    static stream_sample_t buf[2 * 240]; // Two halves of 30 ms
    const size_t half = sizeof(buf) / sizeof(buf[0]) / 2;

    if (n == 0)
        return;

    pathId path = audioPath_request(SOURCE_MCU, SINK_SPK, PRIO_PROMPT);
    if (audioPath_getStatus(path) != PATH_OPEN) {
        audioPath_release(path);
        return;
    }

    memset(buf, 0, sizeof(buf));
    streamId stream = audioStream_start(path, buf, 2 * half, LOCAL_RATE,
                                        STREAM_OUTPUT | BUF_CIRC_DOUBLE);
    if (stream < 0) {
        audioPath_release(path);
        return;
    }

    outputStream_sync(stream, false);
    // The sound, then two halves of silence so that all of it plays
    for (size_t pos = 0; pos < n + 2 * half; pos += half) {
        stream_sample_t *out = outputStream_getIdleBuffer(stream);
        if (out == NULL)
            break;
        for (size_t i = 0; i < half; i++)
            out[i] = (pos + i < n) ? tone[pos + i] : 0;
        outputStream_sync(stream, true);
    }

    audioStream_stop(stream);
    audioPath_release(path);
}
#endif

#ifdef CONFIG_ROGER_BEEP
/**
 * Play a talk permit tone in the radio's own speaker, blocking until it
 * ends, before the transmitter keys up.
 *
 * @param style: talk permit style, 0 for none.
 */
static void playTalkPermit(uint8_t style)
{
    size_t n = talkPermit_render(style, localSound, LOCAL_MAX_SAMPLES);
    playLocal(localSound, n);
}
#endif

void OpMode_FM::update(rtxStatus_t *const status, const bool newCfg)
{
    (void) newCfg;

    #if defined(CONFIG_FAST_COPY) || defined(CONFIG_SPECTRUM)
    // Fast copy or the spectrum view has the radio: no reception, no
    // transmission
    bool borrow = false;
    unsigned int borrowSleepMs = 10;
    #ifdef CONFIG_FAST_COPY
    borrow = fastCopy_run(getTick());
    #endif
    #ifdef CONFIG_SPECTRUM
    if(!borrow)
    {
        bool silent = (sql_levelToDbm(status->sqlLevel)
                       <= SPECTRUM_SQL_FLOOR_DBM);
        borrow = spectrum_run(rxChanOpen, silent);
        // The sweep sleeps through each point's settle time already: only
        // a short yield here, not another 10 ms per point
        borrowSleepMs = 1;
    }
    #endif
    if(borrow)
    {
        if(audioOpen)
        {
            audioPath_release(rxAudioPath);
            audioOpen = false;
            afOn = false;
        }
        rfSqlOpen = false;
        rfSqlCloseTick = 0;
        sqlOpen = false;
        #ifdef CONFIG_SPECTRUM
        rxChanOpen = false;
        #endif
        borrowed = true;
        // Not receiving: the rtx RSSI filter skips the swept points and
        // starts again from a fresh reading at the rx frequency
        status->opStatus = OFF;
        sleepFor(0u, borrowSleepMs);
        return;
    }
    if(borrowed)
    {
        // Receive normally again, with the configuration's settings
        borrowed = false;
        radio_disableRtx();
        status->opStatus = OFF;
        enterRx = true;
    }
    #endif

    #if defined(PLATFORM_TTWRPLUS)
    // Set output volume by changing the HR_C6000 DAC gain
    _setVolume();
    #endif

    // RX logic
    bool chanOpen = false;
    bool toneSql  = false;
    if(status->opStatus == RX)
    {
        // RF squelch mechanism (FM-01 / FM-05 / TOOL-01)
        bool isAm       = (status->opMode == OPMODE_AM);
        bool useToneSql = (status->rxToneEn == 1) && !isAm;
        rssi_t squelch  = isAm ? sql_amLevelToDbm(status->sqlLevel)
                               : sql_levelToDbm(status->sqlLevel);
        rssi_t effSql   = squelch;
        rssi_t rssi     = rtx_getRssi();
        rssi_t hyst     = isAm ? 1 : 2;
        long long hold  = isAm ? 250 : 180;
        bool scanRaised = false;

        if(ui_scanActive() && !useToneSql)
        {
            if(isAm && (status->sqlLevel == 0))
            {
                effSql     = -120;
                scanRaised = true;
            }
            else if(!isAm && (effSql <= SPECTRUM_SQL_FLOOR_DBM))
            {
                effSql     = SPECTRUM_SQL_FLOOR_DBM + 2;
                scanRaised = true;
            }
        }

        if((status->sqlLevel == 0) && !scanRaised)
        {
            rfSqlOpen      = true;
            rfSqlCloseTick = 0;
        }
        else
        {
            long long now = getTick();
            if(!rfSqlOpen)
            {
                if(rssi > (effSql + hyst))
                {
                    rfSqlOpen      = true;
                    rfSqlCloseTick = 0;
                }
            }
            else
            {
                if(rssi < (effSql - hyst))
                {
                    if(rfSqlCloseTick == 0)
                        rfSqlCloseTick = now;
                    else if((now - rfSqlCloseTick) >= hold)
                    {
                        rfSqlOpen      = false;
                        rfSqlCloseTick = 0;
                    }
                }
                else
                {
                    rfSqlCloseTick = 0;
                }
            }
        }

        // Local flags for current RF and tone squelch status
        bool rfSql = (!useToneSql && rfSqlOpen);
        #ifdef CONFIG_SPECTRUM
        // A squelch at the noise floor is always open: the scope sweeps on,
        // silent, rather than holding on noise for good
        rssi_t specFloor = isAm ? -132 : SPECTRUM_SQL_FLOOR_DBM;
        if((squelch <= specFloor) && spectrum_requested())
        {
            rfSql = false;
            if(!useToneSql)
                rfSqlOpen = false;
        }
        #endif
        toneSql = useToneSql
               && (rfSqlOpen || (status->sqlLevel == 0))
               && radio_checkRxDigitalSquelch();
        chanOpen = rfSql || toneSql;
        if(status->monitor)
            chanOpen = true;
    }
    else if((status->opStatus == OFF) && enterRx)
    {
        radio_disableRtx();

        radio_enableRx();
        status->opStatus = RX;
        enterRx = false;
    }

    // The broadcast radio, muted while the channel is heard or keyed
    bool bcastPlay = false;
    #ifdef CONFIG_BCAST_FM
    bcastPlay = bcast_update(chanOpen, status->opStatus == TX, getTick())
             && (status->opStatus == RX);
    #endif

    // Audio control
    if(status->opStatus == RX)
    {
        bool want = chanOpen || bcastPlay;
        if(!audioOpen && want)
        {
            rxAudioPath = audioPath_request(SOURCE_RTX, SINK_SPK, PRIO_RX);
            if(rxAudioPath > 0)
            {
                audioOpen = true;
                afOn = true;
            }
        }

        if(audioOpen && !want)
        {
            audioPath_release(rxAudioPath);
            audioOpen = false;
            afOn = false;
        }

        #ifdef CONFIG_BCAST_FM
        // The transceiver's audio only for the channel: the broadcast radio
        // alone is heard through the same path. Without it the path is only
        // open for the channel, and the audio driver turns that audio on.
        if(audioOpen && (afOn != chanOpen))
        {
            if(chanOpen)
                radio_enableAfOutput();
            else
                radio_disableAfOutput();
            afOn = chanOpen;
        }
        #endif

        sqlOpen = chanOpen && audioOpen;
        #ifdef CONFIG_SPECTRUM
        rxChanOpen = chanOpen;
        #endif
    }

    #ifdef CONFIG_REPLAY
    // Instant replay keeps what is heard of the channel
    audio_setRxRecord(sqlOpen && (status->opStatus == RX));
    /* What it is, for the call history: the channel or the frequency */
    static bool tagged;
    if(sqlOpen && (status->opStatus == RX) && !tagged)
    {
        struct replayTag tag;
        memset(&tag, 0, sizeof(tag));
        tag.mode = OPMODE_FM;
        tag.hz = status->rxFrequency;
        strncpy(tag.channel, state.channel.name, sizeof(tag.channel) - 1);
        replay_setTag(&tag);
    }
    tagged = sqlOpen && (status->opStatus == RX);
    #endif


    // TX logic: PTT, or VOX (not while something is heard: the speaker
    // would key it)
    bool ptt   = platform_getPttStatus();
    bool keyed = ptt;
    #ifdef CONFIG_VOX
    keyed = voxUpdate(status, sqlOpen || bcastPlay) || ptt;
    #endif

    if(!keyed)
        txRefused = false;

    if(keyed && (status->opStatus != TX))
    {
        if((status->txDisable != 0) || (status->opMode == OPMODE_AM))
        {
            // Rising edge only so a mid-TX TOT cut-off is not overwritten
            if(!prevKeyed && !txRefused)
            {
                rtx_setTxRefuse(TX_REFUSE_RX_ONLY);
                txRefused = true;
            }
        }
        else if(!txRefused)
        {
            uint8_t bcl = state.settings.fmBcl;
            bool bclBlock = ((bcl == 1u) && rfSqlOpen)
                         || ((bcl == 2u) && rfSqlOpen && !toneSql);
            if(bclBlock)
            {
                txRefused = true;
                rtx_setTxRefuse(TX_REFUSE_BUSY);
            }
        }
    }

    if(keyed && !txRefused && (status->opStatus != TX) && (status->txDisable == 0))
    {
        audioPath_release(rxAudioPath);
        audioOpen = false;
        afOn = false;
        sqlOpen = false;
        rfSqlCloseTick = 0;
        #ifdef CONFIG_SPECTRUM
        rxChanOpen = false;
        #endif
        radio_disableRtx();

        #ifdef CONFIG_ROGER_BEEP
        // Not for VOX: it would delay the start of what is said
        if(ptt)
            playTalkPermit(state.settings.talkPermit);
        #endif

        #ifdef CONFIG_REMOTE_AUDIO
        // A computer's PTT: its microphone, not the radio's
        remoteTx = remoteAudio_active();
        if(remoteTx)
        {
            txAudioPath = -1;
            remoteAudio_startTx();
        }
        else
        #endif
        txAudioPath = audioPath_request(SOURCE_MIC, SINK_RTX, PRIO_TX);
        radio_enableTx();

        status->opStatus = TX;
        #ifdef CONFIG_DTMF
        dtmf_clear();
        dtmfSending = 0;
        #endif
    }

    #ifdef CONFIG_DTMF
    // A keypad key held while transmitting: its DTMF tones
    if(keyed && (status->txDisable == 0) && (status->opStatus == TX)
       && (dtmf_current() != dtmfSending))
    {
        uint16_t low = 0, high = 0;
        dtmfSending = dtmf_current();
        if(dtmfSending != 0)
            dtmf_tones(dtmfSending, &low, &high);
        radio_setTxDtmf(low, high);
    }
    #endif

    if((!keyed || (status->txDisable != 0)) && (status->opStatus == TX))
    {
        if(status->txDisable != 0)
            txRefused = true;

        #ifdef CONFIG_DTMF
        if(dtmfSending != 0)
        {
            radio_setTxDtmf(0, 0);
            dtmfSending = 0;
        }
        #endif

        #ifdef CONFIG_ROGER_BEEP
        if(status->txDisable == 0)
            rogerBeep_play(state.settings.rogerBeep, radio_setTxTone);
        #endif

        #ifdef CONFIG_REMOTE_AUDIO
        if(remoteTx)
        {
            remoteAudio_stopTx();
            remoteTx = false;
        }
        #endif
        audioPath_release(txAudioPath);
        radio_disableRtx();

        status->opStatus = OFF;
        enterRx = true;
        sqlOpen = false;  // Force squelch to be redetected.
        rfSqlCloseTick = 0;
        #ifdef CONFIG_SPECTRUM
        rxChanOpen = false;
        #endif
    }

    prevKeyed = keyed;

    // Led control logic
    switch(status->opStatus)
    {
        case RX:
            if(toneSql)
            {
                platform_ledOn(GREEN);  // Red + green LEDs ("orange"): tone squelch open
                platform_ledOn(RED);
            }
            else if(rfSqlOpen)
            {
                platform_ledOn(GREEN);  // Green LED only: RF squelch open
                platform_ledOff(RED);
            }
            else
            {
                platform_ledOff(GREEN);
                platform_ledOff(RED);
            }

            break;

        case TX:
            platform_ledOff(GREEN);
            platform_ledOn(RED);
            break;

        default:
            platform_ledOff(GREEN);
            platform_ledOff(RED);
            break;
    }

    // Sleep thread for 30ms for 33Hz update rate
    sleepFor(0u, 30u);
}

bool OpMode_FM::rxSquelchOpen()
{
    return sqlOpen;
}
