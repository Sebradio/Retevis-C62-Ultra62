/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "protocols/DMR/DmrCrypt.h"
#include "protocols/DMR/DmrFec.h"
#include "protocols/DMR/DmrLink.h"

/* Burst layout (ETSI TS 102 361-1, 9.1): bit positions */
#define INFO1 0  /* 98 bits of information */
#define SLOT_TYPE1 98
#define SYNC 108 /* 48 bits: sync, or EMB + embedded signalling */
#define EMB1 108
#define EMBEDDED 116
#define EMB2 148
#define SLOT_TYPE2 156
#define INFO2 166

/* The CACH bit giving the timeslot of the next burst (TACT bit TC) */
#define CACH_TC 4

/* Link control CRC masks (ETSI TS 102 361-1, B.3.12) */
static const uint8_t maskHeader[3] = { 0x96, 0x96, 0x96 };
static const uint8_t maskTerminator[3] = { 0x99, 0x99, 0x99 };
#define MASK_CSBK 0xa5a5
#define MASK_PI_HEADER 0x6969
/*
 * EMBs in a row with the privacy (PI) bit before a call is taken as
 * encrypted. An encrypted call sets it in every one; the EMB's QR code can
 * make a wrong word of a burst with three errors or more, and one such word
 * marked whole clear calls encrypted.
 */
#define PI_EMBS 2

/* Polarity: votes before changing it */
#define POLARITY_VOTES 3

static void emit(struct dmrLink *l, const struct dmrEvent *ev)
{
    if (l->onEvent != NULL)
        l->onEvent(l->user, ev);
}

static void callEvent(struct dmrLink *l, struct dmrLinkSlot *s,
                      enum dmrCallWhat what)
{
    struct dmrEvent ev;

    memset(&ev, 0, sizeof(ev));
    ev.type = DMR_EV_CALL;
    ev.u.call.what = what;
    ev.u.call.call = s->call;
    emit(l, &ev);
}

static void endCall(struct dmrLink *l, struct dmrLinkSlot *s)
{
    if (s->active) {
        s->active = false;
        callEvent(l, s, DMR_CALL_END);
    }
    s->voice = false;
    s->embCount = 0;
    s->piCount = 0;
    s->miKnown = false;
    s->taMask = 0;
}

/** A superframe begins (voice burst A): the next MI, past the first */
static void nextSuperframe(struct dmrLinkSlot *s)
{
    if (!s->miKnown)
        return;
    if (s->miFresh)
        s->miFresh = false;
    else
        s->mi = dmrCrypt_nextMi(s->mi);
}

static void endAll(struct dmrLink *l)
{
    endCall(l, &l->slot[0]);
    endCall(l, &l->slot[1]);
}

static void resetState(struct dmrLink *l)
{
    memset(l->slot, 0, sizeof(l->slot));
    l->phaseKnown = false;
    l->phaseMisses = 0;
    l->lastSlot = 0;
}

/*
 * A new lock after calls were held: the calls keep their talkgroup, talker
 * and voice state; only their burst indices (which restart with the lock)
 * and the timeslot phase are relearnt.
 */
static void restartIndices(struct dmrLink *l)
{
    for (int i = 0; i < 2; i++) {
        struct dmrLinkSlot *s = &l->slot[i];
        if (s->active || s->voice) {
            s->lastActive = 0;
            s->lastVoice = 0;
        } else {
            memset(s, 0, sizeof(*s));
        }
    }
    l->phaseKnown = false;
    l->phaseMisses = 0;
    l->lastSlot = 0;
}

void dmrLink_init(struct dmrLink *l, dmrLinkEventFn onEvent, void *user)
{
    memset(l, 0, sizeof(*l));
    dmrDemod_init(&l->demod, dmrLink_burst, l);
    l->onEvent = onEvent;
    l->user = user;
}

void dmrLink_reset(struct dmrLink *l)
{
    endAll(l);
    resetState(l);
    dmrDemod_reset(&l->demod);
    l->held = false;
    l->keepCalls = false;
    if (l->locked) {
        struct dmrEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = DMR_EV_LOCK;
        emit(l, &ev);
        l->locked = false;
    }
}

bool dmrLink_inverted(const struct dmrLink *l)
{
    return l->demod.inverted;
}

/** Bits as a number, first bit the MSB */
static uint32_t bitsValue(const uint8_t *bits, unsigned n)
{
    uint32_t v = 0;

    for (unsigned i = 0; i < n; i++)
        v = (v << 1) | (bits[i] & 1);
    return v;
}

/** The 20 bits of the slot type, with the sign bits flipped if asked */
static uint32_t slotTypeBits(const struct dmrBurst *b, bool flip)
{
    uint8_t bits[20];

    memcpy(bits, &b->bits[SLOT_TYPE1], 10);
    memcpy(&bits[10], &b->bits[SLOT_TYPE2], 10);
    if (flip) {
        /* The first bit of each dibit is its sign: SLOT_TYPE1 and
         * SLOT_TYPE2 start on a dibit */
        for (unsigned i = 0; i < 20; i += 2)
            bits[i] ^= 1;
    }
    return bitsValue(bits, 20);
}

/** Decode the 196 information bits of a data burst */
static bool decodeInfo(const struct dmrBurst *b, uint8_t out[12])
{
    uint8_t info[196];

    memcpy(info, &b->bits[INFO1], 98);
    memcpy(&info[98], &b->bits[INFO2], 98);
    return dmrFec_bptc19696Decode(info, out);
}

/** Fill a call from a link control (9 bytes); false if not a voice call */
static bool takeLc(struct dmrCall *c, const uint8_t lc[9])
{
    uint8_t flco = lc[0] & 0x3f;

    if (flco != DMR_FLCO_GROUP && flco != DMR_FLCO_PRIVATE)
        return false;

    c->ids = true;
    c->group = (flco == DMR_FLCO_GROUP);
    c->fid = lc[1];
    c->options = lc[2];
    c->dst = ((uint32_t)lc[3] << 16) | ((uint32_t)lc[4] << 8) | lc[5];
    c->src = ((uint32_t)lc[6] << 16) | ((uint32_t)lc[7] << 8) | lc[8];
    if (c->options & DMR_OPT_PRIVACY)
        c->encrypted = true;
    return true;
}

/** A link control names the slot's call: start it, or update it */
static void namedCall(struct dmrLink *l, struct dmrLinkSlot *s, uint8_t slot,
                      uint8_t cc, const uint8_t lc[9], bool late)
{
    struct dmrCall c;

    memset(&c, 0, sizeof(c));
    if (!takeLc(&c, lc))
        return;
    c.slot = slot;
    c.colourCode = cc;
    c.lateEntry = late;

    if (s->active) {
        struct dmrCall *o = &s->call;
        if (o->ids
            && (o->dst != c.dst || o->src != c.src || o->group != c.group)) {
            /* Another call: the terminator was missed */
            endCall(l, s);
        } else if (o->ids && o->colourCode == c.colourCode
                   && (o->encrypted || !c.encrypted)) {
            return; /* Nothing new */
        } else {
            c.encrypted = c.encrypted || o->encrypted;
            c.lateEntry = o->ids ? o->lateEntry : late;
            s->call = c;
            callEvent(l, s, DMR_CALL_UPDATE);
            return;
        }
    }

    s->call = c;
    s->active = true;
    s->lastActive = l->lastIndex;
    s->taMask = 0;
    callEvent(l, s, DMR_CALL_START);
}

/** Decode assembled Talker Alias blocks and emit DMR_EV_ALIAS when complete */
static void decodeTalkerAlias(struct dmrLink *l, struct dmrLinkSlot *s,
                              uint8_t slot)
{
    if ((s->taMask & 0x01u) == 0u || s->taLen == 0u)
        return;

    char text[DMR_ALIAS_LEN];
    size_t outLen = 0;
    uint8_t needMask = 0x01u;

    if (s->taFmt == 0u) {
        /* 7-bit packed characters starting at taRaw[0] bit 0 (global bit 7) */
        uint8_t nChars = (s->taLen > 31u) ? 31u : s->taLen;
        if (nChars > 23u)
            needMask = 0x0fu;
        else if (nChars > 15u)
            needMask = 0x07u;
        else if (nChars > 7u)
            needMask = 0x03u;
        if ((s->taMask & needMask) != needMask)
            return;

        for (uint8_t i = 0; i < nChars && outLen + 1u < sizeof(text); i++) {
            uint8_t ch = 0u;
            for (unsigned b = 0; b < 7u; b++) {
                unsigned g = 7u + (unsigned)i * 7u + b;
                uint8_t bit = (s->taRaw[g >> 3] >> (7u - (g & 7u))) & 1u;
                ch = (uint8_t)((ch << 1) | bit);
            }
            if (ch == 0u)
                break;
            if (ch >= 0x20u && ch <= 0x7eu)
                text[outLen++] = (char)ch;
        }
    } else if (s->taFmt == 1u || s->taFmt == 2u) {
        /* ISO-8859-1 (1) or UTF-8 (2): contiguous bytes in taRaw[1..27] */
        uint8_t nBytes = (s->taLen > 27u) ? 27u : s->taLen;
        if (nBytes > 20u)
            needMask = 0x0fu;
        else if (nBytes > 13u)
            needMask = 0x07u;
        else if (nBytes > 6u)
            needMask = 0x03u;
        if ((s->taMask & needMask) != needMask)
            return;

        for (uint8_t i = 0; i < nBytes && outLen + 1u < sizeof(text); i++) {
            uint8_t ch = s->taRaw[1u + i];
            if (ch == 0u)
                break;
            if (ch >= 0x20u && ch <= 0x7eu)
                text[outLen++] = (char)ch;
        }
    } else {
        /* UTF-16BE (3): contiguous big-endian 16-bit units in taRaw[1..26] */
        uint8_t nChars = (s->taLen > 13u) ? 13u : s->taLen;
        uint8_t nBytes = (uint8_t)(nChars * 2u);
        if (nBytes > 20u)
            needMask = 0x0fu;
        else if (nBytes > 13u)
            needMask = 0x07u;
        else if (nBytes > 6u)
            needMask = 0x03u;
        if ((s->taMask & needMask) != needMask)
            return;

        for (uint8_t i = 0; i < nChars && outLen + 1u < sizeof(text); i++) {
            uint16_t cp = ((uint16_t)s->taRaw[1u + 2u * i] << 8)
                        | s->taRaw[2u + 2u * i];
            if (cp == 0u)
                break;
            if (cp >= 0x20u && cp <= 0x7eu)
                text[outLen++] = (char)cp;
        }
    }

    while (outLen > 0u && text[outLen - 1u] == ' ')
        outLen--;
    text[outLen] = '\0';
    if (outLen == 0u)
        return;

    struct dmrEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = DMR_EV_ALIAS;
    ev.u.alias.slot = slot;
    memcpy(ev.u.alias.text, text, outLen + 1u);
    emit(l, &ev);
}

/** Handle a Talker Alias embedded LC block (FLCO 0x04..0x07) */
static void takeTalkerAlias(struct dmrLink *l, struct dmrLinkSlot *s,
                            uint8_t slot, uint8_t flco, const uint8_t lc[9])
{
    if (lc[1] != 0x00u)
        return;

    if (flco == DMR_FLCO_TA_HDR) {
        uint8_t fmt = (uint8_t)((lc[2] >> 6) & 0x03u);
        uint8_t len = (uint8_t)((lc[2] >> 1) & 0x1fu);
        if (fmt != s->taFmt || len != s->taLen)
            s->taMask = 0u;
        s->taFmt = fmt;
        s->taLen = len;
        memcpy(&s->taRaw[0], &lc[2], 7u);
        s->taMask |= 0x01u;
    } else {
        uint8_t blk = (uint8_t)(flco - DMR_FLCO_TA_HDR); /* 1..3 */
        memcpy(&s->taRaw[blk * 7u], &lc[2], 7u);
        s->taMask |= (uint8_t)(1u << blk);
    }

    decodeTalkerAlias(l, s, slot);
}

/** Voice heard on a slot whose call is not named yet */
static void unnamedCall(struct dmrLink *l, struct dmrLinkSlot *s, uint8_t slot,
                        uint8_t cc)
{
    if (s->active)
        return;
    memset(&s->call, 0, sizeof(s->call));
    s->call.slot = slot;
    s->call.colourCode = cc;
    s->active = true;
    callEvent(l, s, DMR_CALL_START);
}

/** Polarity evidence: a slot type decoded with or without flipping */
static void votePolarity(struct dmrLink *l, int vote)
{
    l->polarityVotes = (int8_t)(l->polarityVotes + vote);
    if (l->polarityVotes > POLARITY_VOTES)
        l->polarityVotes = POLARITY_VOTES;
    if (l->polarityVotes < -POLARITY_VOTES) {
        dmrDemod_setInverted(&l->demod, !l->demod.inverted);
        l->polarityVotes = 0;
        endAll(l);
        resetState(l);
    }
}

/**
 * The timeslot of a burst: from the CACH of a base station's downlink, kept
 * alternating when a CACH is misread; from the sync in direct mode.
 *
 * @return 0 or 1, or -1 for a single transmitter (timeslot unknown).
 */
static int slotOf(struct dmrLink *l, const struct dmrBurst *b)
{
    if (b->cachValid) {
        uint8_t tc = b->cach[CACH_TC];
        if (!l->phaseKnown) {
            l->slotPhase = (uint8_t)(tc ^ (b->index & 1));
            l->phaseKnown = true;
        }
        uint8_t expected = (uint8_t)((b->index + l->slotPhase) & 1);
        if (tc != expected) {
            if (++l->phaseMisses >= 3) {
                l->slotPhase ^= 1;
                l->phaseMisses = 0;
                expected = tc;
            }
        } else {
            l->phaseMisses = 0;
        }
        return expected;
    }

    if (b->sync == DMR_SYNC_TDMA1)
        l->lastSlot = 1;
    else if (b->sync == DMR_SYNC_TDMA2)
        l->lastSlot = 2;
    else if (b->sync == DMR_SYNC_MS)
        l->lastSlot = 0;

    return (l->lastSlot == 0) ? -1 : l->lastSlot - 1;
}

/** A burst decoded: the signal is DMR */
static void goodBurst(struct dmrLink *l)
{
    l->goodBursts++;
    if (!l->locked) {
        struct dmrEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = DMR_EV_LOCK;
        ev.u.lock.locked = true;
        ev.u.lock.sync = l->demod.family;
        l->locked = true;
        emit(l, &ev);
    }
}

static void dataBurst(struct dmrLink *l, const struct dmrBurst *b,
                      struct dmrLinkSlot *s, uint8_t slot)
{
    uint8_t st;
    int errs = dmrFec_golay2087Decode(slotTypeBits(b, false), &st);

    if (errs < 0) {
        l->badBursts++;
        return;
    }
    goodBurst(l);
    if (errs == 0)
        votePolarity(l, 1);

    uint8_t cc = st >> 4;
    uint8_t dt = st & 0x0f;
    uint8_t info[12];
    bool infoOk = false;

    if (dt == DMR_DT_VOICE_LC_HEADER || dt == DMR_DT_TERMINATOR_LC
        || dt == DMR_DT_CSBK || dt == DMR_DT_PI_HEADER)
        infoOk = decodeInfo(b, info);

    switch (dt) {
        case DMR_DT_VOICE_LC_HEADER:
        case DMR_DT_TERMINATOR_LC: {
            const uint8_t *mask = (dt == DMR_DT_VOICE_LC_HEADER) ?
                                      maskHeader :
                                      maskTerminator;
            for (int i = 0; i < 3; i++)
                info[9 + i] ^= mask[i];
            bool lcOk = dmrFec_rs129Check(info);
            if (dt == DMR_DT_VOICE_LC_HEADER) {
                if (lcOk)
                    namedCall(l, s, slot, cc, info, false);
                s->voice = false;
            } else {
                if (lcOk && s->active && !s->call.ids)
                    namedCall(l, s, slot, cc, info, false);
                endCall(l, s);
            }
            if (s->active)
                s->lastActive = b->index;
            return;
        }

        case DMR_DT_PI_HEADER: {
            /* Only with its CRC right: a damaged burst's slot type can
             * read as a PI header */
            uint16_t crc = dmrFec_crcCcitt(info, 10) ^ MASK_PI_HEADER;
            if (!infoOk || crc != (((uint16_t)info[10] << 8) | info[11]))
                break;
            if (s->active) {
                s->alg = info[0];
                s->keyId = info[2];
                s->mi = ((uint32_t)info[3] << 24) | ((uint32_t)info[4] << 16)
                      | ((uint32_t)info[5] << 8) | info[6];
                s->miKnown = true;
                s->miFresh = true;
            }
            if (s->active && !s->call.encrypted) {
                s->call.encrypted = true;
                callEvent(l, s, DMR_CALL_UPDATE);
            }
            if (s->active)
                s->lastActive = b->index;
            break;
        }

        default:
            break;
    }

    struct dmrEvent ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = DMR_EV_DATA;
    ev.u.data.slot = slot;
    ev.u.data.colourCode = cc;
    ev.u.data.dataType = dt;
    if (dt == DMR_DT_CSBK) {
        uint16_t crc = dmrFec_crcCcitt(info, 10) ^ MASK_CSBK;
        ev.u.data.crcOk = infoOk
                       && crc == (((uint16_t)info[10] << 8) | info[11]);
        ev.u.data.csbko = info[0] & 0x3f;
    }
    emit(l, &ev);

    /* An idle or data burst on a slot with a call: the call is over */
    if (s->active && dt != DMR_DT_PI_HEADER && !s->voice)
        endCall(l, s);
}

/** Voice burst B to F: the EMB and a fragment of the embedded LC */
static void embeddedBurst(struct dmrLink *l, const struct dmrBurst *b,
                          struct dmrLinkSlot *s, uint8_t slot)
{
    uint8_t embBits[16];
    uint8_t emb;

    memcpy(embBits, &b->bits[EMB1], 8);
    memcpy(&embBits[8], &b->bits[EMB2], 8);
    if (dmrFec_qr1676Decode((uint16_t)bitsValue(embBits, 16), &emb) < 0) {
        l->badBursts++;
        s->embCount = 0;
        return;
    }
    goodBurst(l);

    uint8_t cc = emb >> 3;
    bool pi = (emb >> 2) & 1;
    uint8_t lcss = emb & 3;

    /* Voice confirmed: a call joined late, not named yet */
    unnamedCall(l, s, slot, cc);
    s->lastActive = b->index;
    /* The privacy bit counts once seen in PI_EMBS EMBs in a row of the
     * call's colour code */
    if (s->active && cc == s->call.colourCode) {
        if (!pi) {
            if (s->piCount > 0)
                s->piCount--;
        } else if (s->piCount < PI_EMBS) {
            s->piCount++;
        }
    }
    if (s->piCount >= PI_EMBS && s->active && !s->call.encrypted) {
        s->call.encrypted = true;
        callEvent(l, s, DMR_CALL_UPDATE);
    }

    /* LCSS: 1 first fragment, 3 continuation, 2 last, 0 single */
    const uint8_t *frag = &b->bits[EMBEDDED];
    if (lcss == 1) {
        memcpy(s->emb, frag, 32);
        s->embCount = 1;
    } else if (lcss == 3 && (s->embCount == 1 || s->embCount == 2)) {
        memcpy(&s->emb[32 * s->embCount], frag, 32);
        s->embCount++;
    } else if (lcss == 2 && s->embCount == 3) {
        uint8_t lc[9];
        memcpy(&s->emb[96], frag, 32);
        s->embCount = 0;
        if (dmrFec_embeddedLcDecode(s->emb, lc)) {
            uint8_t flco = lc[0] & 0x3fu;
            if (flco >= DMR_FLCO_TA_HDR && flco <= DMR_FLCO_TA_BLK3)
                takeTalkerAlias(l, s, slot, flco, lc);
            else
                namedCall(l, s, slot, cc, lc, true);
        }
    } else {
        s->embCount = 0;
    }
}

/** A voice burst, for its speech */
static void voiceEvent(struct dmrLink *l, const struct dmrBurst *b,
                       const struct dmrLinkSlot *s, uint8_t slot)
{
    struct dmrEvent ev;

    memset(&ev, 0, sizeof(ev));
    ev.type = DMR_EV_VOICE;
    ev.u.voice.slot = slot;
    ev.u.voice.colourCode = s->active ? s->call.colourCode : 0xff;
    ev.u.voice.encrypted = s->active && s->call.encrypted;
    ev.u.voice.hasIds = s->active && s->call.ids;
    ev.u.voice.bits = b->bits;
    ev.u.voice.soft = b->soft;
    ev.u.voice.pos = s->pos;
    ev.u.voice.miKnown = s->miKnown && !s->miFresh;
    ev.u.voice.alg = s->alg;
    ev.u.voice.keyId = s->keyId;
    ev.u.voice.mi = s->mi;
    emit(l, &ev);
}

void dmrLink_burst(void *link, const struct dmrBurst *b)
{
    struct dmrLink *l = (struct dmrLink *)link;

    /* Burst indices restart with each lock: calls held over it are kept */
    if (b->index == 0) {
        if (l->keepCalls)
            restartIndices(l);
        else
            resetState(l);
        l->keepCalls = false;
    }
    l->lastIndex = b->index;
    l->error = (l->error == 0) ? b->error : 0.8f * l->error + 0.2f * b->error;
    if (b->sync != DMR_SYNC_NONE) {
        l->dc = b->dc;
        l->level = b->level;
    }

    int si = slotOf(l, b);
    uint8_t slot = (si < 0) ? 0 : (uint8_t)(si + 1);
    struct dmrLinkSlot *s = &l->slot[(si < 0) ? 0 : si];
    /* Bursts between two of the same timeslot */
    uint32_t step = b->cachValid ? 2 : 1;

    if (b->sync != DMR_SYNC_NONE && !b->voice) {
        dataBurst(l, b, s, slot);
    } else if (b->sync != DMR_SYNC_NONE) {
        /* Voice burst A: would it be a data burst with the other polarity? */
        uint8_t st;
        if (dmrFec_golay2087Decode(slotTypeBits(b, true), &st) == 0)
            votePolarity(l, -1);
        s->voice = true;
        s->pos = 0;
        nextSuperframe(s);
        s->lastVoice = b->index;
        s->embCount = 0;
        if (s->active)
            s->lastActive = b->index;
        voiceEvent(l, b, s, slot);
    } else if (s->voice && b->index - s->lastVoice == step
               && b->error > DMR_LINK_VOICE_ERROR) {
        /* No sync and only noise: the transmitter has stopped (its
         * terminator missed). Not played: noise decodes as garbled speech */
        s->voice = false;
        l->badBursts++;
    } else if (s->voice && b->index - s->lastVoice == step) {
        /* No sync where voice goes on: B to F, or an A whose sync was
         * lost */
        s->pos = (uint8_t)((s->pos + 1) % 6);
        if (s->pos == 0)
            nextSuperframe(s);
        s->lastVoice = b->index;
        if (s->pos != 0)
            embeddedBurst(l, b, s, slot);
        voiceEvent(l, b, s, slot);
    } else {
        l->badBursts++;
    }

    /* Calls with nothing heard for a while */
    for (int i = 0; i < 2; i++) {
        struct dmrLinkSlot *o = &l->slot[i];
        if (o->active && b->index - o->lastActive > DMR_LINK_CALL_TIMEOUT)
            endCall(l, o);
        if (o->voice && b->index - o->lastVoice > 2 * step)
            o->voice = false;
    }
}

void dmrLink_process(struct dmrLink *l, const int16_t *samples, unsigned n)
{
    dmrDemod_process(&l->demod, samples, n);

    if (dmrDemod_locked(&l->demod)) {
        /* Sync again: the calls held go on (goodBurst reports the lock) */
        l->held = false;
        return;
    }

    if (l->held) {
        /* Still no sync: the calls are ended once the hold has run out */
        l->heldSamples += n;
        if (l->heldSamples >= DMR_LINK_HOLD_SAMPLES) {
            endAll(l);
            resetState(l);
            l->held = false;
            l->keepCalls = false;
        }
        return;
    }

    if (l->locked) {
        /*
         * Sync lost in a call: report it, but keep the calls (their talkgroup
         * and talker) for DMR_LINK_HOLD_SAMPLES, instead of ending them at
         * once as before
         */
        struct dmrEvent ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = DMR_EV_LOCK;
        l->locked = false;
        emit(l, &ev);
        l->held = true;
        l->heldSamples = 0;
        l->keepCalls = l->slot[0].active || l->slot[1].active;
    }
}
