/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "hwconfig.h"
#include <pthread.h>
#include "core/ui.h"
#ifdef PLATFORM_MOD17
#include "ui/ui_mod17.h"
#else
#include "ui/ui_default.h"
#endif
#include "core/state.h"
#include "core/threads.h"
#include "core/graphics.h"
#include "interfaces/platform.h"
#include "interfaces/delays.h"
#ifdef CONFIG_TETRA
#include "protocols/TETRA/TetraStatus.h"
#endif
#include "interfaces/radio.h"
#include "core/event.h"
#include "rtx/rtx.h"
#include <string.h>
#include "core/utils.h"
#include "core/input.h"
#include "core/backup.h"
#include "core/gps.h"
#include "core/voicePrompts.h"
#ifdef CONFIG_APRS
#include "core/aprs.h"
#endif
#ifdef CONFIG_SPECTRUM
#include "core/spectrum.h"
#endif

#if defined(PLATFORM_TTWRPLUS)
#include "pmu.h"
#endif

/* Mutex for concurrent access to RTX state variable */
pthread_mutex_t rtx_mutex;

/**
 * \internal Thread managing user input and UI
 */

/**
 * A channel's tone for the rtx configuration: a CTCSS frequency, or with
 * CONFIG_DCS a DCS code (core/cps.h, RTX_TONE_DCS).
 */
static uint16_t toneConfig(uint8_t index, bool dcs, bool inverted)
{
#ifdef CONFIG_DCS
    if (dcs)
        return RTX_TONE_DCS | (inverted ? RTX_TONE_DCS_INV : 0)
             | dcs_code[index % DCS_CODE_NUM];
#else
    (void)dcs;
    (void)inverted;
#endif
    return ctcss_tone[index % CTCSS_FREQ_NUM];
}

void *ui_threadFunc(void *arg)
{
    (void) arg;

    kbd_msg_t   kbd_msg;
    rtxStatus_t rtx_cfg = { 0 };
    bool        sync_rtx = true;
    bool        prev_low_bat_cap = false;
    long long   time     = 0;

    // Load initial state and update the UI
    ui_saveState();
    ui_updateGUI();

    // Keep the splash screen briefly (startup sound already held it on screen)
#ifdef CONFIG_STARTUP_SOUND
    if(!state.settings.startupSoundOff)
        sleepFor(0u, 200u);
    else
        sleepFor(1u, 0u);
#else
    sleepFor(1u, 0u);
#endif
    gfx_render();

    while(state.devStatus != SHUTDOWN)
    {
        time = getTick();
#ifdef TARGET_C62
        platform_wdtHeartbeat(0);
#endif

        if(input_scanKeyboard(&kbd_msg))
        {
            ui_pushEvent(EVENT_KBD, kbd_msg.value);
        }

        pthread_mutex_lock(&state_mutex);   // Lock r/w access to radio state
        ui_updateFSM(&sync_rtx);            // Update UI FSM
#ifdef CONFIG_TETRA
        // The cell received in T mode, kept as the VFO (state.h); forgotten
        // when a channel or frequency is picked
        if(sync_rtx)
            state.tetraCellHz = 0;
        else if(state.channel.mode == OPMODE_TETRA)
        {
            uint32_t cell = tetraStatus_cellFreq();
            if(cell != 0)
                state.tetraCellHz = cell;
        }
#endif
#ifdef CONFIG_APRS
        aprs_setFrequency(state.settings.aprsFreq);
#endif
        ui_saveState();                     // Save local state copy
        bool low_bat_cap = (!state.charging && state.charge <= 10u);
        if(low_bat_cap != prev_low_bat_cap)
        {
            prev_low_bat_cap = low_bat_cap;
            sync_rtx = true;
        }
        pthread_mutex_unlock(&state_mutex); // Unlock r/w access to radio state

        vp_tick();                           // continue playing voice prompts in progress if any.

#ifdef C62_REMOTE
        // The remote control changed the channel
        extern volatile bool ui_rtxSyncRequest;
        if(ui_rtxSyncRequest)
        {
            ui_rtxSyncRequest = false;
            sync_rtx = true;
        }
#endif

        // If synchronization needed take mutex and update RTX configuration
        if(sync_rtx)
        {
            pthread_mutex_lock(&rtx_mutex);
            rtx_cfg.opMode      = state.channel.mode;
            rtx_cfg.bandwidth   = state.channel.bandwidth;
            rtx_cfg.rxFrequency = state.channel.rx_frequency;
            rtx_cfg.txFrequency = state.channel.tx_frequency;
            rtx_cfg.txPower     = state.channel.power;
            rtx_cfg.sqlLevel    = state.settings.sqlLevel;
            rtx_cfg.rxToneEn    = state.channel.fm.rxToneEn;
            rtx_cfg.rxTone      = toneConfig(state.channel.fm.rxTone,
                                             state.channel.rxDcs,
                                             state.channel.rxDcsInv);
            rtx_cfg.txToneEn    = state.channel.fm.txToneEn;
            rtx_cfg.txTone      = toneConfig(state.channel.fm.txTone,
                                             state.channel.txDcs,
                                             state.channel.txDcsInv);
            rtx_cfg.toneEn      = state.tone_enabled;
            rtx_cfg.monitor     = state.monitor ? 1u : 0u;

            // FM Reverse: swap RX/TX frequency and tones in rtx_cfg without
            // mutating state.channel.
            if(state.reverse && (state.channel.mode == OPMODE_FM)
               && (state.channel.rx_frequency != state.channel.tx_frequency))
            {
                freq_t tmpF         = rtx_cfg.rxFrequency;
                rtx_cfg.rxFrequency = rtx_cfg.txFrequency;
                rtx_cfg.txFrequency = tmpF;

                uint8_t  tmpEn   = rtx_cfg.rxToneEn;
                uint16_t tmpTone = rtx_cfg.rxTone;
                rtx_cfg.rxToneEn = rtx_cfg.txToneEn;
                rtx_cfg.rxTone   = rtx_cfg.txTone;
                rtx_cfg.txToneEn = tmpEn;
                rtx_cfg.txTone   = tmpTone;
            }

            // Staged low battery (SYS-04): cap TX power to 1 W at <= 10%
            if(!state.charging && (state.charge <= 10u)
               && (rtx_cfg.txPower > 1000u))
            {
                rtx_cfg.txPower = 1000u;
            }

            // Enable Tx if channel allows it and we are in UI main screen
            rtx_cfg.txDisable = state.channel.rx_only || state.txDisable;

            // Dual-Watch priority peek: override RX frequency without mutating
            // state.channel, open carrier squelch, and lock out TX on dwFreq.
            if(ui_dwActive() && (state.settings.dwFreq != 0))
            {
                rtx_cfg.rxFrequency = state.settings.dwFreq;
                rtx_cfg.rxToneEn    = 0;
                rtx_cfg.txDisable   = 1;
            }

            // Copy new M17 CAN, source and destination addresses
            rtx_cfg.can = state.settings.m17_can;
            rtx_cfg.canRxEn = state.settings.m17_can_rx;
            strncpy(rtx_cfg.source_address,      state.settings.callsign, 10);
            strncpy(rtx_cfg.destination_address, state.settings.m17_dest, 10);

#ifdef CONFIG_APRS
            // APRS has the radio: its own mode and frequency, FM without
            // tones; state.channel is kept for when it stops. 25 kHz: 2 m
            // APRS is wide FM (+-3.5 kHz), which narrow would overdrive
            if(aprs_requested())
            {
                rtx_cfg.opMode      = OPMODE_APRS;
                rtx_cfg.bandwidth   = BW_25;
                rtx_cfg.rxFrequency = aprs_frequency();
                rtx_cfg.txFrequency = rtx_cfg.rxFrequency;
                rtx_cfg.rxToneEn    = 0;
                rtx_cfg.txToneEn    = 0;
                rtx_cfg.toneEn      = false;
                // The UI's menu TX lock is for the PTT, which APRS ignores:
                // it keys up only for the PC link's frames
                rtx_cfg.txDisable   = 0;
            }
#endif
#ifdef CONFIG_SPECTRUM
            // Band scope sweeps through OpMode_FM regardless of the radio's
            // active mode; state.channel is kept intact for when it closes.
            if(spectrum_requested())
            {
                rtx_cfg.opMode    = OPMODE_FM;
                rtx_cfg.rxToneEn  = 0;
                rtx_cfg.txToneEn  = 0;
                rtx_cfg.toneEn    = false;
                rtx_cfg.txDisable = 1;
            }
#endif

            // Staged low battery (SYS-04): force TX disable on LOW_BAT screen
            if(state.ui_screen == LOW_BAT)
            {
                rtx_cfg.txDisable = 1;
            }

            pthread_mutex_unlock(&rtx_mutex);

            rtx_configure(&rtx_cfg);
            sync_rtx = false;
        }

        // Update UI and render on screen, if necessary
        if(ui_updateGUI() == true)
        {
            gfx_render();
        }

        // 40Hz update rate for keyboard and UI
        time += 25;
        sleepUntil(time);
    }

    ui_terminate();
    gfx_terminate();

    return NULL;
}

/**
 * \internal Thread managing the device and update the global state variable.
 */
void *main_thread(void *arg)
{
    (void) arg;

    long long time = 0;

    #if defined(CONFIG_GPS)
    const struct gpsDevice *gps = platform_initGps();
    if(gps != NULL)
        state.gpsDetected = true;
    #endif

    while(state.devStatus != SHUTDOWN)
    {
        time = getTick();

        #if defined(PLATFORM_TTWRPLUS)
        pmu_handleIRQ();
        #endif

        // Check if power off is requested
        pthread_mutex_lock(&state_mutex);
        if(platform_pwrButtonStatus() == false)
            state.devStatus = SHUTDOWN;
        pthread_mutex_unlock(&state_mutex);

        // Run GPS task
        #if defined(CONFIG_GPS)
        gps_task(gps);
        #endif

        // Run state update task
        state_task();

        #ifdef TARGET_C62
        platform_wdtFeed();
        #endif

        // Run this loop once every 5ms
        time += 5;
        sleepUntil(time);
    }

    return NULL;
}

/**
 * \internal Thread for RTX management.
 */
void *rtx_threadFunc(void *arg)
{
    (void) arg;

    rtx_init(&rtx_mutex);

    while(state.devStatus == RUNNING)
    {
        #ifdef TARGET_C62
        platform_wdtHeartbeat(1);
        #endif
        rtx_task();
    }

    rtx_terminate();

    return NULL;
}

/**
 * \internal This function creates all the system tasks and mutexes.
 */
void create_threads()
{
    // Create RTX state mutex
    pthread_mutex_init(&rtx_mutex, NULL);

    // Create rtx radio thread
    pthread_attr_t rtx_attr;
    pthread_attr_init(&rtx_attr);

    #ifndef __ZEPHYR__
    pthread_attr_setstacksize(&rtx_attr, RTX_THREAD_STKSIZE);
    #else
    void *rtx_thread_stack = malloc(RTX_THREAD_STKSIZE * sizeof(uint8_t));
    pthread_attr_setstack(&rtx_attr, rtx_thread_stack, RTX_THREAD_STKSIZE);
    #endif

    #ifdef _MIOSIX
    // Max priority for RTX thread when running with miosix rtos
    struct sched_param param;
    param.sched_priority = THREAD_PRIO_HIGH;
    pthread_attr_setschedparam(&rtx_attr, &param);
    #elif defined(__ZEPHYR__)
    // Give RTX thread higher priority than UI thread so display SPI/rendering
    // never starves real-time demodulation and voice decoding in any mode.
    struct sched_param rtx_param;
    pthread_attr_setschedpolicy(&rtx_attr, SCHED_RR);
    rtx_param.sched_priority = sched_get_priority_max(SCHED_RR);
    pthread_attr_setschedparam(&rtx_attr, &rtx_param);
    #endif

    pthread_t rtx_thread;
    pthread_create(&rtx_thread, &rtx_attr, rtx_threadFunc, NULL);

    // Create UI thread
    pthread_attr_t ui_attr;
    pthread_attr_init(&ui_attr);

    #ifndef __ZEPHYR__
    pthread_attr_setstacksize(&ui_attr, UI_THREAD_STKSIZE);
    #elif defined(CONFIG_UI_STACK_SECTION)
    // In that section (on the C62, PSRAM), out of the heap that Codec2 and
    // the other threads' stacks need
    static uint8_t ui_thread_stack[UI_THREAD_STKSIZE]
        __attribute__((section(CONFIG_UI_STACK_SECTION), aligned(8)));
    pthread_attr_setstack(&ui_attr, ui_thread_stack, UI_THREAD_STKSIZE);
    #else
    void *ui_thread_stack = malloc(UI_THREAD_STKSIZE * sizeof(uint8_t));
    pthread_attr_setstack(&ui_attr, ui_thread_stack, UI_THREAD_STKSIZE);
    #endif

    pthread_t ui_thread;
    pthread_create(&ui_thread, &ui_attr, ui_threadFunc, NULL);
}
