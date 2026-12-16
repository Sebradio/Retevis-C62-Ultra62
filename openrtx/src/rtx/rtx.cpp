/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "interfaces/radio.h"
#include "interfaces/delays.h"
#include "interfaces/platform.h"
#include "core/state.h"
#include "hwconfig.h"
#include <string.h>
#include "rtx/rtx.h"
#include "rtx/OpMode_FM.hpp"
#include "rtx/OpMode_M17.hpp"
#ifdef CONFIG_TETRA
#include "rtx/OpMode_TETRA.hpp"
#endif
#ifdef CONFIG_APRS
#include "rtx/OpMode_APRS.hpp"
#endif
#ifdef CONFIG_DMR_RX
#include "rtx/OpMode_DMR.hpp"
#ifdef CONFIG_NXDN_RX
#include "rtx/OpMode_NXDN.hpp"
#endif
#endif
#ifdef CONFIG_P25
#include "rtx/OpMode_P25.hpp"
#endif
#ifdef CONFIG_YSF
#include "rtx/OpMode_YSF.hpp"
#endif
#ifdef CONFIG_DSTAR
#include "rtx/OpMode_DSTAR.hpp"
#endif
#ifdef CONFIG_POCSAG
#include "rtx/OpMode_POCSAG.hpp"
#endif
#ifdef CONFIG_TETRAPOL
#include "rtx/OpMode_TETRAPOL.hpp"
#endif

static pthread_mutex_t   *cfgMutex;     // Mutex for incoming config messages
static const rtxStatus_t *newCnf;       // Pointer for incoming config messages
static rtxStatus_t        rtxStatus;    // RTX driver status
static rssi_t             rssi;         // Current RSSI in dBm
static bool               reinitFilter; // Flag for RSSI filter re-initialisation
static uint8_t            txRefuse;     // Pending TX refusal reason (atomic)
static long long          txStartTick;  // Tick when current TX started
static bool               txTiming;     // True while timing a TX session
static bool               totTripped;   // True after TOT cut off TX until PTT release
static uint8_t            cfgTxDisable; // Configured txDisable before TOT override

static OpMode  *currMode;               // Pointer to currently active opMode handler
static OpMode     noMode;               // Empty opMode handler for opmode::NONE
static OpMode_FM  fmMode;               // FM mode handler
#ifdef CONFIG_M17
static OpMode_M17 m17Mode;              // M17 mode handler
#endif
#ifdef CONFIG_TETRA
static OpMode_TETRA tetraMode;          // TETRA mode handler
#endif
#ifdef CONFIG_DMR_RX
static OpMode_DMR dmrMode;              // DMR receive mode handler
#endif
#ifdef CONFIG_NXDN_RX
static OpMode_NXDN nxdnMode;            // NXDN receive mode handler
#endif
#ifdef CONFIG_APRS
static OpMode_APRS aprsMode;            // APRS mode handler
#endif
#ifdef CONFIG_P25
static OpMode_P25 p25Mode;              // P25 receive mode handler
#endif
#ifdef CONFIG_YSF
static OpMode_YSF ysfMode;              // YSF receive mode handler
#endif
#ifdef CONFIG_DSTAR
static OpMode_DSTAR dstarMode;          // D-STAR mode handler
#endif
#ifdef CONFIG_POCSAG
static OpMode_POCSAG pocsagMode;        // POCSAG receive mode handler
#endif
#ifdef CONFIG_TETRAPOL
static OpMode_TETRAPOL tetrapolMode;    // TETRAPOL receive mode handler
#endif


void rtx_init(pthread_mutex_t *m)
{
    // Initialise mutex for configuration access
    cfgMutex = m;
    newCnf   = NULL;

    /*
     * Default initialisation for rtx status
     */
    rtxStatus.opMode        = OPMODE_NONE;
    rtxStatus.bandwidth     = BW_25;
    rtxStatus.txDisable     = 0;
    rtxStatus.opStatus      = OFF;
    rtxStatus.rxFrequency   = 430000000;
    rtxStatus.txFrequency   = 430000000;
    rtxStatus.txPower       = 0.0f;
    rtxStatus.sqlLevel      = 1;
    rtxStatus.rxToneEn      = 0;
    rtxStatus.rxTone        = 0;
    rtxStatus.txToneEn      = 0;
    rtxStatus.txTone        = 0;
    rtxStatus.invertRxPhase = false;
    rtxStatus.lsfOk         = false;
    rtxStatus.M17_src[0]    = '\0';
    rtxStatus.M17_dst[0]    = '\0';
    rtxStatus.M17_link[0]   = '\0';
    rtxStatus.M17_refl[0]   = '\0';
    rtxStatus.M17_meta_text[0] = '\0';
    currMode = &noMode;

    /*
     * Initialise low-level platform-specific driver
     */
    radio_init(&rtxStatus);
    radio_updateConfiguration();

    /*
     * Initial value for RSSI filter
     */
    rssi         = radio_getRssi();
    reinitFilter = false;
    txRefuse     = TX_REFUSE_NONE;
    txStartTick  = 0;
    txTiming     = false;
    totTripped   = false;
    cfgTxDisable = 0;
}

void rtx_terminate()
{
    rtxStatus.opStatus = OFF;
    rtxStatus.opMode   = OPMODE_NONE;
    currMode->disable();
    radio_terminate();
}

void rtx_configure(const rtxStatus_t *cfg)
{
    /*
     * NOTE: an incoming configuration may overwrite a preceding one not yet
     * read by the radio task. This mechanism ensures that the radio driver
     * always gets the most recent configuration.
     */

    pthread_mutex_lock(cfgMutex);
    newCnf = cfg;
    pthread_mutex_unlock(cfgMutex);
}

rtxStatus_t rtx_getCurrentStatus()
{
    return rtxStatus;
}

void rtx_task()
{
    // Check if there is a pending new configuration and, in case, read it.
    bool reconfigure = false;
    if(pthread_mutex_trylock(cfgMutex) == 0)
    {
        if(newCnf != NULL)
        {
            // Copy new configuration and override opStatus flags
            uint8_t tmp = rtxStatus.opStatus;
            memcpy(&rtxStatus, newCnf, sizeof(rtxStatus_t));
            rtxStatus.opStatus = tmp;
            cfgTxDisable = rtxStatus.txDisable;
            if(totTripped)
                rtxStatus.txDisable = 1;

            reconfigure = true;
            newCnf = NULL;
        }

        pthread_mutex_unlock(cfgMutex);
    }

    if(reconfigure)
    {
        // Force TX and RX tone squelch to off for OpModes different from FM.
        if(rtxStatus.opMode != OPMODE_FM)
        {
            rtxStatus.txToneEn = 0;
            rtxStatus.rxToneEn = 0;
        }

        /*
         * Handle change of opMode:
         * - deactivate current opMode and switch operating status to "OFF";
         * - update pointer to current mode handler to the OpMode object for the
         *   selected mode;
         * - enable the new mode handler
         */
        if(currMode->getID() != rtxStatus.opMode)
        {
            currMode->disable();
            rtxStatus.opStatus = OFF;

            // Forward opMode change to radio driver after the old mode tears
            // down its hardware state (e.g. Band Scope REG_43/REG_7E restore)
            radio_setOpmode(static_cast< enum opmode >(rtxStatus.opMode));

            switch(rtxStatus.opMode)
            {
                case OPMODE_NONE: currMode = &noMode;  break;
                case OPMODE_FM:
                case OPMODE_AM:
                case OPMODE_AUTO: currMode = &fmMode;  break;
                #ifdef CONFIG_M17
                case OPMODE_M17:  currMode = &m17Mode; break;
                #endif
                #ifdef CONFIG_TETRA
                case OPMODE_TETRA: currMode = &tetraMode; break;
                #endif
                #ifdef CONFIG_DMR_RX
                case OPMODE_DMR:   currMode = &dmrMode;   break;
                #endif
                #ifdef CONFIG_NXDN_RX
                case OPMODE_NXDN:  currMode = &nxdnMode;  break;
                #endif
                #ifdef CONFIG_APRS
                case OPMODE_APRS:  currMode = &aprsMode;  break;
                #endif
                #ifdef CONFIG_P25
                case OPMODE_P25:   currMode = &p25Mode;   break;
                #endif
                #ifdef CONFIG_YSF
                case OPMODE_YSF:   currMode = &ysfMode;   break;
                #endif
                #ifdef CONFIG_DSTAR
                case OPMODE_DSTAR: currMode = &dstarMode; break;
                #endif
                #ifdef CONFIG_POCSAG
                case OPMODE_POCSAG: currMode = &pocsagMode; break;
                #endif
                #ifdef CONFIG_TETRAPOL
                case OPMODE_TETRAPOL: currMode = &tetrapolMode; break;
                #endif
                default:   currMode = &noMode;
            }

            currMode->enable();
        }

        // Tell radio driver that there was a change in its configuration.
        radio_updateConfiguration();
    }

    /*
     * RSSI update block, run only when radio is in RX mode.
     *
     * RSSI value is passed through a filter with a time constant of 60ms
     * (cut-off frequency of 15Hz) at an update rate of 33.3Hz.
     *
     * The low pass filter skips an update step if a new configuration has
     * just been applied. This is a workaround for the AT1846S returning a
     * full-scale RSSI value immediately after one of its parameters changed,
     * thus causing the squelch to open briefly.
     *
     * Also, the RSSI filter is re-initialised every time radio stage is
     * switched back from TX/OFF to RX. This provides a workaround for some
     * radios reporting a full-scale RSSI value when transmitting.
     */
    if(rtxStatus.opStatus == RX)
    {

        if(!reconfigure)
        {
            if(!reinitFilter)
            {
                /*
                 * Filter RSSI value using 15.16 fixed point math. Equivalent
                 * floating point code is: rssi = 0.74*radio_getRssi() + 0.26*rssi
                 */
                int32_t filt_rssi = radio_getRssi() * 0xBD70    // 0.74 * radio_getRssi
                                  + rssi            * 0x428F;   // 0.26 * rssi
                rssi = (filt_rssi + 32768) >> 16;               // Round to nearest
            }
            else
            {
                rssi = radio_getRssi();
                reinitFilter = false;
            }
        }
    }
    else
    {
        // Reinit required if current operating status is TX or OFF
        reinitFilter = true;
    }

    /*
     * Global TX Time-Out Timer (exempting APRS which has its own 4 s failsafe).
     * Force txDisable until PTT is released once TOT expires.
     */
    if(rtxStatus.opStatus == TX)
    {
        long long now = getTick();
        if(!txTiming)
        {
            txStartTick = now;
            txTiming    = true;
        }
        else if(!totTripped && (rtxStatus.opMode != OPMODE_APRS))
        {
            uint32_t totMs = rtx_totMs(state.settings.txTimeout);
            if((totMs > 0u) && ((now - txStartTick) >= (long long)totMs))
            {
                totTripped          = true;
                rtxStatus.txDisable = 1;
                rtx_setTxRefuse(TX_REFUSE_TOT);
            }
        }
    }
    else
    {
        if(totTripped)
        {
            if(!platform_getPttStatus())
            {
                totTripped          = false;
                txTiming            = false;
                rtxStatus.txDisable = cfgTxDisable;
            }
            else
            {
                rtxStatus.txDisable = 1;
            }
        }
        else if(!platform_getPttStatus())
        {
            txTiming = false;
        }
    }

    /*
     * Forward the periodic update step to the currently active opMode handler.
     * Call is placed after RSSI update to allow handler's code have a fresh
     * version of the RSSI level.
     */
    currMode->update(&rtxStatus, reconfigure);

    if((rtxStatus.opStatus == TX) && !txTiming)
    {
        txStartTick = getTick();
        txTiming    = true;
    }
}

void rtx_setTxRefuse(uint8_t reason)
{
    __atomic_store_n(&txRefuse, reason, __ATOMIC_RELEASE);
}

uint8_t rtx_takeTxRefuse(void)
{
    return __atomic_exchange_n(&txRefuse, TX_REFUSE_NONE, __ATOMIC_ACQ_REL);
}

rssi_t rtx_getRssi()
{
    return rssi;
}

bool rtx_rxSquelchOpen()
{
    // No mode before rtx_init(): other threads may ask during startup
    if(currMode == nullptr)
        return false;

    return currMode->rxSquelchOpen();
}
