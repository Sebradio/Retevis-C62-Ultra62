/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "protocols/DMR/DmrFec.h"
#include "protocols/DMR/DmrLink.h"
#include "protocols/DMR/DmrTx.h"

/* Mobile station syncs (ETSI TS 102 361-1, 9.1.1): data is voice inverted */
#define MS_VOICE_SYNC 0x7F7D5DD57DFDull
#define MS_DATA_SYNC (MS_VOICE_SYNC ^ 0xAAAAAAAAAAAAull)

/* LC CRC masks of the header and terminator (9.3.7) */
#define MASK_HEADER 0x96
#define MASK_PI_HEADER 0x6969
#define MASK_TERMINATOR 0x99

/*
 * An AMBE+2 silence frame, FEC coded and interleaved, as DMR radios send it
 * (and MMDVMHost, DMR_SILENCE_DATA): it decodes without errors to silence
 */
static const uint8_t silenceFrame[9] = {
    0xB9, 0xE8, 0x81, 0x52, 0x61, 0x73, 0x00, 0x2A, 0x6B,
};

static void put(uint8_t *bits, uint64_t value, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        bits[i] = (uint8_t)((value >> (n - 1 - i)) & 1);
}

static void lcBytes(const struct dmrTxCall *c, uint8_t lc[12])
{
    memset(lc, 0, 12);
    lc[0] = c->group ? DMR_FLCO_GROUP : DMR_FLCO_PRIVATE;
    lc[1] = c->privacy ? 0x10u : 0x00u; /* Motorola / DMRA FID when private */
    lc[2] = c->privacy ? DMR_OPT_PRIVACY : 0;
    lc[3] = (uint8_t)(c->dst >> 16);
    lc[4] = (uint8_t)(c->dst >> 8);
    lc[5] = (uint8_t)c->dst;
    lc[6] = (uint8_t)(c->src >> 16);
    lc[7] = (uint8_t)(c->src >> 8);
    lc[8] = (uint8_t)c->src;
}

void dmrTx_lcBurst(uint8_t *bits, uint8_t cc, uint8_t dataType,
                   const struct dmrTxCall *call)
{
    uint8_t lc[12];
    uint8_t coded[196];

    lcBytes(call, lc);
    dmrFec_rs129Parity(lc, &lc[9]);
    uint8_t mask = (dataType == DMR_DT_VOICE_LC_HEADER) ? MASK_HEADER :
                                                          MASK_TERMINATOR;
    lc[9] ^= mask;
    lc[10] ^= mask;
    lc[11] ^= mask;
    dmrFec_bptc19696Encode(lc, coded);

    /* Info 98, slot type 10, sync 48, slot type 10, info 98 */
    uint32_t slotType =
        dmrFec_golay2087Encode((uint8_t)((cc & 0xf) << 4 | (dataType & 0xf)));
    memcpy(&bits[0], &coded[0], 98);
    put(&bits[98], slotType >> 10, 10);
    put(&bits[108], MS_DATA_SYNC, 48);
    put(&bits[156], slotType & 0x3ff, 10);
    memcpy(&bits[166], &coded[98], 98);
}

void dmrTx_voiceBurst(uint8_t *bits, uint8_t cc, unsigned n,
                      const struct dmrTxCall *call, const uint8_t *speech)
{
    /* LCSS of B to F: first, continuation, continuation, last, single */
    static const uint8_t lcss[6] = { 0, 1, 3, 3, 2, 0 };

    memcpy(&bits[0], &speech[0], 108);
    memcpy(&bits[156], &speech[108], 108);

    if (n == 0) {
        put(&bits[108], MS_VOICE_SYNC, 48);
        return;
    }

    uint16_t emb =
        dmrFec_qr1676Encode((uint8_t)((cc & 0xf) << 3 | (call->privacy ? 4 : 0)
                                      | (lcss[n % 6] & 3)));
    put(&bits[108], emb >> 8, 8);
    if (n >= 1 && n <= 4) {
        uint8_t lc[12], raw[128];
        lcBytes(call, lc);
        dmrFec_embeddedLcEncode(lc, raw);
        memcpy(&bits[116], &raw[32 * (n - 1)], 32);
    } else {
        /* F: a null embedded signalling fragment */
        memset(&bits[116], 0, 32);
    }
    put(&bits[148], emb & 0xff, 8);
}

void dmrTx_piBurst(uint8_t *bits, uint8_t cc, uint8_t alg, uint8_t keyId,
                   uint32_t mi, uint32_t dst)
{
    uint8_t info[12];
    uint8_t coded[196];

    info[0] = alg;
    info[1] = 0x10; /* DMRA */
    info[2] = keyId;
    info[3] = (uint8_t)(mi >> 24);
    info[4] = (uint8_t)(mi >> 16);
    info[5] = (uint8_t)(mi >> 8);
    info[6] = (uint8_t)mi;
    info[7] = (uint8_t)(dst >> 16);
    info[8] = (uint8_t)(dst >> 8);
    info[9] = (uint8_t)dst;
    uint16_t crc = dmrFec_crcCcitt(info, 10) ^ MASK_PI_HEADER;
    info[10] = (uint8_t)(crc >> 8);
    info[11] = (uint8_t)crc;
    dmrFec_bptc19696Encode(info, coded);

    uint32_t slotType =
        dmrFec_golay2087Encode((uint8_t)((cc & 0xf) << 4 | DMR_DT_PI_HEADER));
    memcpy(&bits[0], &coded[0], 98);
    put(&bits[98], slotType >> 10, 10);
    put(&bits[108], MS_DATA_SYNC, 48);
    put(&bits[156], slotType & 0x3ff, 10);
    memcpy(&bits[166], &coded[98], 98);
}

void dmrTx_silence(uint8_t *speech)
{
    for (unsigned i = 0; i < 216; i++) {
        unsigned k = i % 72;
        speech[i] = (uint8_t)((silenceFrame[k / 8] >> (7 - k % 8)) & 1);
    }
}
