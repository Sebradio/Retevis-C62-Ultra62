/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_TETRAPOL_H
#define OPMODE_TETRAPOL_H

#include "hwconfig.h"
#include "rtx/OpMode.hpp"
#include "core/audio_path.h"
#include "core/audio_stream.h"

#ifdef CONFIG_TETRAPOL

/**
 * Operating mode handler for TETRAPOL GMSK 8 kbps receive (CCH + TCH +
 * native RP-CELP clear voice + automatic CCH->TCH call following).
 */
class OpMode_TETRAPOL : public OpMode
{
public:
    OpMode_TETRAPOL();
    ~OpMode_TETRAPOL();

    void enable() override;
    void disable() override;
    void update(rtxStatus_t *const status, const bool newCfg) override;
    opmode getID() override { return OPMODE_TETRAPOL; }

private:
    void startSampling();
    void stopSampling();

    bool     startRx;
    pathId   rxPath;
    streamId rxStream;
    freq_t   homeFreq;
    freq_t   curFreq;
    bool     following;
    uint32_t settleSamples;
};

#endif /* CONFIG_TETRAPOL */

#endif /* OPMODE_TETRAPOL_H */
