/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "core/audio_stream.h"
#include <errno.h>

#define MAX_NUM_STREAMS 3
#define MAX_NUM_DEVICES 3

struct streamState
{
    const struct audioDevice *dev;
    struct streamCtx          ctx;
    pathId                    path;
};

static struct streamState streams[MAX_NUM_STREAMS] = {0};


/**
 * \internal
 * Verify if the path associated to a given stream is still open and, if path is
 * closed or suspended, terminate the stream.
 *
 * @param id: stream ID.
 * @return true if the path is valid.
 */
static bool validateStream(const streamId id)
{
    if((id < 0) || (id >= MAX_NUM_STREAMS))
        return false;

    uint8_t status = audioPath_getStatus(streams[id].path);
    if(status != PATH_OPEN)
    {
        // Path has been closed or suspended: terminate the stream and free it
        streams[id].dev->driver->terminate(&(streams[id].ctx));
        streams[id].path = 0;

        return false;
    }

    // Path is still open
    return true;
}

/**
 * \internal
 * Start an audio stream. In case of failure, the stream is freed.
 *
 * @param id: stream ID.
 * @return zero if the stream started, a negative error code otherwise.
 */
static int startStream(const streamId id)
{
    const struct audioDevice *dev = streams[id].dev;

    int ret = dev->driver->start(dev->instance, dev->config, &streams[id].ctx);
    if(ret < 0)
    {
        streams[id].ctx.running = 0;
        streams[id].path = 0;
    }

    return ret;
}

streamId audioStream_start(const pathId path, stream_sample_t * const buf,
                           const size_t length, const uint32_t sampleRate,
                           const uint8_t mode)
{
    // Check for invalid stream mode or invalid buffer handling mode
    if(((mode & 0xF0) == 0) || ((mode & 0x0F) == 0))
        return -EINVAL;

    pathInfo_t pathInfo = audioPath_getInfo(path);
    if(pathInfo.status != PATH_OPEN)
        return -EPERM;

    // Search for an audio device serving the correct output endpoint.
    const struct audioDevice *dev  = NULL;
    const struct audioDevice *devs = inputDevices;
    const uint8_t streamMode = (mode & 0xF0);
    const uint8_t bufMode = (mode & 0x0F);
    uint8_t endpoint = pathInfo.source;

    if(streamMode == STREAM_OUTPUT)
    {
        devs = outputDevices;
        endpoint = pathInfo.sink;
    }

    for(size_t i = 0; i < MAX_NUM_DEVICES; i++)
    {
        if(devs[i].endpoint == endpoint)
            dev = &devs[i];
    }

    // No audio device found
    if((dev == NULL) || (dev->driver == NULL))
        return -ENODEV;

    // Search for an empty audio stream slot
    streamId id = -1;
    for(size_t i = 0; i < MAX_NUM_STREAMS; i++)
    {
        // While searching, cleanup dead streams
        if(streams[i].path > 0)
        {
            if(audioPath_getStatus(streams[i].path) != PATH_OPEN)
            {
                streams[i].dev->driver->terminate(&(streams[i].ctx));
                streams[i].path = 0;
            }
        }

        // Empty stream found
        if((streams[i].path <= 0) && (streams[i].ctx.running == 0))
            id = i;
    }

    // No stream slots available
    if(id < 0)
        return -EBUSY;

    // Setup new stream and start it
    streams[id].path           = path;
    streams[id].dev            = dev;
    streams[id].ctx.buffer     = buf;
    streams[id].ctx.bufMode    = bufMode;
    streams[id].ctx.bufSize    = length;
    streams[id].ctx.sampleRate = sampleRate;

    // In circular mode, start immediately
    if(bufMode == BUF_CIRC_DOUBLE)
    {
        int ret = startStream(id);
        if(ret < 0)
            return ret;
    }

    return id;
}

void audioStream_stop(const streamId id)
{
    if((id < 0) || (id >= MAX_NUM_STREAMS))
        return;

    if(streams[id].path == 0)
        return;

    streams[id].dev->driver->stop(&(streams[id].ctx));
    streams[id].dev->driver->sync(&(streams[id].ctx), false);
    streams[id].path = 0;
}

void audioStream_terminate(const streamId id)
{
    if((id < 0) || (id >= MAX_NUM_STREAMS))
        return;

    if(streams[id].path == 0)
        return;

    streams[id].dev->driver->terminate(&(streams[id].ctx));
    streams[id].path = 0;
}

dataBlock_t inputStream_getData(streamId id)
{
    const struct audioDevice *dev = streams[id].dev;
    dataBlock_t block = {NULL, 0};
    int ret;

    if(validateStream(id) == false)
        return block;

    if(streams[id].ctx.bufMode == BUF_LINEAR)
    {
        ret = startStream(id);
        if(ret < 0)
        {
            streams[id].ctx.running = 0;
            streams[id].path = 0;
            return block;
        }
    }

    ret = dev->driver->sync(&(streams[id].ctx), false);
    if(ret < 0)
        return block;

    ret = dev->driver->data(&(streams[id].ctx), &block.data);
    if(ret < 0)
    {
        block.data = NULL;
        return block;
    }

    block.len = (size_t) ret;
    return block;
}

stream_sample_t *outputStream_getIdleBuffer(const streamId id)
{
    if(validateStream(id) == false)
        return NULL;

    stream_sample_t *buf;
    int ret = streams[id].dev->driver->data(&(streams[id].ctx), &buf);
    if(ret < 0)
        return NULL;

    return buf;
}

static uint8_t eqMode = 0;

void audioEq_setMode(uint8_t mode)
{
    eqMode = (uint8_t)(mode % 4u);
}

uint8_t audioEq_getMode(void)
{
    return eqMode;
}

static void audioEq_process(stream_sample_t *buf, size_t len)
{
    if (eqMode == 0 || buf == NULL || len == 0)
        return;

    /* Simple 1st-order IIR shelving/filtering in Q12 at 8 kHz:
     * low-pass state lp, previous sample prev */
    static int32_t lp1 = 0;
    static int32_t lp2 = 0;
    for (size_t i = 0; i < len; i++) {
        int32_t x = (int32_t)buf[i];
        int32_t y = x;
        if (eqMode == 1) {
            /* Voix claire: attenuate <300 Hz, boost mids/presence */
            lp1 += ((x - lp1) * 900) >> 12; /* ~300 Hz LPF */
            int32_t hp = x - lp1;
            y = hp + (hp >> 2);
        } else if (eqMode == 2) {
            /* Doux: gentle LPF ~2.6 kHz to tame metallic vocoder highs */
            lp2 += ((x - lp2) * 2800) >> 12;
            y = lp2;
        } else if (eqMode == 3) {
            /* Grave: boost <400 Hz, soften highs */
            lp1 += ((x - lp1) * 1100) >> 12;
            lp2 += ((x - lp2) * 2600) >> 12;
            y = lp2 + (lp1 >> 1);
        }
        if (y > 32767) y = 32767;
        else if (y < -32768) y = -32768;
        buf[i] = (stream_sample_t)y;
    }
}

bool outputStream_sync(const streamId id, const bool bufChanged)
{
    if(validateStream(id) == false)
        return false;

    if (bufChanged && streams[id].ctx.sampleRate == 8000 && eqMode != 0) {
        stream_sample_t *buf = NULL;
        if (streams[id].dev->driver->data(&(streams[id].ctx), &buf) >= 0 && buf != NULL) {
            size_t len = (streams[id].ctx.bufMode == BUF_CIRC_DOUBLE)
                             ? (streams[id].ctx.bufSize / 2)
                             : streams[id].ctx.bufSize;
            audioEq_process(buf, len);
        }
    }

    int ret = streams[id].dev->driver->sync(&(streams[id].ctx), bufChanged);
    if(ret < 0)
        return false;

    return true;
}
