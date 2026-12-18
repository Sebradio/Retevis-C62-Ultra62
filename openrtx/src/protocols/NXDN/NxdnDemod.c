/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <math.h>
#include <string.h>
#include "protocols/NXDN/NxdnDemod.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SPS NXDN_DEMOD_SPS
#define TAPS NXDN_DEMOD_RRC_TAPS
#define MASK (NXDN_DEMOD_RING - 1)
#define FSW NXDN_FSW_SYMBOLS
#define PERIOD (NXDN_FRAME_SYMBOLS * SPS)

/*
 * Sync search. The FSW is short (10 symbols): unlocked, a match must be
 * close, and the frame after it must have its own where expected for the
 * lock to hold (the link layer drops a lock whose frames do not decode)
 */
#define SEARCH_SCORE 0.92f    /* Correlation to start a candidate, unlocked */
#define SEARCH_RESIDUAL 0.22f /* RMS misfit / level, unlocked */
#define TRACK_SCORE 0.7f
#define TRACK_RESIDUAL 0.45f
#define PEAK_SAMPLES 10 /* Keep looking for a better peak this long */
#define WINDOW 6        /* Samples around the expected FSW, locked */

/* Bit reliability scale, as DMR's: 1/3 of the outer level gives 216 */
#define SOFT_SCALE 648.0f

static float rrc[TAPS];
static bool ready;

/* The FSW, -3 +1 -3 +3 -3 -3 +3 +3 -1 +3, in units of the outer level */
static const float fsw[FSW] = { -1.0f, 1.0f / 3, -1.0f, 1.0f,      -1.0f,
                                -1.0f, 1.0f,     1.0f,  -1.0f / 3, 1.0f };
static float fswMean, fswVar;

static void initTables(void)
{
    const double a = 0.2;

    if (ready)
        return;

    double sum = 0;
    for (int i = 0; i < TAPS; i++) {
        double t = (double)(i - TAPS / 2) / SPS;
        double h;
        if (fabs(t) < 1e-9) {
            h = 1.0 - a + 4.0 * a / M_PI;
        } else if (fabs(fabs(t) - 1.0 / (4.0 * a)) < 1e-9) {
            h = a / sqrt(2.0)
              * ((1.0 + 2.0 / M_PI) * sin(M_PI / (4.0 * a))
                 + (1.0 - 2.0 / M_PI) * cos(M_PI / (4.0 * a)));
        } else {
            h = (sin(M_PI * t * (1.0 - a))
                 + 4.0 * a * t * cos(M_PI * t * (1.0 + a)))
              / (M_PI * t * (1.0 - (4.0 * a * t) * (4.0 * a * t)));
        }
        rrc[i] = (float)h;
        sum += h;
    }
    for (int i = 0; i < TAPS; i++)
        rrc[i] = (float)(rrc[i] / sum);

    float m = 0;
    for (int j = 0; j < FSW; j++)
        m += fsw[j];
    fswMean = m / FSW;
    float v = 0;
    for (int j = 0; j < FSW; j++)
        v += (fsw[j] - fswMean) * (fsw[j] - fswMean);
    fswVar = v;

    ready = true;
}

static inline float at(const struct nxdnDemod *d, uint32_t i)
{
    return d->ring[i & MASK];
}

static inline bool after(uint32_t a, uint32_t b)
{
    return (int32_t)(a - b) > 0;
}

struct fit {
    float score;    /* Correlation, signed: < 0 inverted */
    float level;    /* Outer level, signed like score */
    float dc;
    float residual; /* RMS misfit / |level| */
};

/** Least squares fit of the FSW ending at sample end: y = dc + level * u */
static struct fit fitFsw(const struct nxdnDemod *d, uint32_t end)
{
    struct fit r = { 0, 0, 0, 1 };
    float y[FSW], sy = 0;

    for (int j = 0; j < FSW; j++) {
        y[j] = at(d, end - (uint32_t)((FSW - 1 - j) * SPS));
        sy += y[j];
    }
    float my = sy / FSW, syy = 0, suy = 0;
    for (int j = 0; j < FSW; j++) {
        float dy = y[j] - my;
        syy += dy * dy;
        suy += (fsw[j] - fswMean) * dy;
    }
    if (syy <= 0)
        return r;

    r.score = suy / sqrtf(syy * fswVar);
    r.level = suy / fswVar;
    r.dc = my - r.level * fswMean;
    float e = 0;
    for (int j = 0; j < FSW; j++) {
        float m = y[j] - (r.dc + r.level * fsw[j]);
        e += m * m;
    }
    r.residual = (r.level != 0) ? sqrtf(e / FSW) / fabsf(r.level) : 1;
    return r;
}

static uint8_t reliability(float distance)
{
    float r = distance * SOFT_SCALE;
    return (r >= 255.0f) ? 255 : (uint8_t)r;
}

/** Slice the frame whose FSW ends at d->syncAt, and hand it over */
static void emitFrame(struct nxdnDemod *d)
{
    struct nxdnFrame *f = &d->frame;
    float inv = d->inverted ? -1.0f : 1.0f;
    float err = 0;

    if (d->level <= 0)
        return;

    for (int k = 0; k < NXDN_FRAME_SYMBOLS; k++) {
        uint32_t i = d->syncAt + (uint32_t)((k - (FSW - 1)) * SPS);
        float v = inv * (at(d, i) - d->dc) / d->level;
        uint8_t sign = (v < 0) ? 1 : 0;
        uint8_t outer = (fabsf(v) > 2.0f / 3.0f) ? 1 : 0;
        float ideal = (outer ? 1.0f : 1.0f / 3.0f) * (sign ? -1.0f : 1.0f);

        /* 01 is +3, 00 +1, 10 -1, 11 -3: the sign, then outer or not */
        f->bits[2 * k] = sign;
        f->bits[2 * k + 1] = outer;
        f->soft[2 * k] = reliability(fabsf(v));
        f->soft[2 * k + 1] = reliability(fabsf(fabsf(v) - 2.0f / 3.0f));
        err += (v - ideal) * (v - ideal);
    }

    f->syncFound = d->syncFound;
    f->syncScore = d->syncFound ? d->syncScore : 0;
    f->level = d->level;
    f->dc = d->dc;
    f->error = sqrtf(err / NXDN_FRAME_SYMBOLS);
    f->index = d->frames++;

    if (d->onFrame != NULL)
        d->onFrame(d->user, f);
}

void nxdnDemod_init(struct nxdnDemod *d, nxdnDemodFrameFn onFrame, void *user)
{
    initTables();
    memset(d, 0, sizeof(*d));
    d->onFrame = onFrame;
    d->user = user;
}

void nxdnDemod_reset(struct nxdnDemod *d)
{
    nxdnDemodFrameFn fn = d->onFrame;
    void *user = d->user;
    bool inverted = d->inverted;
    bool rate96 = d->rate96;

    nxdnDemod_init(d, fn, user);
    d->inverted = inverted;
    d->rate96 = rate96;
}

void nxdnDemod_setRate96(struct nxdnDemod *d, bool rate96)
{
    d->rate96 = rate96;
}

bool nxdnDemod_locked(const struct nxdnDemod *d)
{
    return d->locked;
}

/** Unlocked: look for the FSW, either sign, at the newest sample */
static void search(struct nxdnDemod *d, uint32_t cur)
{
    if (cur < (uint32_t)(FSW * SPS + TAPS))
        return;

    struct fit f = fitFsw(d, cur);
    if (fabsf(f.score) >= SEARCH_SCORE && f.residual <= SEARCH_RESIDUAL) {
        if (!d->candidate) {
            d->candidate = true;
            d->candidateEnd = cur + PEAK_SAMPLES;
            d->peakLevel = 0;
        }
        /* The eye's centre: where the fitted level is highest */
        if (fabsf(f.level) > d->peakLevel) {
            d->peakLevel = fabsf(f.level);
            d->syncAt = cur;
            d->syncScore = fabsf(f.score);
            d->level = fabsf(f.level);
            d->dc = f.dc;
            d->inverted = (f.score < 0);
        }
    }

    if (d->candidate && !after(d->candidateEnd, cur)) {
        d->candidate = false;
        d->locked = true;
        d->syncFound = true;
        d->decided = true;
        d->missed = 0;
        d->frames = 0;
        d->peakLevel = 0;
    }
}

/** Locked: refine the timing at the expected FSW */
static void track(struct nxdnDemod *d, uint32_t cur)
{
    if (d->decided || after(d->syncAt - WINDOW, cur))
        return;

    struct fit f = fitFsw(d, cur);
    bool rightSign = (f.score < 0) == d->inverted;
    if (rightSign && fabsf(f.score) >= TRACK_SCORE
        && f.residual <= TRACK_RESIDUAL && fabsf(f.level) > d->peakLevel) {
        d->peakLevel = fabsf(f.level);
        d->peakScore = fabsf(f.score);
        d->peakDc = f.dc;
        d->peakAt = cur;
    }

    if (cur != d->syncAt + WINDOW)
        return;

    d->decided = true;
    if (d->peakLevel > 0) {
        d->syncAt = d->peakAt;
        d->syncFound = true;
        d->syncScore = d->peakScore;
        /* The level and DC smoothed a little: 10 symbols are few */
        d->level = 0.7f * d->peakLevel + 0.3f * d->level;
        d->dc = 0.7f * d->peakDc + 0.3f * d->dc;
        d->missed = 0;
    } else {
        d->syncFound = false;
        d->missed++;
    }
    d->peakLevel = 0;
    d->peakScore = 0;
}

void nxdnDemod_process(struct nxdnDemod *d, const int16_t *samples, unsigned n)
{
    unsigned maxMissed = d->rate96 ? (NXDN_DEMOD_MISSED * 2u) : NXDN_DEMOD_MISSED;

    for (unsigned s = 0; s < n; s++) {
        float x0;
        if (d->rate96) {
            /* NXDN96 (4800 sym/s): 48 kHz directly gives 10 samples/symbol */
            x0 = (float)samples[s];
        } else {
            /* NXDN48 (2400 sym/s): 2:1 average to 24 kHz = 10 samples/symbol */
            if (!d->havePending) {
                d->pending = (float)samples[s];
                d->havePending = true;
                continue;
            }
            d->havePending = false;
            x0 = 0.5f * (d->pending + (float)samples[s]);
        }

        d->in[d->inPos] = x0;
        d->in[d->inPos + TAPS] = x0;
        d->inPos = (d->inPos + 1) % TAPS;
        const float *x = &d->in[d->inPos];
        float y = 0;
        for (int i = 0; i < TAPS; i++)
            y += rrc[i] * x[i];

        uint32_t cur = d->n++;
        d->ring[cur & MASK] = y;

        if (!d->locked) {
            search(d, cur);
            if (!d->locked)
                continue;
        } else {
            track(d, cur);
        }

        uint32_t end = d->syncAt + (uint32_t)((NXDN_FRAME_SYMBOLS - FSW) * SPS);
        if (cur == end) {
            emitFrame(d);
            if (d->missed >= maxMissed) {
                d->locked = false;
                d->candidate = false;
            } else {
                d->syncAt += PERIOD;
                d->syncFound = false;
                d->decided = false;
            }
        }
    }
}
