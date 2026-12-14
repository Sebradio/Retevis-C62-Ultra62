/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_ZONES_H
#define OPENRTX_ZONES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZONES_MAX          16U
#define ZONES_MAX_CHANNELS 1024U
#define ZONES_NAME_LEN     12U
#define ZONES_MASK_WORDS   (ZONES_MAX_CHANNELS / 32U)

typedef struct
{
    char     name[ZONES_NAME_LEN + 1];
    uint8_t  pad[3];
    uint32_t mask[ZONES_MASK_WORDS];
}
zoneRecord_t;

void zones_init(void);
bool zones_save(void);
uint8_t zones_count(void);
const char *zones_getName(uint8_t idx);
bool zones_setName(uint8_t idx, const char *name);
int zones_add(const char *name);
bool zones_delete(uint8_t idx);
bool zones_hasChannel(uint8_t idx, uint16_t chIdx);
void zones_toggleChannel(uint8_t idx, uint16_t chIdx);
uint16_t zones_channelCount(uint8_t idx);

bool zones_isPermSkipped(uint16_t chIdx);
void zones_setPermSkip(uint16_t chIdx, bool skip);
void zones_clearPermSkip(void);
uint16_t zones_permSkipCount(void);

/* Platform flash hooks (implemented in nvmem_c62.c) */
int zones_nvmRead(void *buf, size_t len);
int zones_nvmWrite(const void *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_ZONES_H */
