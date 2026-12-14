/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <string.h>
#include "core/chlist.h"
#include "core/zones.h"

#define ZONES_MAGIC   0x4E4F5A4FU /* "OZON" */
#define ZONES_VERSION 2U

typedef struct
{
    uint32_t     magic;
    uint16_t     version;
    uint16_t     count;
    uint32_t     crc;
    uint32_t     reserved;
    zoneRecord_t zones[ZONES_MAX];
    uint32_t     permSkip[ZONES_MASK_WORDS];
}
zoneStore_t;

#ifdef CONFIG_ZONES_SECTION
static zoneStore_t zStore __attribute__((section(CONFIG_ZONES_SECTION), aligned(4)));
#else
static zoneStore_t zStore;
#endif
static bool zLoaded = false;

__attribute__((weak)) int zones_nvmRead(void *buf, size_t len)
{
    (void)buf;
    (void)len;
    return -1;
}

__attribute__((weak)) int zones_nvmWrite(const void *buf, size_t len)
{
    (void)buf;
    (void)len;
    return -1;
}

void zones_init(void)
{
    memset(&zStore, 0, sizeof(zStore));
    zLoaded = true;
    if (zones_nvmRead(&zStore, sizeof(zStore)) < 0) {
        memset(&zStore, 0, sizeof(zStore));
        return;
    }
    if (zStore.magic != ZONES_MAGIC
        || (zStore.version != 1U && zStore.version != ZONES_VERSION)
        || zStore.count > ZONES_MAX) {
        memset(&zStore, 0, sizeof(zStore));
        return;
    }
    if (zStore.version == 1U) {
        uint32_t crc1 = chlist_crc32(zStore.zones, sizeof(zStore.zones));
        if (crc1 != zStore.crc) {
            memset(&zStore, 0, sizeof(zStore));
            return;
        }
        memset(zStore.permSkip, 0, sizeof(zStore.permSkip));
        zStore.version = ZONES_VERSION;
        return;
    }
    uint32_t crc = chlist_crc32(zStore.zones,
                                sizeof(zStore.zones) + sizeof(zStore.permSkip));
    if (crc != zStore.crc) {
        memset(&zStore, 0, sizeof(zStore));
    }
}

bool zones_save(void)
{
    if (!zLoaded)
        zones_init();
    zStore.magic = ZONES_MAGIC;
    zStore.version = ZONES_VERSION;
    zStore.reserved = 0;
    zStore.crc = chlist_crc32(zStore.zones,
                              sizeof(zStore.zones) + sizeof(zStore.permSkip));
    return zones_nvmWrite(&zStore, sizeof(zStore)) == 0;
}

uint8_t zones_count(void)
{
    if (!zLoaded)
        zones_init();
    return (uint8_t)zStore.count;
}

const char *zones_getName(uint8_t idx)
{
    if (!zLoaded)
        zones_init();
    if (idx >= zStore.count)
        return NULL;
    return zStore.zones[idx].name;
}

bool zones_setName(uint8_t idx, const char *name)
{
    if (!zLoaded)
        zones_init();
    if (idx >= zStore.count || !name || name[0] == '\0')
        return false;
    snprintf(zStore.zones[idx].name, ZONES_NAME_LEN + 1, "%s", name);
    return zones_save();
}

int zones_add(const char *name)
{
    if (!zLoaded)
        zones_init();
    if (zStore.count >= ZONES_MAX)
        return -1;
    uint8_t idx = (uint8_t)zStore.count;
    memset(&zStore.zones[idx], 0, sizeof(zoneRecord_t));
    if (name && name[0] != '\0')
        snprintf(zStore.zones[idx].name, ZONES_NAME_LEN + 1, "%s", name);
    else
        snprintf(zStore.zones[idx].name, ZONES_NAME_LEN + 1, "Zone %u",
                 (unsigned)(idx + 1U));
    zStore.count++;
    zones_save();
    return (int)idx;
}

bool zones_delete(uint8_t idx)
{
    if (!zLoaded)
        zones_init();
    if (idx >= zStore.count)
        return false;
    for (uint8_t i = idx; i + 1U < zStore.count; i++)
        zStore.zones[i] = zStore.zones[i + 1U];
    zStore.count--;
    memset(&zStore.zones[zStore.count], 0, sizeof(zoneRecord_t));
    return zones_save();
}

bool zones_hasChannel(uint8_t idx, uint16_t chIdx)
{
    if (!zLoaded)
        zones_init();
    if (idx >= zStore.count || chIdx >= ZONES_MAX_CHANNELS)
        return false;
    return (zStore.zones[idx].mask[chIdx >> 5] & (1UL << (chIdx & 31U))) != 0U;
}

void zones_toggleChannel(uint8_t idx, uint16_t chIdx)
{
    if (!zLoaded)
        zones_init();
    if (idx >= zStore.count || chIdx >= ZONES_MAX_CHANNELS)
        return;
    zStore.zones[idx].mask[chIdx >> 5] ^= (1UL << (chIdx & 31U));
    zones_save();
}

uint16_t zones_channelCount(uint8_t idx)
{
    if (!zLoaded)
        zones_init();
    if (idx >= zStore.count)
        return 0;
    uint16_t n = 0;
    for (size_t w = 0; w < ZONES_MASK_WORDS; w++)
        n += (uint16_t)__builtin_popcount(zStore.zones[idx].mask[w]);
    return n;
}

bool zones_isPermSkipped(uint16_t chIdx)
{
    if (!zLoaded)
        zones_init();
    if (chIdx >= ZONES_MAX_CHANNELS)
        return false;
    return (zStore.permSkip[chIdx >> 5] & (1UL << (chIdx & 31U))) != 0U;
}

void zones_setPermSkip(uint16_t chIdx, bool skip)
{
    if (!zLoaded)
        zones_init();
    if (chIdx >= ZONES_MAX_CHANNELS)
        return;
    if (skip)
        zStore.permSkip[chIdx >> 5] |= (1UL << (chIdx & 31U));
    else
        zStore.permSkip[chIdx >> 5] &= ~(1UL << (chIdx & 31U));
    zones_save();
}

void zones_clearPermSkip(void)
{
    if (!zLoaded)
        zones_init();
    memset(zStore.permSkip, 0, sizeof(zStore.permSkip));
    zones_save();
}

uint16_t zones_permSkipCount(void)
{
    if (!zLoaded)
        zones_init();
    uint16_t n = 0;
    for (size_t w = 0; w < ZONES_MASK_WORDS; w++)
        n += (uint16_t)__builtin_popcount(zStore.permSkip[w]);
    return n;
}
