/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef UTILS_H
#define UTILS_H

#include "core/datatypes.h"
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Get the number of elements of an array.
 *
 * @param x: array.
 * @return number of elements.
 */
#ifndef ARRAY_SIZE
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#endif

/**
 * Perform division of two integer numbers, with rounding up of the result.
 *
 * @param n: dividend
 * @param d: divisor
 * @return ceil(n/d)
 */
#define DIV_ROUND_UP(n, d) (((n) + (d) - 1) / (d))

/**
 * This function allows to obtain the value of a given calibration parameter for
 * frequencies outside the calibration points. It works by searching the two
 * calibration points containing the target frequency and then by linearly
 * interpolating the calibration parameter among these two points.
 *
 * @param freq: target frequency for which a calibration value has to be
 * computed.
 * @param calPoints: pointer to the vector containing the frequencies of the
 * calibration points.
 * @param param: pointer to the vector containing the values for the calibration
 * parameter, it must have the same length of the one containing the frequencies
 * of calibration points.
 * @param elems: number of elements of both the vectors for calibration parameter
 * and frequencies.
 * @return value for the calibration parameter at the given frequency point.
 */
uint8_t interpCalParameter(const freq_t freq, const freq_t *calPoints,
                           const uint8_t *param, const uint8_t elems);

/**
 * Convert a 4 byte BCD number to a 32-bit unsigned integer one.
 *
 * @param bcd: BCD number
 * @return unsigned integer representation of the BCD input.
 */
uint32_t bcdToBin(uint32_t bcd);

/**
 * Given a string containing a number expressed in decimal notation, remove all
 * the unnecessary trailing zeroes. I.e. the string "123.4560000" will be trimmed
 * down to "123.456". This function requires that the input string has at least
 * one decimal point and proceeds stripping the zeroes from the end to the beginning.
 *
 * @param str: string to be processed.
 */
void stripTrailingZeroes(char *str);

/**
 * Get the S-level corresponding to a given RSSI value in dBm.
 *
 * @param rssi: RSSI in dBm
 * @return S level, from S0 to S11
 */
uint8_t rssiToSlevel(const rssi_t rssi);

/**
 * The 23-bit DCS codeword of a code: the code's 9 bits, a fixed 100, and
 * the Golay(23,12) parity, first sent in bit 0.
 *
 * @param code: DCS code, its octal digits as in dcs_code[] (e.g. 023).
 * @param inverted: the inverted (I) code, every bit flipped.
 * @return the codeword.
 */
uint32_t dcsCodeWord(uint16_t code, bool inverted);

/**
 * Find the DCS code of a received 23-bit codeword, which may start at any
 * bit (DCS repeats it endlessly) and may be inverted.
 *
 * @param cw: codeword as received.
 * @param inverted: set to true if the code is the inverted (I) one.
 * @return the code (octal digits, as in dcs_code[]), or -1 if none.
 */
int dcsDecode(uint32_t cw, bool *inverted);

/**
 * Retrieve the CTCSS tone index given its frequency in tenths of Hz.
 *
 * @param freq: CTCSS frequency
 * @return tone index or 255 if the tone has not been found
 */
uint8_t ctcssFreqToIndex(const uint16_t freq);

/**
 * Convert coordinates from decimal value to Q1.23 representation.
 * The input value should be in decimal degrees multiplied by 1000000
 *
 * @param coord: coordinate in decimal degrees
 * @param unit: value, in degrees, corresponding to 1.0
 * @return coordinate in Q1.23 format
 */
static inline int32_t coordToFixedPoint(const int32_t coord, const uint8_t unit)
{
    int64_t tmp = (int64_t)coord;
    tmp *= ((1 << 23) - 1);
    tmp /= (unit * 1000000);

    return tmp;
}

/**
 * Convert coordinates from Q1.23 representation to decimal value.
 *
 * @param value: coordinate in Q1.23 format
 * @param unit: value, in degrees, corresponding to 1.0
 * @return coordinate in decimal degrees
 */
static inline int32_t fixedPointToCoord(const int32_t value, const uint8_t unit)
{
    int64_t tmp = (int64_t)value;
    tmp *= (unit * 1000000);
    tmp /= ((1 << 23) - 1);

    return tmp;
}

/**
 * Convert squelch level (0..15) to dBm threshold.
 * On C62, level 0 is open (-127 dBm) and levels 1..15 span -106..-64 dBm
 * in 3 dB steps so default level 4 (-97 dBm) sits cleanly above the -101..-104
 * dBm noise floor.
 */
static inline rssi_t sql_levelToDbm(uint8_t level)
{
    if (level == 0u)
        return -127;
    if (level > 15u)
        level = 15u;
#ifdef TARGET_C62
    return (rssi_t)(-106 + ((int)(level - 1u) * 3));
#else
    return (rssi_t)(-127 + ((int)level * 66) / 15);
#endif
}

/**
 * Convert squelch level (0..15) to dBm threshold for AM Aviation mode.
 * With -6 dB RF gain and 8.33 kHz AM filter on BK4819, RSSI sits ~18-24 dB
 * lower than FM: level 0 is always open (-160 dBm) and levels 1..15 span
 * -132..-90 dBm in 3 dB steps.
 */
static inline rssi_t sql_amLevelToDbm(uint8_t level)
{
    if (level == 0u)
        return -160;
    if (level > 15u)
        level = 15u;
    return (rssi_t)(-132 + ((int)(level - 1u) * 3));
}

/**
 * Check whether a user callsign is configured (non-empty and not "N0CALL").
 */
static inline bool callsign_isSet(const char *cs)
{
    if (cs == NULL)
        return false;
    while (*cs == ' ')
        cs++;
    if (*cs == '\0')
        return false;
    /* Reject default placeholder "N0CALL" (case-insensitive, ignoring trailing spaces) */
    const char *def = "N0CALL";
    size_t i = 0;
    for (; def[i] != '\0'; i++)
    {
        char c = cs[i];
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 'a' + 'A');
        if (c != def[i])
            return true;
    }
    while (cs[i] == ' ')
        i++;
    return cs[i] != '\0';
}

#ifdef __cplusplus
}
#endif

#endif /* CALIB_UTILS_H */
