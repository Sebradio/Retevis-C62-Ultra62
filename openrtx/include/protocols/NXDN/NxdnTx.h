/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_NXDN_TX_H
#define OPENRTX_NXDN_TX_H

#include <stdbool.h>
#include <stdint.h>
#include "protocols/NXDN/NxdnCoding.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * NXDN48 frames to transmit, as a conventional radio sends a voice call
 * (RDCH, direction inbound): a header frame twice (VCALL in both FACCH1),
 * voice frames in superframes of four (the VCALL spread over their SACCH,
 * four AMBE+2 frames each), then a TX_REL frame. Then the 4FSK modulator:
 * 2400 symbols/s, root raised cosine (roll-off 0.2), to 48 kHz.
 */

#define NXDN_TX_HEADERS 2
#define NXDN_TX_VOICE_FRAMES 4 /**< AMBE+2 frames in a voice frame */

/** The RAN sent, from its setting (RAN + 1, 0: RAN 1) */
static inline uint8_t nxdnTx_ran(uint8_t setting)
{
    return (setting != 0) ? (uint8_t)((setting - 1) & 0x3f) : 1;
}

/** The talkgroup called, from its setting (0: 1) */
static inline uint16_t nxdnTx_talkgroup(uint16_t setting)
{
    return (setting != 0) ? setting : 1;
}

/** This radio's unit ID, from its setting (0: 1) */
static inline uint16_t nxdnTx_unitId(uint16_t setting)
{
    return (setting != 0) ? setting : 1;
}

/** A call: who calls whom, on which RAN */
struct nxdnTxCall {
    bool group;   /**< Group call, else to a unit */
    bool rate96;  /**< false = NXDN48 (6.25 kHz), true = NXDN96 (12.5 kHz) */
    uint16_t src; /**< This radio */
    uint16_t dst; /**< Talkgroup or unit called */
    uint8_t ran;  /**< 0 to 63 */
};

/**
 * The header frame: the VCALL in both FACCH1.
 *
 * @param bits: 384 bits, one bit per byte, scrambled, ready to send.
 */
void nxdnTx_headerFrame(uint8_t bits[384], const struct nxdnTxCall *c);

/**
 * Voice frame part of a superframe.
 *
 * @param part: 0 to 3, the quarter of the VCALL its SACCH carries.
 * @param vch: four AMBE+2 frames of 72 bits, one bit per byte.
 */
void nxdnTx_voiceFrame(uint8_t bits[384], const struct nxdnTxCall *c,
                       unsigned part, const uint8_t *vch);

/**
 * The end of the call: TX_REL in both FACCH1.
 */
void nxdnTx_endFrame(uint8_t bits[384], const struct nxdnTxCall *c);

/**
 * An IDLE spacer frame (IDLE in both FACCH1), used between 4-EHR voice
 * bursts in NXDN96 so 80 ms of speech occupies 80 ms on air.
 */
void nxdnTx_idleFrame(uint8_t bits[384], const struct nxdnTxCall *c);

/**
 * Four AMBE+2 silence frames, 288 bits, for a voice frame.
 */
void nxdnTx_silence(uint8_t *vch);

#define NXDN_MOD_RATE 48000
#define NXDN_MOD_SPS 20
#define NXDN_MOD_TAPS 161
#define NXDN_MOD_SYMBOLS 96 /**< NXDN48: half a frame, 40 ms */
#define NXDN96_MOD_SPS 10
#define NXDN96_MOD_TAPS 81
#define NXDN96_MOD_SYMBOLS 192 /**< NXDN96: full frame, 40 ms */
#define NXDN_MOD_SAMPLES (NXDN_MOD_SYMBOLS * NXDN_MOD_SPS)

struct nxdnMod {
    float h[NXDN_MOD_TAPS];
    float gain;     /**< Sample value of a +3 symbol, sustained */
    int8_t hist[8]; /**< Last symbols of the previous period */
    bool rate96;    /**< false = 2400 sym/s (NXDN48), true = 4800 sym/s (NXDN96) */
};

/**
 * @param outer: sample value of a sustained +3 symbol (outer deviation).
 */
void nxdnMod_init(struct nxdnMod *m, float outer);

/**
 * Initialise modulator for NXDN48 (rate96=false) or NXDN96 (rate96=true).
 */
void nxdnMod_initRate(struct nxdnMod *m, float outer, bool rate96);

/**
 * One 40 ms period: 96 symbols.
 *
 * @param bits: 192 bits, one bit per byte (half a frame).
 * @param out: NXDN_MOD_SAMPLES samples.
 */
void nxdnMod_period(struct nxdnMod *m, const uint8_t *bits, int16_t *out);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_NXDN_TX_H */
