/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "protocols/NXDN/NxdnCoding.h"
#include "protocols/NXDN/NxdnLink.h"

static void emit(struct nxdnLink *l, const struct nxdnEvent *ev)
{
    if (l->onEvent != NULL)
        l->onEvent(l->user, ev);
}

static void emitCall(struct nxdnLink *l, enum nxdnCallWhat what)
{
    struct nxdnEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = NXDN_EV_CALL;
    ev.u.call.what = what;
    ev.u.call.call = l->call;
    emit(l, &ev);
}

static void emitLock(struct nxdnLink *l, bool locked)
{
    struct nxdnEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = NXDN_EV_LOCK;
    ev.u.lock.locked = locked;
    emit(l, &ev);
}

static void endCall(struct nxdnLink *l)
{
    if (!l->active)
        return;
    l->active = false;
    emitCall(l, NXDN_CALL_END);
    memset(&l->call, 0, sizeof(l->call));
    l->sacchMask = 0;
}

bool nxdnLink_parseVcall(const uint8_t *msg, struct nxdnCall *c)
{
    uint8_t type = msg[0] & 0x3F;
    if (type != NXDN_MSG_VCALL)
        return false;

    /*
     * Octet 1: CC option (emergency in its top bit); 2: call type (3 bits)
     * and voice call option; 3 and 4: source unit; 5 and 6: destination;
     * 7: cipher type (2 bits) and key ID (6 bits)
     */
    c->emergency = (msg[1] & 0x80) != 0;
    c->group = (msg[2] & 0x80) == 0;
    c->src = (uint16_t)((msg[3] << 8) | msg[4]);
    c->dst = (uint16_t)((msg[5] << 8) | msg[6]);
    c->cipher = (uint8_t)(msg[7] >> 6);
    c->keyId = msg[7] & 0x3F;
    c->ids = true;
    return true;
}

/** Names from a VCALL: a new call, or the one on named or renamed */
static void vcall(struct nxdnLink *l, const uint8_t *msg, bool late)
{
    struct nxdnCall c = l->call;
    if (!nxdnLink_parseVcall(msg, &c))
        return;
    c.ranKnown = l->ranKnown;
    c.ran = l->ran;

    if (l->active && l->call.ids
        && (c.src != l->call.src || c.dst != l->call.dst
            || c.group != l->call.group)) {
        /* Another call straight after: the last one ended */
        endCall(l);
    }
    if (!l->active) {
        c.lateEntry = late;
        l->call = c;
        l->active = true;
        l->lastVoice = l->demod.frames;
        emitCall(l, NXDN_CALL_START);
        return;
    }
    bool changed = !l->call.ids || c.cipher != l->call.cipher
                || c.emergency != l->call.emergency;
    c.lateEntry = l->call.ids ? l->call.lateEntry : late;
    l->call = c;
    if (changed)
        emitCall(l, NXDN_CALL_UPDATE);
}

/** A layer 3 message from a FACCH1 */
static void message(struct nxdnLink *l, const uint8_t *msg)
{
    switch (msg[0] & 0x3F) {
        case NXDN_MSG_VCALL:
            vcall(l, msg, false);
            break;
        case NXDN_MSG_TX_REL:
        case NXDN_MSG_TX_REL_EX:
        case NXDN_MSG_DISC:
            endCall(l);
            break;
        default:
            break;
    }
}

/** A quarter of the SACCH superframe's message */
static void sacchQuarter(struct nxdnLink *l, const uint8_t sacch[4])
{
    unsigned part;
    switch (sacch[0] >> 6) {
        case NXDN_SR_1_4:
            part = 0;
            l->sacchMask = 0;
            memset(l->sacch, 0, sizeof(l->sacch));
            break;
        case NXDN_SR_2_4:
            part = 1;
            break;
        case NXDN_SR_3_4:
            part = 2;
            break;
        default:
            part = 3;
            break;
    }
    /* Its 18 bits after the 8 of structure and RAN */
    for (unsigned i = 0; i < 18; i++) {
        unsigned b = (sacch[(8 + i) / 8] >> (7 - (8 + i) % 8)) & 1;
        unsigned o = 18 * part + i;
        if (b)
            l->sacch[o / 8] |= (uint8_t)(0x80 >> (o % 8));
        else
            l->sacch[o / 8] &= (uint8_t) ~(0x80 >> (o % 8));
    }
    l->sacchMask |= (uint8_t)(1 << part);
    if (l->sacchMask == 0x0F) {
        vcall(l, l->sacch, true);
        l->sacchMask = 0;
    }
}

static void voice(struct nxdnLink *l, const uint8_t *soft, unsigned at,
                  unsigned frames, bool checked)
{
    /*
     * A call starts only on a frame whose SACCH or FACCH1 passed its CRC:
     * the LICH has one parity bit, and noise passes it every other frame
     */
    if (!l->active && !checked)
        return;
    if (!l->active) {
        /* Voice before any name: a call, named later from the SACCH */
        memset(&l->call, 0, sizeof(l->call));
        l->call.ranKnown = l->ranKnown;
        l->call.ran = l->ran;
        l->call.lateEntry = true;
        l->active = true;
        emitCall(l, NXDN_CALL_START);
    }
    l->lastVoice = l->demod.frames;

    struct nxdnEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = NXDN_EV_VOICE;
    ev.u.voice.bits = &l->bits[at];
    ev.u.voice.soft = &soft[at];
    ev.u.voice.frames = (uint8_t)frames;
    ev.u.voice.encrypted = l->call.ids && l->call.cipher != NXDN_CIPHER_NONE;
    emit(l, &ev);
}

void nxdnLink_frame(void *link, const struct nxdnFrame *f)
{
    struct nxdnLink *l = (struct nxdnLink *)link;

    memcpy(l->bits, f->bits, sizeof(l->bits));
    nxdn_scramble(l->bits);
    const uint8_t *soft = f->soft;

    l->error = (l->goodFrames + l->badFramesTotal == 0) ?
                   f->error :
                   0.8f * l->error + 0.2f * f->error;

    uint8_t lich = nxdn_lich(l->bits);
    uint8_t sacch[4];
    bool lichOk = nxdn_lichValid(lich);
    unsigned rfct = lich >> 6, fct = (lich >> 4) & 3, option = (lich >> 2) & 3;
    /* A trunked control channel, outbound, has a CAC where the SACCH is */
    l->control = lichOk && rfct == NXDN_RFCT_RCCH && fct == 0
              && (lich & NXDN_LICH_OUTBOUND) != 0;
    bool sacchOk = !l->control && nxdn_sacch(l->bits, soft, sacch);

    if (sacchOk) {
        l->ran = sacch[0] & 0x3F;
        l->ranKnown = true;
    }

    bool decoded = sacchOk;
    if (l->control && nxdn_cac(l->bits, soft, l->cac)) {
        decoded = true;
        l->ran = l->cac[0] & 0x3F;
        l->ranKnown = true;
        struct nxdnEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = NXDN_EV_CONTROL;
        ev.u.control.msg = &l->cac[1];
        ev.u.control.ran = l->ran;
        emit(l, &ev);
    }
    bool traffic = lichOk
                && (rfct == NXDN_RFCT_RDCH || rfct == NXDN_RFCT_RTCH
                    || rfct == NXDN_RFCT_RTCH_C);
    if (traffic && fct == NXDN_FCT_SACCH_NS) {
        /* Header or end: two FACCH1, the same message twice */
        uint8_t msg[10];
        if (nxdn_facch1(l->bits, soft, NXDN_PAYLOAD_AT, msg)
            || nxdn_facch1(l->bits, soft, NXDN_PAYLOAD_AT + NXDN_FACCH1_BITS,
                           msg)) {
            decoded = true;
            message(l, msg);
        }
    } else if (traffic && fct == NXDN_FCT_SACCH_SS) {
        /* Voice frames keep a lock (their speech has no check of its own),
         * but do not make one */
        decoded = l->locked || sacchOk;
        uint8_t msg[10];
        bool f1;
        switch (option) {
            case NXDN_STEAL_NONE:
                voice(l, soft, NXDN_PAYLOAD_AT, 4, sacchOk);
                break;
            case NXDN_STEAL_FACCH1_1:
                f1 = nxdn_facch1(l->bits, soft, NXDN_PAYLOAD_AT, msg);
                if (f1)
                    message(l, msg);
                voice(l, soft, NXDN_PAYLOAD_AT + NXDN_FACCH1_BITS, 2,
                      sacchOk || f1);
                break;
            case NXDN_STEAL_FACCH1_2:
                f1 = nxdn_facch1(l->bits, soft,
                                 NXDN_PAYLOAD_AT + NXDN_FACCH1_BITS, msg);
                voice(l, soft, NXDN_PAYLOAD_AT, 2, sacchOk || f1);
                if (f1)
                    message(l, msg);
                break;
            case NXDN_STEAL_FACCH:
                /* Both halves stolen by FACCH1 (common in NXDN96 / repeaters) */
                if (nxdn_facch1(l->bits, soft, NXDN_PAYLOAD_AT, msg)) {
                    decoded = true;
                    message(l, msg);
                }
                if (nxdn_facch1(l->bits, soft,
                                NXDN_PAYLOAD_AT + NXDN_FACCH1_BITS, msg)) {
                    decoded = true;
                    message(l, msg);
                }
                break;
            default:
                break;
        }
        if (sacchOk && l->active)
            sacchQuarter(l, sacch);
    }

    /* A lock needs a CRC; once locked, a valid LICH keeps it */
    unsigned maxBad = l->demod.rate96 ? (NXDN_LINK_BAD_FRAMES * 2u)
                                      : NXDN_LINK_BAD_FRAMES;
    if (decoded || (lichOk && l->locked)) {
        l->goodFrames++;
        l->badFrames = 0;
        if (!l->locked) {
            l->locked = true;
            emitLock(l, true);
        }
    } else {
        l->badFramesTotal++;
        if (++l->badFrames >= maxBad) {
            /* Not NXDN, or gone: look for an FSW again */
            endCall(l);
            nxdnDemod_reset(&l->demod);
            l->badFrames = 0;
            if (l->locked) {
                l->locked = false;
                emitLock(l, false);
            }
            return;
        }
    }

    unsigned callTimeout = l->demod.rate96 ? (NXDN_LINK_CALL_TIMEOUT * 3u)
                                           : NXDN_LINK_CALL_TIMEOUT;
    if (l->active
        && (uint32_t)(l->demod.frames - l->lastVoice) > callTimeout)
        endCall(l);
}

void nxdnLink_init(struct nxdnLink *l, nxdnLinkEventFn onEvent, void *user)
{
    memset(l, 0, sizeof(*l));
    nxdnDemod_init(&l->demod, nxdnLink_frame, l);
    l->onEvent = onEvent;
    l->user = user;
}

void nxdnLink_reset(struct nxdnLink *l)
{
    endCall(l);
    if (l->locked)
        emitLock(l, false);
    nxdnLinkEventFn fn = l->onEvent;
    void *user = l->user;
    bool inverted = l->demod.inverted;
    bool rate96 = l->demod.rate96;
    nxdnLink_init(l, fn, user);
    l->demod.inverted = inverted;
    l->demod.rate96 = rate96;
}

void nxdnLink_setRate96(struct nxdnLink *l, bool rate96)
{
    nxdnDemod_setRate96(&l->demod, rate96);
}

void nxdnLink_process(struct nxdnLink *l, const int16_t *samples, unsigned n)
{
    bool wasLocked = nxdnDemod_locked(&l->demod);
    nxdnDemod_process(&l->demod, samples, n);

    /* The demodulator gave up (no FSW): the call and the lock end */
    if (wasLocked && !nxdnDemod_locked(&l->demod)) {
        endCall(l);
        if (l->locked) {
            l->locked = false;
            emitLock(l, false);
        }
    }
}
