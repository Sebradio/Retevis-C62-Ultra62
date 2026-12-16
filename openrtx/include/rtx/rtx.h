/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RTX_H
#define RTX_H

#include "core/datatypes.h"
#include <stdint.h>
#include "core/cps.h"
#include <pthread.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    uint8_t opMode;         /**< Operating mode (FM, DMR, ...) */

    uint8_t bandwidth : 2,  /**< Channel bandwidth             */
            txDisable : 1,  /**< Disable TX operation          */
            scan      : 1,  /**< Scan enabled                  */
            opStatus  : 2,  /**< Operating status (OFF, ...)   */
            _padding  : 2;  /**< Padding to 8 bits             */

    freq_t rxFrequency;     /**< RX frequency, in Hz           */
    freq_t txFrequency;     /**< TX frequency, in Hz           */

    uint32_t txPower;       /**< TX power, in mW               */
    uint8_t  sqlLevel;      /**< Squelch opening level         */

    uint16_t rxToneEn : 1,  /**< RX CTC/DCS tone enable        */
             rxTone   : 15; /**< RX CTC/DCS tone               */

    uint16_t txToneEn : 1,  /**< TX CTC/DCS tone enable        */
             txTone   : 15; /**< TX CTC/DCS tone               */

    bool     toneEn;

    uint8_t  can      : 4,  /**< M17 Channel Access Number     */
             canRxEn  : 1,  /**< M17 Check CAN on RX           */
             monitor  : 1,  /**< Force squelch open (Monitor)  */
             m17Enc   : 1,  /**< M17 RX stream is encrypted    */
             _unused  : 1;
    uint8_t  m17BitErr;     /**< M17 RX Viterbi bit errors     */

    char     source_address[10];       /**< M17 call source address    */
    char     destination_address[10];  /**< M17 call routing address   */
    bool     invertRxPhase;            /**< M17 RX phase inversion     */
    bool     lsfOk;                    /**  M17 LSF is valid           */
    char     M17_dst[10];              /**  M17 LSF destination        */
    char     M17_src[10];              /**  M17 LSF source             */
    char     M17_link[10];             /**  M17 LSF traffic originator */
    char     M17_refl[10];             /**  M17 LSF reflector module   */
    char     M17_meta_text[53];        /**< M17 Meta Text              */
}
rtxStatus_t;

/**
 * \enum bandwidth Enumeration type defining the current rtx bandwidth.
 */
enum bandwidth
{
    BW_12_5 = 0,    /**< 12.5kHz bandwidth (NFM)  */
    BW_25   = 1,    /**< 25kHz bandwidth (FM)     */
    BW_6_25 = 2     /**< 6.25kHz bandwidth (NFM+) */
};

/**
 * \enum opmode Enumeration type defining the current rtx operating mode.
 */
enum opmode
{
    OPMODE_NONE = 0,        /**< No opMode selected */
    OPMODE_FM   = 1,        /**< Analog FM          */
    OPMODE_DMR  = 2,        /**< DMR                */
    OPMODE_M17  = 3,        /**< M17                */
    OPMODE_TETRA = 4,       /**< TETRA (receive)    */
    OPMODE_NXDN = 5,        /**< NXDN48 (receive)   */
    OPMODE_APRS = 6,        /**< APRS (core/aprs.h): never a channel's mode */
    OPMODE_P25  = 7,        /**< P25 Phase 1 (receive/transmit) */
    OPMODE_YSF  = 8,        /**< Yaesu System Fusion (receive/transmit) */
    OPMODE_DSTAR = 9,       /**< D-STAR DV (receive/transmit) */
    OPMODE_POCSAG = 10,     /**< POCSAG pager (receive) */
    OPMODE_AM = 11,         /**< Analog AM Aviation (receive) */
    OPMODE_AUTO = 12,       /**< Auto-detect mode + lock */
    OPMODE_TETRAPOL = 13    /**< TETRAPOL GMSK + RP-CELP (receive) */
};

/**
 * \enum opstatus Enumeration type defining the current rtx operating status.
 */
enum opstatus
{
    OFF = 0,        /**< OFF          */
    RX  = 1,        /**< Receiving    */
    TX  = 2         /**< Transmitting */
};


/**
 * Initialise rtx stage.
 * @param m: pointer to the mutex protecting the shared configuration data
 * structure.
 */
void rtx_init(pthread_mutex_t *m);

/**
 * Shut down rtx stage
 */
void rtx_terminate();

/**
 * Post a new RTX configuration on the internal message queue. Data structure
 * \b must be protected by the same mutex whose pointer has been passed as a
 * parameter to rtx_init(). This driver only copies its content into the internal
 * data structure, eventual garbage collection has to be performed by caller.
 * @param cfg: pointer to a structure containing the new RTX configuration.
 */
void rtx_configure(const rtxStatus_t *cfg);

/**
 * Obtain a copy of the RTX driver's internal status data structure.
 * @return copy of the RTX driver's internal status data structure.
 */
rtxStatus_t rtx_getCurrentStatus();

/**
 * High-level code is in charge of calling this function periodically, since it
 * contains all the RTX management functionalities.
 */
void rtx_task();

/**
 * Get current RSSI in dBm.
 * @return RSSI value in dBm.
 */
rssi_t rtx_getRssi();

/**
 * Get current status of the RX squelch. This function is thread-safe and can
 * be called also from threads other than the one running the RTX task.
 * @return true if RX squelch is open.
 */
bool rtx_rxSquelchOpen();

/**
 * Reasons a TX attempt was refused or cut off by the RTX thread.
 */
enum txRefuseReason
{
    TX_REFUSE_NONE = 0,
    TX_REFUSE_REPEATER,
    TX_REFUSE_NO_ID,
    TX_REFUSE_NO_CALL,
    TX_REFUSE_BUSY,
    TX_REFUSE_TOT,
    TX_REFUSE_TRUNKED,
    TX_REFUSE_RX_ONLY,
    TX_REFUSE_BAND,
    TX_REFUSE_LOW_BAT,
    TX_REFUSE_CODEC
};

/** Record a TX refusal reason for the UI to display (thread-safe). */
void rtx_setTxRefuse(uint8_t reason);

/** Read and clear the pending TX refusal reason (UI thread). */
uint8_t rtx_takeTxRefuse(void);

/** Convert settings.txTimeout (0=180s, 1=60s, 2=120s, 3=Off) to ms (0=off). */
static inline uint32_t rtx_totMs(uint8_t totSetting)
{
    static const uint32_t tbl[4] = { 180000u, 60000u, 120000u, 0u };
    return tbl[totSetting & 3u];
}

#ifdef __cplusplus
}
#endif

#endif /* RTX_H */
