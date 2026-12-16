/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_CHLIST_H
#define OPENRTX_CHLIST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Channel list image: the channels of memory mode, and the TETRA talkgroup
 * names, filters and location area names, in one binary image kept apart
 * from the firmware (on the C62, in its own flash area). One firmware then
 * serves everyone, each with their own list.
 *
 * scripts/chlist.py builds an image from a list header, the format of
 * platform/drivers/CPS/cps_io_builtin.c and
 * openrtx/include/protocols/TETRA/TetraIds.h. The image is read in place:
 * names point into it.
 *
 * Layout, little endian, every record 4-byte aligned:
 *
 *   header, 32 bytes:
 *     0  magic "OCHL"
 *     4  u16 version (2; 1 is read too, it has no priorities)
 *     6  u16 header size (32)
 *     8  u32 image size, header included
 *    12  u32 CRC-32 (IEEE) of the bytes after the header
 *    16  u16 channels, u16 filters, u16 identities, u16 location areas,
 *        u16 identity ranges, u16 reserved (0)
 *    28  u32 offset of the string table from the start of the image
 *   then the records, in that order:
 *     channel 20 bytes: u32 rx Hz, u32 tx Hz, u32 name, u8 mode, u8
 *       bandwidth (enum bandwidth), u8 flags (bit 0: receive only), u8 rx
 *       tone, u8 tx tone (bit 7: enabled, bits 6-0: CTCSS index), 3 x u8 0
 *     filter 4 bytes: u32 name (filter 1 onwards; 0 is "All")
 *     identity 12 bytes: u32 SSI (bits 0-23) and priority (bits 24-31),
 *       u32 name, u32 filter mask
 *     location area 8 bytes: u16 LA, u16 0, u32 name
 *     identity range 20 bytes: u32 first SSI (bits 0-23) and priority
 *       (bits 24-31), u32 last SSI, u32 name format, u32 base, u32 filter
 *       mask
 *   then the strings, each ending with a NUL; names are offsets into them.
 *
 * DMR contacts, the names of DMR IDs and talkgroups, and the privacy keys of
 * DMR channels follow the image in an extension of their own, so that
 * firmware without them reads the image as before (it stops at the image
 * size). At the image size rounded up to 4:
 *
 *   extension header, 20 bytes:
 *     0  magic "DMRC"
 *     4  u16 version (2), u16 contacts
 *     8  u32 extension size, header included
 *    12  u32 CRC-32 (IEEE) of the bytes after the extension header
 *    16  u16 keys, u16 reserved (0)
 *   then the contacts, 8 bytes each, by ID: u32 ID (bits 0-23), u32 name
 *   then the keys, 8 bytes each: u16 channel (index, 0 the first), u8 key
 *     ID, 5 bytes of key (DMR Enhanced Privacy, protocols/DMR/DmrCrypt.h)
 *   then their strings, each ending with a NUL; names are offsets into them.
 *
 * A damaged or missing extension leaves the image in use, without contacts.
 *
 * P25 Phase 1 talkgroups, radio IDs and trunked sites follow in an optional
 * "P25X" extension block, 4-byte aligned after "DMRC" (or after "OCHL" if
 * no "DMRC" is present):
 *
 *   extension header, 20 bytes:
 *     0  magic "P25X"
 *     4  u16 version (1), u16 nTgs
 *     8  u32 extension size, header included
 *    12  u32 CRC-32 (IEEE) of the bytes after the extension header
 *    16  u16 nRids, u16 nSites
 *   then nTgs sorted 12-byte TG records:
 *     u16 tgid, u8 flags, u8 prio, u32 nameOff, u16 nac, u16 sysId
 *   then nRids sorted 8-byte RID records:
 *     u32 rid, u32 nameOff
 *   then nSites 8-byte site records:
 *     u32 nameOff, u16 firstCc, u8 nCc, u8 pad
 *   then u32 ccFreqs[] (Hz), then the NUL-terminated string table.
 *
 * Filter masks: bit n for filter n, bit 0 for an alarm talkgroup, bit 31
 * unused. Priorities: 0 none, 1 (lowest) to 15. A range's
 * name format has exactly one %u (with optional flags and width), given
 * the SSI minus the base.
 */

#define CHLIST_VERSION 2
/** Oldest version read: version 1 has no priorities (bits 24-31 zero) */
#define CHLIST_VERSION_MIN 1
#define CHLIST_HEADER_SIZE 32
/** Filters an image can define, besides "All" */
#define CHLIST_MAX_FILTERS 30

#define CHLIST_RX_ONLY   0x01
#define CHLIST_SCAN_SKIP 0x02

struct chlistChannel {
    uint32_t rxHz;
    uint32_t txHz;
    const char *name;
    uint8_t mode;
    uint8_t bandwidth;
    uint8_t flags;
    uint8_t rxTone;
    uint8_t txTone;
    uint8_t toneFlags; /**< CHLIST_RX_DCS... (or P25 channel flags) */
    uint8_t reserved;  /**< P25 site index (0xFF = none), DMR CC/TS, NXDN LCN lo */
    uint8_t extra;     /**< Byte 19 of channel record (NXDN LCN hi, 0 on old lists) */
};

/* Tone flags of a channel: its tones are DCS codes, and inverted */
#define CHLIST_RX_DCS 0x01
#define CHLIST_TX_DCS 0x02
#define CHLIST_RX_DCS_INV 0x04
#define CHLIST_TX_DCS_INV 0x08

struct chlistId {
    uint32_t ssi;
    const char *name;
    uint32_t filters;
    uint8_t priority; /**< 0 none, 1 to 15 */
};

struct chlistLa {
    uint16_t la;
    const char *name;
};

struct chlistRange {
    uint32_t first;
    uint32_t last;
    const char *format;
    uint32_t base;
    uint32_t filters;
    uint8_t priority; /**< 0 none, 1 to 15 */
};

/**
 * Use an image. Checks it whole first: without a valid image the list is
 * empty.
 *
 * @param image: start of the image, 4-byte aligned; it must stay readable.
 * @param maxSize: bytes readable from image.
 * @return 0 if the image is used, a negative number saying why not: -1 no
 * image (erased flash), -2 other version, -3 bad size or layout, -4 bad
 * CRC, -5 bad string or name format.
 */
int chlist_open(const void *image, size_t maxSize);

/**
 * Stop using the image: the list is empty.
 */
void chlist_close(void);

/** @return true if an image is in use. */
bool chlist_valid(void);

size_t chlist_channelCount(void);
size_t chlist_filterCount(void); /**< Filters besides "All" */
size_t chlist_idCount(void);
size_t chlist_laCount(void);
size_t chlist_rangeCount(void);

/**
 * Records by index, 0 onwards. Each returns false past the end.
 */
bool chlist_channel(size_t i, struct chlistChannel *out);
const char *chlist_filterName(size_t i); /**< i = 0 is filter 1 */
bool chlist_id(size_t i, struct chlistId *out);
bool chlist_la(size_t i, struct chlistLa *out);
bool chlist_range(size_t i, struct chlistRange *out);

/** @return the number of DMR contacts. */
size_t chlist_dmrCount(void);

/**
 * A DMR contact by index, in ID order.
 *
 * @param i: 0 onwards.
 * @param id: destination, the ID or talkgroup.
 * @param name: destination, its name.
 * @return false past the last one.
 */
bool chlist_dmrContact(size_t i, uint32_t *id, const char **name);

/**
 * The privacy key of a DMR channel.
 *
 * @param channel: the channel's index, 0 the first.
 * @param key: destination, 5 bytes.
 * @param keyId: destination, the key's ID sent in the PI header.
 * @return false if the channel has no key.
 */
bool chlist_dmrKey(size_t channel, uint8_t key[5], uint8_t *keyId);

/**
 * The name of a DMR ID or talkgroup.
 *
 * @param id: the ID, 24 bits.
 * @return its name, NULL if it has none.
 */
const char *chlist_dmrName(uint32_t id);

/* NXDN names (NXDN_ID) are kept with the DMR ones, this bit set in the ID */
#define CHLIST_NXDN_NAME 0x01000000u

/* Optional flags in top byte of DMR contact IDs (bits 25..31) */
#define CHLIST_DMR_PRIVATE    0x02000000u
#define CHLIST_DMR_BLOCK      0x04000000u
#define CHLIST_DMR_PRIO_SHIFT 27u
#define CHLIST_DMR_PRIO_MASK  0x78000000u
#define CHLIST_DMR_ID_MASK    0x00ffffffu

/** Return the raw top-byte flags of a DMR contact (CHLIST_DMR_* shifted >> 24). */
uint8_t chlist_dmrFlags(uint32_t id);

/** DMR contact by index with raw top-byte flags. */
bool chlist_dmrContactEx(size_t i, uint32_t *id, const char **name,
                         uint8_t *flags);

/**
 * The name of an NXDN talkgroup or unit, from the list's NXDN_ID entries.
 *
 * @param id: talkgroup or unit ID, 1 to 65535.
 * @return the name, or NULL if the list has none for it.
 */
const char *chlist_nxdnName(uint32_t id);

/* P25 talkgroup flags in the "P25X" extension */
#define CHLIST_P25_ALLOW 0x01
#define CHLIST_P25_BLOCK 0x02
#define CHLIST_P25_SAVE  0x04

/* P25 channel flags (stored in toneFlags / channel.p25.flags) */
#define CHLIST_P25_CH_SITE 0x01

/**
 * Look up a P25 talkgroup alias and flags from the "P25X" extension.
 *
 * @param tgid: 16-bit P25 talkgroup ID.
 * @param flags: optional destination for CHLIST_P25_* flags (0 if not found).
 * @return alias string, or NULL if not listed.
 */
const char *chlist_p25TgName(uint16_t tgid, uint8_t *flags);
const char *chlist_p25TgNameSys(uint16_t tgid, uint16_t sysId, uint8_t *flags);

/**
 * Look up a P25 radio unit ID (RID) alias from the "P25X" extension.
 *
 * @param rid: 24-bit P25 radio ID.
 * @return alias string, or NULL if not listed.
 */
const char *chlist_p25RidName(uint32_t rid);

/** @return true if tgid is explicitly marked CHLIST_P25_BLOCK. */
bool chlist_p25TgBlocked(uint16_t tgid);
bool chlist_p25TgBlockedSys(uint16_t tgid, uint16_t sysId);

/** @return true if at least one P25 talkgroup has CHLIST_P25_ALLOW set. */
bool chlist_p25TgHasAllow(void);

/**
 * Check if a P25 talkgroup is allowed (respecting block and allow-list).
 *
 * @param tgid: 16-bit talkgroup ID.
 * @param prio: optional destination for priority (0..15).
 * @return true if allowed.
 */
bool chlist_p25TgAllowed(uint16_t tgid, uint8_t *prio);
bool chlist_p25TgAllowedSys(uint16_t tgid, uint16_t sysId, uint8_t *prio);

/**
 * Copy the control channel frequencies (Hz) for a P25 site by index.
 *
 * @param siteIdx: 0-based site index from "P25X".
 * @param outHz: destination array (may be NULL to query count).
 * @param max: maximum entries to copy into outHz.
 * @return number of frequencies copied (or total for site if outHz is NULL).
 */
size_t chlist_p25SiteCcs(uint8_t siteIdx, uint32_t *outHz, size_t max);

/**
 * Find the P25 site containing freqHz and copy all of its control channels.
 *
 * @param freqHz: frequency to match against site CC lists, Hz.
 * @param outHz: destination array (may be NULL to query count).
 * @param max: maximum entries to copy into outHz.
 * @return number of frequencies copied, or 0 if no site matches.
 */
size_t chlist_p25SiteCcsForFreq(uint32_t freqHz, uint32_t *outHz, size_t max);

/**
 * CRC-32 (IEEE 802.3, as zlib's crc32()).
 */
uint32_t chlist_crc32(const void *data, size_t len);

/**
 * Number of zones in the optional "ZONE" extension block (0 if none).
 */
size_t chlist_zoneCount(void);

/**
 * Name of zone at 0-based index, or NULL if invalid.
 */
const char *chlist_zoneName(size_t index);

/**
 * @return true if 0-based zoneIndex contains channelIndex.
 */
bool chlist_zoneContains(size_t zoneIndex, uint16_t channelIndex);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_CHLIST_H */
