/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifdef CONFIG_CHEDITS
#include "core/chedits.h"
#endif
#include "core/ui.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "core/event.h"
#include "core/state.h"
#include "core/battery.h"
#include "hwconfig.h"
#include "interfaces/platform.h"
#include "interfaces/nvmem.h"
#include "interfaces/delays.h"
#ifdef CONFIG_NVM_SAVE_ON_CHANGE
#include "core/crc.h"
#endif
#ifdef CONFIG_P25
#include "core/chlist.h"
#endif

state_t state;
pthread_mutex_t state_mutex;
static long long int lastUpdate = 0;
#if !defined(PLATFORM_GD77) && !defined(PLATFORM_DM1801)
static uint32_t vbat_q8 = 0;
#endif

/* Fallback for targets that have not yet implemented platform_isCharging() */
__attribute__((weak)) bool platform_isCharging(void)
{
    return false;
}

// Commonly used frequency steps, expressed in Hz
const uint32_t freq_steps[] = { 1000,  5000,  6250,  8333,  10000, 12500,
                                15000, 20000, 25000, 50000, 100000 };
const size_t n_freq_steps = sizeof(freq_steps) / sizeof(freq_steps[0]);

static void state_sanitiseSettings(void)
{
    settings_t *s = &state.settings;

    if (s->brightness > 100)
        s->brightness = 100;
    if (s->sqlLevel > 15)
        s->sqlLevel = 15;
    if (s->display_timer > TIMER_1H)
        s->display_timer = TIMER_30S;
    if (s->dimTimer > TIMER_1H)
        s->dimTimer = TIMER_OFF;
    if (s->dimLevel > DIM_LEVEL_MAX)
        s->dimLevel = 0;
    if (s->batteryStyle > BATTERY_PERCENT_IN_ICON)
        s->batteryStyle = BATTERY_ICON_PERCENT;
    if (s->utc_timezone < -24 || s->utc_timezone > 28)
        s->utc_timezone = 0;
    if (s->stepIndex > n_freq_steps)
        s->stepIndex = 0;
    if (s->aprsSsid > 16)
        s->aprsSsid = 7;
    if (s->aprsBeaconMsg > 5)
        s->aprsBeaconMsg = 0;
    if (s->aprsBeaconInt > 4)
        s->aprsBeaconInt = 0;
    if (s->aprsLatE4 < -900000 || s->aprsLatE4 > 900000)
        s->aprsLatE4 = 0;
    if (s->aprsLonE4 < -1800000 || s->aprsLonE4 > 1800000)
        s->aprsLonE4 = 0;
    if (s->aprsSymbol > 7)
        s->aprsSymbol = 0;
    if (s->aprsPath > 4)
        s->aprsPath = 0;
    if (s->scanRangeStep >= n_freq_steps)
        s->scanRangeStep = 4;
    if (s->ysfDgId > 99)
        s->ysfDgId = 0;
    if (s->ysfTxDgId > 99)
        s->ysfTxDgId = 0;
    if (s->p25Nac > 4096)
        s->p25Nac = 0;
    if (s->p25TxNac > 4096)
        s->p25TxNac = 0;
    if (s->nxdnRan > 64)
        s->nxdnRan = 0;
    if (s->nxdnTxRan > 64)
        s->nxdnTxRan = 0;
#ifdef CONFIG_DMR_RX
    if (s->dmrColourCode > 16)
        s->dmrColourCode = 0;
#endif
    if (s->dmrTxCc > 16)
        s->dmrTxCc = 0;
    if (s->dstarRefNum > 999)
        s->dstarRefNum = 0;
    if (s->dstarRefPrefix > 2)
        s->dstarRefPrefix = 0;
    if (s->dstarRefMod > 4)
        s->dstarRefMod = 0;

    s->callsign[sizeof(s->callsign) - 1] = '\0';
    s->m17_dest[sizeof(s->m17_dest) - 1] = '\0';
    s->M17_meta_text[sizeof(s->M17_meta_text) - 1] = '\0';
    s->ysfRadioId[sizeof(s->ysfRadioId) - 1] = '\0';
    s->dstarTxUr[sizeof(s->dstarTxUr) - 1] = '\0';
    s->dstarTxRpt1[sizeof(s->dstarTxRpt1) - 1] = '\0';
    s->dstarTxRpt2[sizeof(s->dstarTxRpt2) - 1] = '\0';
    s->aprsComment[sizeof(s->aprsComment) - 1] = '\0';
}

void state_init()
{
    pthread_mutex_init(&state_mutex, NULL);

    /*
     * Try loading settings from nonvolatile memory and default to sane values
     * in case of failure.
     */
    if (nvm_readSettings(&state.settings) < 0) {
        state.settings = default_settings;
    }

    /*
     * Try loading VFO configuration from nonvolatile memory and default to sane
     * values in case of failure.
     */
    if (nvm_readVfoChannelData(&state.channel) < 0) {
        state.channel = cps_getDefaultChannel();
    }

    /*
     * The VFO is stored from the current channel, maybe a receive-only one
     * of a channel list: the VFO itself can always transmit, except on a
     * trunked P25 site channel.
     */
#ifdef CONFIG_P25
    if (state.channel.mode != OPMODE_P25
        || (state.channel.p25.flags & CHLIST_P25_CH_SITE) == 0)
#endif
        state.channel.rx_only = 0;

#ifdef CONFIG_CHEDITS
    /* The memory channels' edits (core/chedits.h) */
    chedits_init();
#endif

/*
     * Initialise remaining fields
     */
#ifdef CONFIG_RTC
    state.time = platform_getCurrentTime();
#endif
    state.v_bat = platform_getVbat();
#if !defined(PLATFORM_GD77) && !defined(PLATFORM_DM1801)
    vbat_q8 = (uint32_t)state.v_bat << 8;
#endif
    state.charging = platform_isCharging();
    state.charge = battery_getCharge(state.v_bat);
    state.rssi = -127.0f;
    state.volume = platform_getVolumeLevel();

    state.channel_index = 0; // Set default channel index (it is 0-based)
    state.bank_enabled = false;
    state.rtxStatus = RTX_OFF;
    state.emergency = false;
    state.txDisable = false;

    state_sanitiseSettings();

    if (state.settings.stepIndex > 0u
        && (size_t)(state.settings.stepIndex - 1u) < n_freq_steps) {
        state.step_index = state.settings.stepIndex - 1u;
    } else {
        state.step_index = 4; // Default frequency step 12.5kHz
    }
}

/**
 * The channel stored as the VFO: the one in use, or in T mode the cell it
 * was last received on (state.tetraCellHz).
 */
static channel_t vfoToStore(void)
{
    channel_t vfo = state.channel;
    /* On a memory channel (settings.memChannel), the VFO is kept apart */
    if ((state.settings.memChannel != 0)
        && (state.vfo_channel.rx_frequency != 0)) {
        vfo = state.vfo_channel;
        return vfo;
    }
#ifdef CONFIG_TETRA
    if ((vfo.mode == OPMODE_TETRA) && (state.tetraCellHz != 0)) {
        vfo.rx_frequency = state.tetraCellHz;
        vfo.tx_frequency = state.tetraCellHz;
        vfo.name[0] = '\0';
    }
#endif
    return vfo;
}

void state_terminate()
{
    // Never store a brightness of 0 to avoid booting with a black screen
    if (state.settings.brightness == 0) {
        state.settings.brightness = 5;
    }

    channel_t vfo = vfoToStore();
    nvm_writeSettingsAndVfo(&state.settings, &vfo);
    pthread_mutex_destroy(&state_mutex);
}

#ifdef CONFIG_NVM_SAVE_ON_CHANGE
/*
 * Settings and VFO saved some seconds after they last changed, for radios
 * where saving at power off is not reliable.
 */
#define SAVE_CHECK_MS 1000
#define SAVE_DELAY_MS 5000
#define SAVE_QUICK_MS 1000
#define SAVE_RETRY_MS 60000 /* After a failed save */

uint32_t state_nvmSaves;
static uint32_t savedCrc;   /* What is stored, or was loaded at boot */
static uint32_t pendingCrc; /* Changed contents waiting to settle */
static long long pendingSince;
static long long lastCheck;
static bool crcKnown;
static volatile bool quickSaveReq;

void state_requestQuickSave()
{
    quickSaveReq = true;
}

static void saveOnChange()
{
    long long now = getTick();
    bool quick = quickSaveReq;
    if (!quick && (now - lastCheck) < SAVE_CHECK_MS)
        return;
    lastCheck = now;

    settings_t settings;
    channel_t vfo;
    pthread_mutex_lock(&state_mutex);
    settings = state.settings;
    vfo = vfoToStore();
    pthread_mutex_unlock(&state_mutex);
#ifdef CONFIG_P25
    if (vfo.mode != OPMODE_P25 || (vfo.p25.flags & CHLIST_P25_CH_SITE) == 0)
#endif
        vfo.rx_only = 0; /* As at state_init() */

    // Never store a brightness of 0, as in state_terminate()
    if (settings.brightness == 0)
        settings.brightness = 5;

    uint32_t crc = ((uint32_t)crc_ccitt(&settings, sizeof(settings)) << 16)
                 | crc_ccitt(&vfo, sizeof(vfo));
    if (!crcKnown) {
        savedCrc = pendingCrc = crc;
        crcKnown = true;
        return;
    }
    if (crc == savedCrc) {
        quickSaveReq = false;
        return;
    }
    if (crc != pendingCrc) {
        pendingCrc = crc;
        pendingSince = now;
        return;
    }
    long long delay = quick ? SAVE_QUICK_MS : SAVE_DELAY_MS;
    if ((now - pendingSince) < delay)
        return;

    if (nvm_writeSettingsAndVfo(&settings, &vfo) == 0) {
        savedCrc = crc;
        quickSaveReq = false;
        state_nvmSaves++;
    } else {
        /* Do not hammer the flash: try again later */
        quickSaveReq = false;
        pendingSince = now + SAVE_RETRY_MS - SAVE_DELAY_MS;
    }
}
#endif

void state_task()
{
    // Update radio state once every 100ms
    if ((getTick() - lastUpdate) < 100)
        return;

    lastUpdate = getTick();

#ifdef CONFIG_CHEDITS
    chedits_task();
#endif

    pthread_mutex_lock(&state_mutex);

    /*
     * Low-pass filtering in Q24.8 fixed point (alpha = 2/100, zero integer
     * truncation bias).
     *
     * NOTE: GD77 and DM-1801 already have an hardware low-pass filter on the
     * vbat pin. Adding also the digital one seems to cause more troubles than
     * benefits.
     */
    uint16_t vbat = platform_getVbat();
#if defined(PLATFORM_GD77) || defined(PLATFORM_DM1801)
    state.v_bat = vbat;
#else
    uint32_t sample_q8 = (uint32_t)vbat << 8;
    vbat_q8 = (vbat_q8 * 98u + sample_q8 * 2u + 50u) / 100u;
    state.v_bat = (uint16_t)((vbat_q8 + 128u) >> 8);
#endif

    /*
     * Update volume level, as a 50% average between previous value and a new
     * read of the knob position. This gives a good reactivity while preventing
     * the volume level to jitter when the knob is not being moved.
     */
    uint16_t vol = platform_getVolumeLevel() + state.volume;
    state.volume = vol / 2;

    state.charging = platform_isCharging();
    uint8_t rawCharge = battery_getCharge(state.v_bat);
    if (state.charging || rawCharge < state.charge
        || rawCharge >= (uint8_t)(state.charge + 5u)) {
        state.charge = rawCharge;
    }
    state.rssi = rtx_getRssi();

#ifdef CONFIG_RTC
    state.time = platform_getCurrentTime();
#endif

    pthread_mutex_unlock(&state_mutex);

    ui_pushEvent(EVENT_STATUS, 0);

#ifdef CONFIG_NVM_SAVE_ON_CHANGE
    saveOnChange();
#endif
}

void state_resetSettingsAndVfo()
{
    state.settings = default_settings;
    state.channel = cps_getDefaultChannel();
}
