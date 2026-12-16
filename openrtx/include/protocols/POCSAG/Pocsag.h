/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef POCSAG_H
#define POCSAG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define POCSAG_SAMPLE_RATE    48000U
#define POCSAG_MSG_MAX_LEN    160U
#define POCSAG_HISTORY_LEN    32U

enum pocsagBaud
{
    POCSAG_BAUD_AUTO = 0,
    POCSAG_BAUD_512  = 1,
    POCSAG_BAUD_1200 = 2,
    POCSAG_BAUD_2400 = 3
};

typedef struct
{
    uint32_t ric;                           /**< 21-bit pager address (RIC)   */
    uint8_t  func;                          /**< Function bits 0..3 (A..D)    */
    uint16_t baud;                          /**< Detected baud rate (512/1200/2400) */
    uint8_t  isAlpha;                       /**< 1 = alphanumeric, 0 = numeric */
    long long timestamp;                    /**< getTick() when finalized     */
    char     text[POCSAG_MSG_MAX_LEN + 1];  /**< NUL-terminated message text  */
}
pocsagMsg_t;

typedef struct
{
    uint8_t  baudMode;      /**< enum pocsagBaud (Auto / 512 / 1200 / 2400) */
    uint8_t  polMode;       /**< 0=Auto, 1=Norm, 2=Inv                      */
    uint8_t  fmtMode;       /**< 0=Auto, 1=Alpha, 2=Num                     */
    bool     clearOnly;     /**< True = only clear readable messages        */
    bool     synced;        /**< True when locked on a POCSAG batch         */
    bool     inverted;      /**< True when inverted FSK polarity locked     */
    uint16_t activeBaud;    /**< Current locked baudrate (0 if searching)   */
    uint32_t filterRic;     /**< 0 = show all, else filter/highlight RIC    */
    uint32_t rxCount;       /**< Total decoded messages since init          */
    uint32_t syncCount;     /**< Total sync words matched                   */
    uint32_t bchFixed;      /**< Total codewords corrected by BCH           */
    uint32_t seq;           /**< Incremented whenever history changes       */
}
pocsagStatus_t;

/**
 * Initialise or reset the POCSAG decoder and message history.
 */
void pocsag_init(void);

/**
 * Reset demodulator/sync state only (preserves message history across mode/channel switches).
 */
void pocsag_resetDecoder(void);

/**
 * Return/set current UI message view index (0 = newest).
 */
size_t pocsag_getViewIndex(void);
void pocsag_setViewIndex(size_t index);
void pocsag_nextViewIndex(void);

/**
 * Process a block of 48 kHz baseband audio samples from the radio.
 */
void pocsag_processSamples(const int16_t *samples, size_t count);

/**
 * Set desired baud mode (Auto, 512, 1200, 2400).
 */
void pocsag_setBaudMode(uint8_t mode);

/**
 * Cycle baud mode (Auto -> 512 -> 1200 -> 2400 -> Auto).
 */
uint8_t pocsag_cycleBaudMode(void);

/**
 * Set RIC filter (0 = all).
 */
void pocsag_setFilterRic(uint32_t ric);
void pocsag_setClearOnly(bool clearOnly);
void pocsag_setPolMode(uint8_t polMode);
void pocsag_setFmtMode(uint8_t fmtMode);

/**
 * Clear stored message history.
 */
void pocsag_clearHistory(void);

/**
 * Read current decoder status.
 */
void pocsag_getStatus(pocsagStatus_t *out);

/**
 * Return number of messages currently in history (0..POCSAG_HISTORY_LEN).
 */
size_t pocsag_getCount(void);

/**
 * Copy message at index (0 = newest, count-1 = oldest).
 * Returns true if valid.
 */
bool pocsag_getMessage(size_t index, pocsagMsg_t *out);

#ifdef __cplusplus
}
#endif

#endif /* POCSAG_H */
