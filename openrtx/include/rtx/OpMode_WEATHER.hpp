/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPMODE_WEATHER_HPP
#define OPMODE_WEATHER_HPP

#include "rtx/OpMode.hpp"
#include "interfaces/audio.h"
#include "core/audio_path.h"
#include "core/audio_stream.h"

class OpMode_WEATHER : public OpMode
{
public:
    OpMode_WEATHER();
    ~OpMode_WEATHER();

    void enable() override;
    void disable() override;
    void update(rtxStatus_t *const status, const bool newCfg) override;

    bool rxSquelchOpen() override { return false; }

private:
    void startSampling();
    void stopSampling();

    pathId   rxPath;
    streamId rxStream;
    bool     sampling;
};

#endif /* OPMODE_WEATHER_HPP */
