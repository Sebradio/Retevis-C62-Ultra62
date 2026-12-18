/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_NXDN_DEMOD_H
#define OPENRTX_NXDN_DEMOD_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * NXDN physical layer receiver, NXDN48 (6.25 kHz channels): 4FSK at 2400
 * symbols/s from the 48 kHz output of an FM discriminator (the radio's flat
 * RX audio), cut into 80 ms frames.
 *
 *  1. two samples averaged into one: 24 kHz, 10 samples per symbol
 *  2. root raised cosine filter (alpha 0.2), as DMR's at its own rate
 *  3. synchronisation: the frame sync word (FSW), 10 symbols at the start of
 *     every frame (-3 +1 -3 +3 -3 -3 +3 +3 -1 +3); its best fit gives the
 *     symbol timing, the DC offset and the deviation, and its sign the
 *     discriminator's polarity
 *  4. frames: 192 symbols from the FSW, one every 80 ms; a frame without
 *     its FSW found is cut where it should be, up to NXDN_DEMOD_MISSED in
 *     a row
 *
 * A frame is handed over as 384 bits, two per symbol as DMR's (the first
 * bit the sign: dibit 01 is +3, 00 +1, 10 -1, 11 -3), with each bit's
 * reliability, still scrambled (NxdnLink.h descrambles).
 */

#define NXDN_DEMOD_IN_RATE 48000
#define NXDN_DEMOD_DECIMATION 2
#define NXDN_DEMOD_SPS 10
#define NXDN_DEMOD_RRC_TAPS 81 /* +-4 symbols */
#define NXDN_DEMOD_RING 4096   /* Filtered samples kept, power of two */
#define NXDN_DEMOD_MISSED 4    /* Frames without FSW before the lock goes */

#define NXDN_FRAME_SYMBOLS 192
#define NXDN_FRAME_BITS 384
#define NXDN_FSW_SYMBOLS 10

struct nxdnFrame {
    uint8_t bits[NXDN_FRAME_BITS]; /**< One bit per byte, FSW first */
    uint8_t soft[NXDN_FRAME_BITS]; /**< Each bit's reliability, 0 to 255 */
    bool syncFound;  /**< Its FSW was found (else cut by the flywheel) */
    float syncScore; /**< FSW correlation, 0 to 1 */
    float level;     /**< Outer symbol level, in input units */
    float dc;        /**< DC offset of the discriminator, input units */
    float error;     /**< RMS distance of the symbols from the ideal, as a
                          fraction of the outer level */
    uint32_t index;  /**< Frame count since the lock */
};

typedef void (*nxdnDemodFrameFn)(void *user, const struct nxdnFrame *f);

struct nxdnDemod {
    /* Decimation and filter */
    bool rate96; /**< false = NXDN48 (2400 sym/s), true = NXDN96 (4800 sym/s) */
    float pending; /**< First sample of a pair */
    bool havePending;
    float in[2 * NXDN_DEMOD_RRC_TAPS];
    unsigned inPos;
    float ring[NXDN_DEMOD_RING];
    uint32_t n; /**< Filtered samples so far */

    /* Sync search */
    bool locked;
    bool candidate;
    uint32_t candidateEnd;
    float peakLevel; /**< Best fitted level around the expected FSW */
    float peakScore;
    float peakDc;
    uint32_t peakAt;

    /* Frame timing, once locked */
    uint32_t syncAt; /**< Centre of the last FSW symbol of the next frame */
    bool syncFound;
    bool decided;    /**< Whether this frame's FSW was found is known */
    float syncScore;
    unsigned missed;
    uint32_t frames;
    float level, dc;
    bool inverted;          /**< The FSW was found with its sign inverted */

    struct nxdnFrame frame; /**< The one being handed over (off the stack) */
    nxdnDemodFrameFn onFrame;
    void *user;
};

/**
 * Initialise.
 *
 * @param d: demodulator.
 * @param onFrame: called for each frame, from nxdnDemod_process().
 * @param user: passed to onFrame.
 */
void nxdnDemod_init(struct nxdnDemod *d, nxdnDemodFrameFn onFrame, void *user);

/**
 * Forget the signal (retune, gap in the samples).
 */
void nxdnDemod_reset(struct nxdnDemod *d);

/**
 * Select NXDN96 (4800 sym/s, 12.5 kHz) or NXDN48 (2400 sym/s, 6.25 kHz).
 * Preserved across nxdnDemod_reset().
 */
void nxdnDemod_setRate96(struct nxdnDemod *d, bool rate96);

/**
 * Process discriminator samples.
 *
 * @param d: demodulator.
 * @param samples: 48 kHz samples.
 * @param n: number of samples.
 */
void nxdnDemod_process(struct nxdnDemod *d, const int16_t *samples, unsigned n);

/**
 * @return true while locked to a signal's frames.
 */
bool nxdnDemod_locked(const struct nxdnDemod *d);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_NXDN_DEMOD_H */
