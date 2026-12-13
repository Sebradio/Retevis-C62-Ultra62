/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_POCSAG_H
#define OPMODE_POCSAG_H

#include "core/audio_path.h"
#include "core/audio_stream.h"
#include "OpMode.hpp"

/**
 * POCSAG receive-only mode (512 / 1200 / 2400 baud 2-FSK).
 * Captures 48 kHz flat baseband samples via SOURCE_RTX -> SINK_MCU and feeds
 * them to protocols/POCSAG/Pocsag.h.
 */
class OpMode_POCSAG : public OpMode
{
public:
    OpMode_POCSAG();
    ~OpMode_POCSAG();

    virtual void enable() override;
    virtual void disable() override;
    virtual void update(rtxStatus_t *const status, const bool newCfg) override;

    virtual opmode getID() override
    {
        return OPMODE_POCSAG;
    }

    virtual bool rxSquelchOpen() override
    {
        return false;
    }

private:
    void startSampling();
    void stopSampling();

    bool     startRx;
    pathId   rxPath;
    streamId rxStream;
};

#endif /* OPMODE_POCSAG_H */
