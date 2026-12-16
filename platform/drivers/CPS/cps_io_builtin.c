/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/*
 * Read-only codeplug compiled into the firmware, for radios without codeplug
 * storage. CPS_BUILTIN_LIST names a header listing the channels, one entry
 * per line:
 *
 *     CPS_CHANNEL("Name", frequency_hz, OPMODE_xxx)
 *     FM_CHANNEL("Name", rx_hz, tx_hz, width_hz, rx_tone, tx_tone)
 *
 * Channels are receive only, 25 kHz, with the same frequency for TX and RX
 * (FM_CHANNEL: its receive frequency).
 * There are no contacts and no banks, and every write fails. The TETRA_
 * entries in the same header are for TetraIds.c and are ignored here.
 *
 * With CONFIG_CHLIST the channels come instead from the channel list image
 * (core/chlist.h), kept apart from the firmware, with their own transmit
 * frequency, bandwidth and tones.
 */

#include <string.h>
#include "interfaces/cps_io.h"
#include "rtx/rtx.h"

#ifdef CONFIG_MEMCH
#include "core/memch.h"
#endif
#ifdef CONFIG_CHLIST
#include "core/chlist.h"
#elif !defined(CPS_BUILTIN_LIST)
#error "CPS_BUILTIN_LIST must name the channel list header"
#endif

#ifndef CONFIG_CHLIST

struct builtinChannel {
    const char *name;
    freq_t freq;
    uint8_t mode;
};

/* The sentinel keeps the array valid when the list is empty */
static const struct builtinChannel channels[] = {
#define CPS_CHANNEL(name, freq, mode) { (name), (freq), (mode) },
#define FM_CHANNEL(name, rx, ...) { (name), (rx), OPMODE_FM },
#define P25_CHANNEL(name, freq, ...) { (name), (freq), OPMODE_P25 },
#define P25_SITE(name, cc1, ...) { (name), (cc1), OPMODE_P25 },
#define P25_TG(...)
#define P25_RID(...)
#define YSF_CHANNEL(name, freq, ...) { (name), (freq), OPMODE_YSF },
#define DSTAR_CHANNEL(name, freq, ...) { (name), (freq), OPMODE_DSTAR },
#define TETRA_FILTER(...)
#define TETRA_ID(...)
#define TETRA_LA(...)
#define TETRA_ID_RANGE(...)
#include CPS_BUILTIN_LIST
#undef TETRA_ID_RANGE
#undef TETRA_LA
#undef TETRA_ID
#undef TETRA_FILTER
#undef DSTAR_CHANNEL
#undef YSF_CHANNEL
#undef P25_RID
#undef P25_TG
#undef P25_SITE
#undef P25_CHANNEL
#undef FM_CHANNEL
#undef CPS_CHANNEL
    { NULL, 0, OPMODE_NONE },
};

#define NUM_CHANNELS (sizeof(channels) / sizeof(channels[0]) - 1)
#endif

int cps_open(char *cps_name)
{
    (void)cps_name;
    return 0;
}

void cps_close()
{
}

int cps_create(char *cps_name)
{
    (void)cps_name;
    return -1;
}

int cps_readContact(contact_t *contact, uint16_t pos)
{
    (void)contact;
    (void)pos;
    return -1;
}

/*
 * From the channel list image (CONFIG_CHLIST) or the list built in; one
 * definition, on the same line in both builds (coverage reports merge them)
 */
int cps_readChannel(channel_t *channel, uint16_t pos)
{
#ifdef CONFIG_CHLIST
    struct chlistChannel c;

#ifdef CONFIG_MEMCH
    /* After the list's channels: the FM channels saved on the radio */
    if (pos >= chlist_channelCount()) {
        int slot = memch_nth((uint16_t)(pos - chlist_channelCount()));
        return (slot >= 0 && memch_read((uint16_t)slot, channel)) ? 0 : -1;
    }
#endif
    if (!chlist_channel(pos, &c))
        return -1;

    memset(channel, 0, sizeof(*channel));
    channel->mode = c.mode;
    channel->bandwidth = (c.bandwidth <= BW_6_25) ? c.bandwidth : BW_12_5;
    channel->rx_only = (c.flags & CHLIST_RX_ONLY) ? 1 : 0;
    channel->scan_skip = (c.flags & CHLIST_SCAN_SKIP) ? 1 : 0;
    channel->rx_frequency = c.rxHz;
    channel->tx_frequency = c.txHz;
    channel->power = CPS_DEFAULT_POWER; /* As cps_getDefaultChannel() */
    if (c.mode == OPMODE_FM) {
        channel->fm.rxToneEn = (c.rxTone >> 7) & 1;
        channel->fm.rxTone = c.rxTone & 0x7f;
        channel->fm.txToneEn = (c.txTone >> 7) & 1;
        channel->fm.txTone = c.txTone & 0x7f;
        channel->rxDcs = (c.toneFlags & CHLIST_RX_DCS) ? 1 : 0;
        channel->txDcs = (c.toneFlags & CHLIST_TX_DCS) ? 1 : 0;
        channel->rxDcsInv = (c.toneFlags & CHLIST_RX_DCS_INV) ? 1 : 0;
        channel->txDcsInv = (c.toneFlags & CHLIST_TX_DCS_INV) ? 1 : 0;
    } else if (c.mode == OPMODE_DMR) {
        channel->dmr.txTg = (uint32_t)c.rxTone | ((uint32_t)c.txTone << 8)
                          | ((uint32_t)c.toneFlags << 16);
        uint8_t cc = c.reserved & 0x1fu;
        if (cc >= 1u && cc <= 16u) {
            channel->dmr.rxColorCode = (uint8_t)(cc - 1u);
            channel->dmr.txColorCode = (uint8_t)(cc - 1u);
            channel->dmr.txFlags |= DMR_CH_CC_SET;
        }
        uint8_t ts = (c.reserved >> 5) & 0x03u;
        if (ts >= 1u && ts <= 2u) {
            channel->dmr.dmr_timeslot = ts;
            channel->dmr.txFlags |= DMR_CH_TS_SET;
        }
        if ((c.reserved & 0x80u) != 0u)
            channel->dmr.txFlags |= DMR_CH_PRIVATE;
    } else if (c.mode == OPMODE_NXDN) {
        channel->nxdn.ran = c.rxTone;
        channel->nxdn.txTg = (uint16_t)c.txTone | ((uint16_t)c.toneFlags << 8);
        channel->nxdn.lcn = (uint16_t)c.reserved | ((uint16_t)c.extra << 8);
    } else if (c.mode == OPMODE_P25) {
        channel->p25.rxNac = (uint16_t)c.rxTone | ((uint16_t)c.txTone << 8);
        channel->p25.flags = c.toneFlags;
        channel->p25.siteIdx = c.reserved;
    } else if (c.mode == OPMODE_YSF) {
        channel->ysf.rxDgId = (c.rxTone <= 99u) ? c.rxTone : 0u;
        channel->ysf.txDgId = (c.txTone <= 100u) ? c.txTone : 0u;
    }
    strncpy(channel->name, c.name, sizeof(channel->name) - 1);
#else
    if (pos >= NUM_CHANNELS)
        return -1;

    const struct builtinChannel *c = &channels[pos];

    memset(channel, 0, sizeof(*channel));
    channel->mode = c->mode;
    channel->bandwidth = BW_25;
    channel->rx_only = 1;
    channel->rx_frequency = c->freq;
    channel->tx_frequency = c->freq;
    strncpy(channel->name, c->name, sizeof(channel->name) - 1);
#endif
    return 0;
}

int cps_readBankHeader(bankHdr_t *b_header, uint16_t pos)
{
    (void)b_header;
    (void)pos;
    return -1;
}

int cps_readBankData(uint16_t bank_pos, uint16_t pos)
{
    (void)bank_pos;
    (void)pos;
    return -1;
}

int cps_writeContact(contact_t contact, uint16_t pos)
{
    (void)contact;
    (void)pos;
    return -1;
}

int cps_writeChannel(channel_t channel, uint16_t pos)
{
    (void)channel;
    (void)pos;
    return -1;
}

int cps_writeBankHeader(bankHdr_t b_header, uint16_t pos)
{
    (void)b_header;
    (void)pos;
    return -1;
}

int cps_writeBankData(uint32_t ch, uint16_t bank_pos, uint16_t pos)
{
    (void)ch;
    (void)bank_pos;
    (void)pos;
    return -1;
}

int cps_insertContact(contact_t contact, uint16_t pos)
{
    (void)contact;
    (void)pos;
    return -1;
}

int cps_insertChannel(channel_t channel, uint16_t pos)
{
    (void)channel;
    (void)pos;
    return -1;
}

int cps_insertBankHeader(bankHdr_t b_header, uint16_t pos)
{
    (void)b_header;
    (void)pos;
    return -1;
}

int cps_insertBankData(uint32_t ch, uint16_t bank_pos, uint16_t pos)
{
    (void)ch;
    (void)bank_pos;
    (void)pos;
    return -1;
}

int cps_deleteContact(uint16_t pos)
{
    (void)pos;
    return -1;
}

int cps_deleteChannel(channel_t channel, uint16_t pos)
{
    (void)channel;
    (void)pos;
    return -1;
}

int cps_deleteBankHeader(uint16_t pos)
{
    (void)pos;
    return -1;
}

int cps_deleteBankData(uint16_t bank_pos, uint16_t pos)
{
    (void)bank_pos;
    (void)pos;
    return -1;
}
