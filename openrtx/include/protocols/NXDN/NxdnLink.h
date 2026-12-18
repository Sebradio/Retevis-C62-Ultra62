/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_NXDN_LINK_H
#define OPENRTX_NXDN_LINK_H

#include <stdbool.h>
#include <stdint.h>
#include "protocols/NXDN/NxdnCoding.h"
#include "protocols/NXDN/NxdnDemod.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * NXDN conventional receiver, on top of the demodulator: each frame's LICH
 * and SACCH (the RAN), the voice call header and end (VCALL and TX_REL in
 * FACCH1), the call named in the SACCH superframe when joined late, and
 * the voice frames.
 *
 * On a trunked system's control channel, the CAC messages (call
 * assignments, site information) go up as they are, for NxdnTrunk.h.
 *
 * Receive only. What it gives is who calls whom, on which RAN, and the
 * voice frames, AMBE+2 laid out as DMR's, which DmrSpeech plays when built
 * with it (CONFIG_DMR_VOICE). Encrypted calls (DES, AES, or the scrambler)
 * are named, not played.
 */

/** Cipher types of a VCALL */
#define NXDN_CIPHER_NONE 0
#define NXDN_CIPHER_SCRAMBLER 1
#define NXDN_CIPHER_DES 2
#define NXDN_CIPHER_AES 3

/** Frames without voice before a call is taken as ended (no TX_REL) */
#define NXDN_LINK_CALL_TIMEOUT 4
/** Frames in a row that decode nothing before a lock is dropped */
#define NXDN_LINK_BAD_FRAMES 3

struct nxdnCall {
    bool ids;       /**< src, dst, group, cipher are known */
    bool group;     /**< Group call (else to a unit) */
    uint16_t src;   /**< The talking unit */
    uint16_t dst;   /**< The group or unit called */
    bool ranKnown;
    uint8_t ran;    /**< Radio access number, 0 to 63 */
    uint8_t cipher; /**< NXDN_CIPHER_x */
    uint8_t keyId;
    bool emergency;
    bool lateEntry; /**< Named from the SACCH superframe, no header */
};

enum nxdnEventType {
    NXDN_EV_LOCK,    /**< Lock gained or lost */
    NXDN_EV_CALL,    /**< A call started, was named, or ended */
    NXDN_EV_VOICE,   /**< Voice frames */
    NXDN_EV_CONTROL, /**< A control channel message (CAC) */
};

enum nxdnCallWhat {
    NXDN_CALL_START,
    NXDN_CALL_UPDATE,
    NXDN_CALL_END,
};

struct nxdnEvent {
    enum nxdnEventType type;
    union {
        struct {
            bool locked;
        } lock;
        struct {
            enum nxdnCallWhat what;
            struct nxdnCall call;
        } call;
        struct {
            const uint8_t *bits; /**< Voice frames of 72 bits, one after the
                                      other, one bit per byte */
            const uint8_t *soft; /**< Each bit's reliability */
            uint8_t frames;      /**< 2 or 4 */
            bool encrypted;      /**< The call's cipher is known and set */
        } voice;
        struct {
            const uint8_t *msg; /**< The message, packed, its type in the
                                     first byte (19 bytes) */
            uint8_t ran;
        } control;
    } u;
};

typedef void (*nxdnLinkEventFn)(void *user, const struct nxdnEvent *ev);

struct nxdnLink {
    struct nxdnDemod demod;
    uint8_t bits[NXDN_FRAME_BITS]; /**< The frame, descrambled */
    bool locked;
    bool active;                   /**< A call is on */
    struct nxdnCall call;
    uint32_t lastVoice;            /**< Frame index of the call's last voice */
    uint8_t sacch[9];              /**< SACCH superframe message so far */
    uint8_t sacchMask;             /**< Its quarters received */
    uint8_t badFrames;             /**< In a row, nothing decoded */
    bool ranKnown;
    uint8_t ran;                   /**< Of the last SACCH or CAC decoded */
    uint8_t cac[NXDN_CAC_BYTES];   /**< The last CAC */
    bool control; /**< The last frame was a control channel's */
    /* Statistics */
    uint32_t goodFrames;
    uint32_t badFramesTotal;
    float error; /**< Symbol error of the frames, smoothed */
    nxdnLinkEventFn onEvent;
    void *user;
};

/**
 * Initialise.
 *
 * @param l: receiver.
 * @param onEvent: called for each event, from nxdnLink_process().
 * @param user: passed to onEvent.
 */
void nxdnLink_init(struct nxdnLink *l, nxdnLinkEventFn onEvent, void *user);

/**
 * Forget the signal (retune, gap in the samples): a call in progress ends.
 */
void nxdnLink_reset(struct nxdnLink *l);

/**
 * Select NXDN96 (9600 bps, 12.5 kHz) or NXDN48 (4800 bps, 6.25 kHz).
 * Preserved across nxdnLink_reset().
 */
void nxdnLink_setRate96(struct nxdnLink *l, bool rate96);

/**
 * Process discriminator samples.
 *
 * @param l: receiver.
 * @param samples: 48 kHz samples.
 * @param n: number of samples.
 */
void nxdnLink_process(struct nxdnLink *l, const int16_t *samples, unsigned n);

/**
 * Handle one frame: for tests, and called by the demodulator.
 */
void nxdnLink_frame(void *link, const struct nxdnFrame *f);

/**
 * Read a VCALL message (layer 3, as FACCH1 or the SACCH superframe carry
 * it) into a call's names.
 *
 * @return false if it is not a VCALL.
 */
bool nxdnLink_parseVcall(const uint8_t *msg, struct nxdnCall *c);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_NXDN_LINK_H */
