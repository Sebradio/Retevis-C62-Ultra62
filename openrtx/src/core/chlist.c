/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <string.h>
#include "core/chlist.h"

#define CHANNEL_SIZE 20
#define FILTER_SIZE 4
#define ID_SIZE 12
#define LA_SIZE 8
#define RANGE_SIZE 20
#define DMR_HEADER_SIZE 20
#define DMR_VERSION 2
#define DMR_SIZE 8
#define DMR_KEY_SIZE 8
#define P25_HEADER_SIZE 20
#define P25_VERSION 1
#define P25_TG_SIZE 12
#define P25_RID_SIZE 8
#define P25_SITE_SIZE 8
#define P25_CC_SIZE 4
#define ZONE_HEADER_SIZE 16
#define ZONE_VERSION 1
#define ZONE_REC_SIZE 8

/* The image in use, NULL if none */
static const uint8_t *img;
static uint32_t strOffset;
static uint16_t nChannels, nFilters, nIds, nLas, nRanges;
static uint32_t channelsAt, filtersAt, idsAt, lasAt, rangesAt;
static const uint8_t *dmrImg; /* The DMR contacts extension, NULL if none */
static uint16_t nDmr, nDmrContacts, nDmrKeys;
static const uint8_t *p25Img; /* The P25X extension, NULL if none */
static uint16_t nP25Tg, nP25Rid, nP25Sites;
static uint32_t p25TgsAt, p25RidsAt, p25SitesAt, p25CcsAt, p25StrAt;
static bool p25HasAllow;
static const uint8_t *zoneImg; /* The ZONE extension, NULL if none */
static uint16_t nZones;
static uint32_t zoneRecsAt, zoneStrAt;

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

uint32_t chlist_crc32(const void *data, size_t len)
{
    const uint8_t *p = data;
    uint32_t crc = 0xffffffffu;

    while (len--) {
        crc ^= *p++;
        for (int b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }

    return ~crc;
}

/** A string reference of a candidate image: inside the string table */
static bool strOk(uint32_t strAt, uint32_t size, uint32_t ref)
{
    return ref < size - strAt;
}

/**
 * A range's name format: exactly one %u, with optional flags 0 or -, and a
 * width of up to two digits; %% allowed.
 */
static bool formatOk(const char *f)
{
    unsigned conversions = 0;

    while (*f != '\0') {
        if (*f++ != '%')
            continue;
        if (*f == '%') {
            f++;
            continue;
        }
        while (*f == '0' || *f == '-')
            f++;
        for (int d = 0; d < 2 && *f >= '0' && *f <= '9'; d++)
            f++;
        if (*f != 'u')
            return false;
        f++;
        conversions++;
    }

    return conversions == 1;
}

/**
 * Use the DMR contacts extension after the image, if a valid one is there.
 *
 * @param ext: where it would start.
 * @param room: bytes readable from ext.
 * @return extension size in bytes if valid, else 0.
 */
static uint32_t openDmr(const uint8_t *ext, size_t room)
{
    dmrImg = NULL;
    nDmr = nDmrContacts = nDmrKeys = 0;
    if (room < DMR_HEADER_SIZE || memcmp(ext, "DMRC", 4) != 0
        || rd16(ext + 4) != DMR_VERSION)
        return 0;

    uint16_t n = rd16(ext + 6);
    uint16_t nk = rd16(ext + 16);
    uint32_t size = rd32(ext + 8);
    uint32_t strAt = DMR_HEADER_SIZE + (uint32_t)n * DMR_SIZE
                   + (uint32_t)nk * DMR_KEY_SIZE;
    if (size > room || strAt >= size || ext[size - 1] != '\0')
        return 0;
    if (chlist_crc32(ext + DMR_HEADER_SIZE, size - DMR_HEADER_SIZE)
        != rd32(ext + 12))
        return 0;
    uint16_t contacts = 0;
    for (unsigned i = 0; i < n; i++) {
        const uint8_t *r = ext + DMR_HEADER_SIZE + i * DMR_SIZE;
        if (!strOk(strAt, size, rd32(r + 4)))
            return 0;
        if ((rd32(r) & CHLIST_NXDN_NAME) == 0u)
            contacts++;
    }

    dmrImg = ext;
    nDmr = n;
    nDmrContacts = contacts;
    nDmrKeys = nk;
    return size;
}

/**
 * Use the optional "P25X" extension block, if a valid one is present.
 *
 * @param ext: where it would start (4-byte aligned).
 * @param room: bytes readable from ext.
 */
static void openP25(const uint8_t *ext, size_t room)
{
    p25Img = NULL;
    nP25Tg = nP25Rid = nP25Sites = 0;
    p25TgsAt = p25RidsAt = p25SitesAt = p25CcsAt = p25StrAt = 0;
    p25HasAllow = false;

    if (room < P25_HEADER_SIZE || memcmp(ext, "P25X", 4) != 0
        || rd16(ext + 4) != P25_VERSION)
        return;

    uint16_t ntg = rd16(ext + 6);
    uint32_t size = rd32(ext + 8);
    uint32_t crc = rd32(ext + 12);
    uint16_t nrid = rd16(ext + 16);
    uint16_t nsite = rd16(ext + 18);
    if (nsite > 255u)
        return;

    uint32_t tgsAt = P25_HEADER_SIZE;
    uint32_t ridsAt = tgsAt + (uint32_t)ntg * P25_TG_SIZE;
    uint32_t sitesAt = ridsAt + (uint32_t)nrid * P25_RID_SIZE;
    uint32_t ccsAt = sitesAt + (uint32_t)nsite * P25_SITE_SIZE;
    if (size > room || size <= P25_HEADER_SIZE || ccsAt > size)
        return;
    if (chlist_crc32(ext + P25_HEADER_SIZE, size - P25_HEADER_SIZE) != crc)
        return;

    uint32_t totalCcs = 0;
    for (unsigned i = 0; i < nsite; i++) {
        const uint8_t *s = ext + sitesAt + i * P25_SITE_SIZE;
        uint32_t endCc = (uint32_t)rd16(s + 4) + (uint32_t)s[6];
        if (endCc > totalCcs)
            totalCcs = endCc;
    }
    if (totalCcs > (size - ccsAt) / P25_CC_SIZE)
        return;

    uint32_t strAt = ccsAt + totalCcs * P25_CC_SIZE;
    if (strAt >= size || ext[size - 1] != '\0')
        return;

    bool hasAllow = false;
    uint16_t prevTg = 0;
    uint16_t prevSys = 0;
    for (unsigned i = 0; i < ntg; i++) {
        const uint8_t *r = ext + tgsAt + i * P25_TG_SIZE;
        uint16_t tgid = rd16(r);
        uint16_t sysId = rd16(r + 10);
        if (i > 0 && (tgid < prevTg || (tgid == prevTg && sysId <= prevSys)))
            return;
        prevTg = tgid;
        prevSys = sysId;
        if (!strOk(strAt, size, rd32(r + 4)))
            return;
        if (r[2] & CHLIST_P25_ALLOW)
            hasAllow = true;
    }

    uint32_t prevRid = 0;
    for (unsigned i = 0; i < nrid; i++) {
        const uint8_t *r = ext + ridsAt + i * P25_RID_SIZE;
        uint32_t rid = rd32(r);
        if (i > 0 && rid <= prevRid)
            return;
        prevRid = rid;
        if (!strOk(strAt, size, rd32(r + 4)))
            return;
    }

    for (unsigned i = 0; i < nsite; i++) {
        const uint8_t *s = ext + sitesAt + i * P25_SITE_SIZE;
        if (!strOk(strAt, size, rd32(s)))
            return;
    }

    p25Img = ext;
    nP25Tg = ntg;
    nP25Rid = nrid;
    nP25Sites = nsite;
    p25TgsAt = tgsAt;
    p25RidsAt = ridsAt;
    p25SitesAt = sitesAt;
    p25CcsAt = ccsAt;
    p25StrAt = strAt;
    p25HasAllow = hasAllow;
}

static uint32_t openZone(const uint8_t *ext, size_t room)
{
    zoneImg = NULL;
    nZones = 0;
    zoneRecsAt = zoneStrAt = 0;

    if (room < ZONE_HEADER_SIZE || memcmp(ext, "ZONE", 4) != 0
        || rd16(ext + 4) != ZONE_VERSION)
        return 0;

    uint16_t nz = rd16(ext + 6);
    uint32_t size = rd32(ext + 8);
    uint32_t crc = rd32(ext + 12);
    uint32_t strAt = ZONE_HEADER_SIZE + (uint32_t)nz * ZONE_REC_SIZE;
    if (size > room || size <= ZONE_HEADER_SIZE || strAt >= size
        || ext[size - 1] != '\0')
        return 0;
    if (chlist_crc32(ext + ZONE_HEADER_SIZE, size - ZONE_HEADER_SIZE) != crc)
        return 0;

    for (unsigned i = 0; i < nz; i++) {
        uint32_t off = rd32(ext + ZONE_HEADER_SIZE + i * ZONE_REC_SIZE);
        if (off >= size - strAt)
            return 0;
        const char *s = (const char *)ext + strAt + off;
        if (memchr(s, '\0', size - strAt - off) == NULL)
            return 0;
    }

    zoneImg = ext;
    nZones = nz;
    zoneRecsAt = ZONE_HEADER_SIZE;
    zoneStrAt = strAt;
    return size;
}

int chlist_open(const void *image, size_t maxSize)
{
    const uint8_t *p = image;

    chlist_close();
    if (p == NULL || maxSize < CHLIST_HEADER_SIZE)
        return -1;
    if (memcmp(p, "OCHL", 4) != 0)
        return -1;
    if (rd16(p + 4) < CHLIST_VERSION_MIN || rd16(p + 4) > CHLIST_VERSION
        || rd16(p + 6) != CHLIST_HEADER_SIZE)
        return -2;

    uint32_t size = rd32(p + 8);
    uint16_t nc = rd16(p + 16), nf = rd16(p + 18), ni = rd16(p + 20);
    uint16_t nl = rd16(p + 22), nr = rd16(p + 24);
    uint32_t strAt = rd32(p + 28);

    /* Records fill the space up to the strings, which end the image */
    uint32_t end = CHLIST_HEADER_SIZE + (uint32_t)nc * CHANNEL_SIZE
                 + (uint32_t)nf * FILTER_SIZE + (uint32_t)ni * ID_SIZE
                 + (uint32_t)nl * LA_SIZE + (uint32_t)nr * RANGE_SIZE;
    if (size > maxSize || nf > CHLIST_MAX_FILTERS || strAt != end
        || strAt >= size || p[size - 1] != '\0')
        return -3;

    if (chlist_crc32(p + CHLIST_HEADER_SIZE, size - CHLIST_HEADER_SIZE)
        != rd32(p + 12))
        return -4;

    /* Every name inside the string table, every range format safe */
    uint32_t at = CHLIST_HEADER_SIZE;
    for (unsigned i = 0; i < nc; i++, at += CHANNEL_SIZE) {
        if (!strOk(strAt, size, rd32(p + at + 8)))
            return -5;
    }
    for (unsigned i = 0; i < nf; i++, at += FILTER_SIZE) {
        if (!strOk(strAt, size, rd32(p + at)))
            return -5;
    }
    for (unsigned i = 0; i < ni; i++, at += ID_SIZE) {
        if (!strOk(strAt, size, rd32(p + at + 4)))
            return -5;
    }
    for (unsigned i = 0; i < nl; i++, at += LA_SIZE) {
        if (!strOk(strAt, size, rd32(p + at + 4)))
            return -5;
    }
    for (unsigned i = 0; i < nr; i++, at += RANGE_SIZE) {
        uint32_t ref = rd32(p + at + 8);
        if (!strOk(strAt, size, ref)
            || !formatOk((const char *)p + strAt + ref))
            return -5;
    }

    nChannels = nc;
    nFilters = nf;
    nIds = ni;
    nLas = nl;
    nRanges = nr;
    channelsAt = CHLIST_HEADER_SIZE;
    filtersAt = channelsAt + (uint32_t)nc * CHANNEL_SIZE;
    idsAt = filtersAt + (uint32_t)nf * FILTER_SIZE;
    lasAt = idsAt + (uint32_t)ni * ID_SIZE;
    rangesAt = lasAt + (uint32_t)nl * LA_SIZE;
    strOffset = strAt;
    img = p;

    uint32_t extAt = (size + 3u) & ~3u;
    if (extAt < maxSize) {
        uint32_t dmrSize = openDmr(p + extAt, maxSize - extAt);
        if (dmrSize > 0)
            extAt += (dmrSize + 3u) & ~3u;
    }
    if (extAt < maxSize) {
        openP25(p + extAt, maxSize - extAt);
        if (p25Img != NULL) {
            uint32_t p25Size = rd32(p25Img + 8);
            extAt += (p25Size + 3u) & ~3u;
        }
    }
    if (extAt < maxSize)
        openZone(p + extAt, maxSize - extAt);

    return 0;
}

size_t chlist_zoneCount(void)
{
    return (zoneImg != NULL) ? nZones : 0;
}

const char *chlist_zoneName(size_t index)
{
    if (zoneImg == NULL || index >= nZones)
        return NULL;
    uint32_t off = rd32(zoneImg + zoneRecsAt + index * ZONE_REC_SIZE);
    return (const char *)(zoneImg + zoneStrAt + off);
}

bool chlist_zoneContains(size_t zoneIndex, uint16_t channelIndex)
{
    if (zoneImg == NULL || zoneIndex >= nZones)
        return false;
    const uint8_t *rec = zoneImg + zoneRecsAt + zoneIndex * ZONE_REC_SIZE;
    uint16_t first = rd16(rec + 4);
    uint16_t count = rd16(rec + 6);
    return channelIndex >= first && channelIndex < (uint16_t)(first + count);
}

void chlist_close(void)
{
    img = NULL;
    nChannels = nFilters = nIds = nLas = nRanges = 0;
    dmrImg = NULL;
    nDmr = nDmrContacts = nDmrKeys = 0;
    p25Img = NULL;
    nP25Tg = nP25Rid = nP25Sites = 0;
    p25TgsAt = p25RidsAt = p25SitesAt = p25CcsAt = p25StrAt = 0;
    zoneImg = NULL;
    nZones = 0;
    zoneRecsAt = zoneStrAt = 0;
    p25HasAllow = false;
}

bool chlist_valid(void)
{
    return img != NULL;
}

static const char *str(uint32_t ref)
{
    return (const char *)img + strOffset + ref;
}

size_t chlist_channelCount(void)
{
    return nChannels;
}

size_t chlist_filterCount(void)
{
    return nFilters;
}

size_t chlist_idCount(void)
{
    return nIds;
}

size_t chlist_laCount(void)
{
    return nLas;
}

size_t chlist_rangeCount(void)
{
    return nRanges;
}

bool chlist_channel(size_t i, struct chlistChannel *out)
{
    if (i >= nChannels)
        return false;

    const uint8_t *r = img + channelsAt + i * CHANNEL_SIZE;
    out->rxHz = rd32(r);
    out->txHz = rd32(r + 4);
    out->name = str(rd32(r + 8));
    out->mode = r[12];
    out->bandwidth = r[13];
    out->flags = r[14];
    out->rxTone = r[15];
    out->txTone = r[16];
    out->toneFlags = r[17]; /* 0 in images from before DCS */
    out->reserved = r[18];  /* P25 site index (0xFF = none), DMR CC/TS, NXDN LCN lo */
    out->extra = r[19];     /* NXDN LCN hi (0 on older lists) */
    return true;
}

const char *chlist_filterName(size_t i)
{
    if (i >= nFilters)
        return NULL;

    return str(rd32(img + filtersAt + i * FILTER_SIZE));
}

bool chlist_id(size_t i, struct chlistId *out)
{
    if (i >= nIds)
        return false;

    const uint8_t *r = img + idsAt + i * ID_SIZE;
    uint32_t ssi = rd32(r);
    out->ssi = ssi & 0xffffff;
    out->priority = (uint8_t)(ssi >> 24);
    out->name = str(rd32(r + 4));
    out->filters = rd32(r + 8);
    return true;
}

bool chlist_la(size_t i, struct chlistLa *out)
{
    if (i >= nLas)
        return false;

    const uint8_t *r = img + lasAt + i * LA_SIZE;
    out->la = rd16(r);
    out->name = str(rd32(r + 4));
    return true;
}

bool chlist_range(size_t i, struct chlistRange *out)
{
    if (i >= nRanges)
        return false;

    const uint8_t *r = img + rangesAt + i * RANGE_SIZE;
    uint32_t first = rd32(r);
    out->first = first & 0xffffff;
    out->priority = (uint8_t)(first >> 24);
    out->last = rd32(r + 4) & 0xffffff;
    out->format = str(rd32(r + 8));
    out->base = rd32(r + 12);
    out->filters = rd32(r + 16);
    return true;
}

size_t chlist_dmrCount(void)
{
    return nDmrContacts;
}

bool chlist_dmrContactEx(size_t i, uint32_t *id, const char **name,
                         uint8_t *flags)
{
    if (dmrImg == NULL || i >= nDmrContacts)
        return false;
    uint32_t strAt = DMR_HEADER_SIZE + (uint32_t)nDmr * DMR_SIZE
                   + (uint32_t)nDmrKeys * DMR_KEY_SIZE;
    /* The i-th DMR name: NXDN's (CHLIST_NXDN_NAME) share the table */
    for (size_t n = 0; n < nDmr; n++) {
        const uint8_t *r = dmrImg + DMR_HEADER_SIZE + n * DMR_SIZE;
        uint32_t ident = rd32(r);
        if ((ident & CHLIST_NXDN_NAME) != 0u)
            continue;
        if (i-- == 0) {
            if (id != NULL)
                *id = ident & CHLIST_DMR_ID_MASK;
            if (name != NULL)
                *name = (const char *)dmrImg + strAt + rd32(r + 4);
            if (flags != NULL)
                *flags = (uint8_t)(ident >> 24);
            return true;
        }
    }
    return false;
}

bool chlist_dmrContact(size_t i, uint32_t *id, const char **name)
{
    return chlist_dmrContactEx(i, id, name, NULL);
}

bool chlist_dmrKey(size_t channel, uint8_t key[5], uint8_t *keyId)
{
    if (dmrImg == NULL)
        return false;
    const uint8_t *keys = dmrImg + DMR_HEADER_SIZE + (uint32_t)nDmr * DMR_SIZE;
    for (unsigned i = 0; i < nDmrKeys; i++) {
        const uint8_t *r = keys + i * DMR_KEY_SIZE;
        if (rd16(r) == channel) {
            *keyId = r[2];
            memcpy(key, r + 3, 5);
            return true;
        }
    }
    return false;
}

/*
 * Binary search in the DMR/NXDN names table: sorted by (ident & 0x01ffffffu),
 * where bit 24 is 0 for DMR and CHLIST_NXDN_NAME for NXDN; bits 25..31 carry
 * optional DMR contact flags.
 */
static const uint8_t *findDmr(uint32_t key)
{
    if (dmrImg == NULL || nDmr == 0)
        return NULL;

    size_t lo = 0;
    size_t hi = nDmr;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const uint8_t *r = dmrImg + DMR_HEADER_SIZE + mid * DMR_SIZE;
        uint32_t cur = rd32(r) & (CHLIST_NXDN_NAME | CHLIST_DMR_ID_MASK);
        if (cur == key)
            return r;
        if (cur < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NULL;
}

static const char *nameOf(uint32_t key)
{
    const uint8_t *r = findDmr(key);
    if (r == NULL)
        return NULL;
    uint32_t strAt = DMR_HEADER_SIZE + (uint32_t)nDmr * DMR_SIZE
                   + (uint32_t)nDmrKeys * DMR_KEY_SIZE;
    return (const char *)dmrImg + strAt + rd32(r + 4);
}

uint8_t chlist_dmrFlags(uint32_t id)
{
    const uint8_t *r = findDmr(id & CHLIST_DMR_ID_MASK);
    if (r == NULL)
        return 0;
    return (uint8_t)(rd32(r) >> 24);
}

const char *chlist_dmrName(uint32_t id)
{
    return nameOf(id & CHLIST_DMR_ID_MASK);
}

const char *chlist_nxdnName(uint32_t id)
{
    return nameOf((id & 0xffffu) | CHLIST_NXDN_NAME);
}

static const uint8_t *findP25TgSys(uint16_t tgid, uint16_t sysId)
{
    if (p25Img == NULL || nP25Tg == 0)
        return NULL;

    size_t lo = 0;
    size_t hi = nP25Tg;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const uint8_t *r = p25Img + p25TgsAt + mid * P25_TG_SIZE;
        if (rd16(r) < tgid)
            lo = mid + 1;
        else
            hi = mid;
    }

    const uint8_t *fallback = NULL;
    for (size_t i = lo; i < nP25Tg; i++) {
        const uint8_t *r = p25Img + p25TgsAt + i * P25_TG_SIZE;
        if (rd16(r) != tgid)
            break;
        uint16_t recSys = rd16(r + 10);
        if (sysId != 0u && recSys == sysId)
            return r;
        if (recSys == 0u && fallback == NULL)
            fallback = r;
    }
    return fallback;
}

const char *chlist_p25TgNameSys(uint16_t tgid, uint16_t sysId, uint8_t *flags)
{
    const uint8_t *r = findP25TgSys(tgid, sysId);
    if (r == NULL) {
        if (flags != NULL)
            *flags = 0;
        return NULL;
    }
    if (flags != NULL)
        *flags = r[2];
    return (const char *)p25Img + p25StrAt + rd32(r + 4);
}

const char *chlist_p25TgName(uint16_t tgid, uint8_t *flags)
{
    return chlist_p25TgNameSys(tgid, 0u, flags);
}

const char *chlist_p25RidName(uint32_t rid)
{
    if (p25Img == NULL || nP25Rid == 0)
        return NULL;

    size_t lo = 0;
    size_t hi = nP25Rid;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const uint8_t *r = p25Img + p25RidsAt + mid * P25_RID_SIZE;
        uint32_t cur = rd32(r);
        if (cur == rid)
            return (const char *)p25Img + p25StrAt + rd32(r + 4);
        if (cur < rid)
            lo = mid + 1;
        else
            hi = mid;
    }
    return NULL;
}

bool chlist_p25TgBlockedSys(uint16_t tgid, uint16_t sysId)
{
    const uint8_t *r = findP25TgSys(tgid, sysId);
    return r != NULL && (r[2] & CHLIST_P25_BLOCK) != 0;
}

bool chlist_p25TgBlocked(uint16_t tgid)
{
    return chlist_p25TgBlockedSys(tgid, 0u);
}

bool chlist_p25TgHasAllow(void)
{
    return p25HasAllow;
}

bool chlist_p25TgAllowedSys(uint16_t tgid, uint16_t sysId, uint8_t *prio)
{
    const uint8_t *r = findP25TgSys(tgid, sysId);
    if (r != NULL && (r[2] & CHLIST_P25_BLOCK) != 0)
        return false;
    if (p25HasAllow) {
        if (r == NULL || (r[2] & CHLIST_P25_ALLOW) == 0)
            return false;
        if (prio != NULL)
            *prio = r[3];
        return true;
    }
    if (prio != NULL)
        *prio = (r != NULL) ? r[3] : 0;
    return true;
}

bool chlist_p25TgAllowed(uint16_t tgid, uint8_t *prio)
{
    return chlist_p25TgAllowedSys(tgid, 0u, prio);
}

size_t chlist_p25SiteCcs(uint8_t siteIdx, uint32_t *outHz, size_t max)
{
    if (p25Img == NULL || siteIdx >= nP25Sites)
        return 0;

    const uint8_t *s = p25Img + p25SitesAt + (size_t)siteIdx * P25_SITE_SIZE;
    uint16_t firstCc = rd16(s + 4);
    uint8_t nCc = s[6];
    if (outHz == NULL)
        return nCc;

    size_t n = (nCc < max) ? nCc : max;
    for (size_t i = 0; i < n; i++)
        outHz[i] = rd32(p25Img + p25CcsAt + (firstCc + i) * P25_CC_SIZE);
    return n;
}

size_t chlist_p25SiteCcsForFreq(uint32_t freqHz, uint32_t *outHz, size_t max)
{
    if (p25Img == NULL || freqHz == 0)
        return 0;

    for (unsigned s = 0; s < nP25Sites; s++) {
        const uint8_t *rec = p25Img + p25SitesAt + s * P25_SITE_SIZE;
        uint16_t firstCc = rd16(rec + 4);
        uint8_t nCc = rec[6];
        for (unsigned j = 0; j < nCc; j++) {
            uint32_t hz = rd32(p25Img + p25CcsAt + (firstCc + j) * P25_CC_SIZE);
            if (hz == freqHz)
                return chlist_p25SiteCcs((uint8_t)s, outHz, max);
        }
    }
    return 0;
}
