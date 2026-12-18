/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <interfaces/nvmem.h>

#include <hwconfig.h>
#include <interfaces/nvmem.h>
#include <interfaces/platform.h>
#include <interfaces/radio.h>
#include <interfaces/delays.h>
#include <core/utils.h>
#include <core/state.h>

#include <algorithm>
#include <string>

#include "drivers/baseband/BK4819.h"
#ifdef CONFIG_BCAST_FM
#include "drivers/I2C/i2c_bitbang.h"
#endif
#ifdef CONFIG_APRS
#include "core/aprs.h"
#endif
#include "radioUtils.h"
#ifdef C62_BASEBAND_DUMP
#include "../audio/baseband_dump_c62.h"
#endif

#include <zephyr/drivers/pwm.h>
#include <zephyr/kernel.h>

/**
 * Set TX power using PWM on pin A03
 * PWM Period: 1000us (1kHz), adjustable duty cycle for power level
 *
 * @param power_percent: 0-100 (0 = min power, 100 = max power)
 */
static void set_tx_power(uint8_t power_percent)
{
    //TODO: Check if this works... May need to adjust mapping of
    // power_percent to duty cycle based on actual power output
    // vs duty cycle curve of the PA, and also consider frequency
    // dependence of PA efficiency

    // Calculate duty cycle (1000us period = 1kHz)
    uint32_t period_us = 1000; // 1kHz PWM frequency
    uint32_t pulse_us = (period_us * power_percent) / 100;

    int ret = pwm_set_dt(&pwm_rf_apc, PWM_USEC(period_us), PWM_USEC(pulse_us));

    if (ret < 0) {
        printk("Failed to set TX power PWM: %d\n", ret);
    }
}

static const rtxStatus_t
    *config; // Pointer to data structure with radio configuration

static volatile enum opstatus radioStatus; // Current operating status
static volatile enum opmode radioMode;     // Current operating mode
static bool rxVhf;                // RX on the VHF LNA, else UHF
static bool tx1750Active;         // 1750 Hz tone burst active in FM TX
static freq_t txLastFreq;         // TX parameters active in FM TX
static uint32_t txLastPower;
static uint8_t txLastBw;
static uint8_t txLastToneEn;
static uint16_t txLastTone;

/**
 * Convert a tone frequency in Hz to a BK4819 REG_71/REG_72 control word
 * for the C62's 26 MHz XTAL (freq * 10.32444, rounded).
 */
static uint16_t bk4819ToneWord(uint16_t hz)
{
    return (uint16_t)(((uint32_t)hz * 1032444u + 50000u) / 100000u);
}

static void unmuteAfTx(void)
{
    uint16_t r50 = BK4819_readReg(&c62_bk4819, BK4819_REG_50);
    if (r50 & 0x8000u)
        BK4819_writeReg(&c62_bk4819, BK4819_REG_50, (uint16_t)(r50 & ~0x8000u));
}

static void writeTxTone(uint16_t hz)
{
    if (hz == 0) {
        BK4819_writeReg(&c62_bk4819, BK4819_REG_70, 0);
        return;
    }

    /* Ensure AF TX path is unmuted (REG_50<15> = 0) and program TONE1 */
    unmuteAfTx();
    BK4819_writeReg(&c62_bk4819, BK4819_REG_71, bk4819ToneWord(hz));
    BK4819_writeReg(&c62_bk4819, BK4819_REG_70,
                    BK4819_REG_70_MASK_ENABLE_TONE1
                        | (66u << BK4819_REG_70_SHIFT_TONE1_TUNING_GAIN));
}

/**
 * Enable or disable the 1750 Hz repeater tone burst while in FM TX.
 * Mutes the mic ADC via REG_30<2> while keeping REG_50<15> (AF TX mute) clear.
 */
static void setTx1750(bool enable)
{
    tx1750Active = enable;
    uint16_t r30 = BK4819_readReg(&c62_bk4819, BK4819_REG_30);
    if (enable) {
        BK4819_writeReg(&c62_bk4819, BK4819_REG_30,
                        r30 & ~BK4819_REG30_MIC_ADC_ENABLE);
        writeTxTone(1750);
    } else {
        writeTxTone(0);
        BK4819_writeReg(&c62_bk4819, BK4819_REG_30,
                        r30 | BK4819_REG30_MIC_ADC_ENABLE);
    }
}

/*
 * Fine RX tuning offset, Hz, added to the channel frequency: for tests and
 * a frequency correction loop. See c62_setRxOffset().
 */
static volatile int32_t rxOffset;

/**
 * @return true if the frequency is received through the VHF LNA.
 */
static bool vhfLna(uint32_t freq)
{
    return freq < 174000000;
}

/*
 * BK4819 REG_43 for M17 RX, written whole (see the V3 register list):
 *   <14:12> RF filter bandwidth, 7 = 4.5 kHz (the widest)
 *   <11:9>  RF filter bandwidth used when the signal is weak, same table.
 *           Leaving it narrower than <14:12> makes the chip narrow the
 *           channel filter at low SNR, so set it to the same value.
 *   <8:6>   AF TX LPF2, TX only
 *   <5:4>   BW mode: 0 = 12.5 kHz, 1 = 6.25 kHz, 2 = 25 kHz. <5> doubles
 *           the RF filter bandwidths and the IF (REG_3D).
 *   <3>     undocumented, 1 in every known firmware
 *   <2>     +6 dB after FM demodulation
 *
 * 0x7808: 4.5 kHz / weak 3.75 kHz, 12.5 kHz mode (M17 default)
 * 0x7828: 4.5 kHz / weak 3.75 kHz, 25 kHz mode (doubled)
 * 0x7e28: 4.5 kHz / weak 4.5 kHz,  25 kHz mode (widest documented setting)
 */
#ifdef C62_WIDE_RX
#define C62_M17_RX_REG43 0x7e28
#else
#define C62_M17_RX_REG43 0x7808
#endif

/* Read by the baseband dump: the REG_43 value currently in use for RX */
extern "C" {
volatile uint16_t c62_rx_reg43 = C62_M17_RX_REG43;
}

#ifdef C62_REG43_SWEEP
/*
 * Cycle REG_43 through these values in M17 RX, C62_REG43_SWEEP_MS each, to
 * measure them with a fixed test signal. Each dump packet carries the value
 * in use. The last three have undocumented bits set. The sweep clock only
 * runs while the dump records, so with the default dwell one 10.4 s burst
 * covers all seven values.
 */
static const uint16_t reg43Sweep[] = {
    0x7808, // M17 default, 12.5 kHz
    0x7828, // 25 kHz, weak-signal filter 3.75 kHz
    0x7e28, // 25 kHz, weak-signal filter 4.5 kHz
    0x7e2c, // as above, +6 dB after demodulation
    0x7e38, // BW mode 3 (undocumented)
    0x7e20, // bit 3 cleared (undocumented)
    0xfe28, // bit 15 set (undocumented)
};
#ifndef C62_REG43_SWEEP_MS
#define C62_REG43_SWEEP_MS 1400
#endif
static size_t reg43SweepIndex;
static int64_t reg43SweepLast;    // Uptime at the previous check
static int64_t reg43SweepElapsed; // Recorded time on the current value
static bool reg43SweepStarted;
#endif

/*
 * C62 BK4819 fields for M17, on top of bk4819_setFlatAudio(): RX and TX
 * values, and the bits that keep their FM value in TX. M17 RX uses AF bypass,
 * REG_47 bit 1 and RX gain2 0x3f, see
 * https://wiki.m17foundation.org/index.php?title=A36Plus
 * The FM values are saved when entering M17 and restored when leaving.
 */
static const struct {
    bk4819_reg_t reg;
    uint16_t mask;
    uint16_t rx;
    uint16_t tx;
    uint16_t txFm;
} m17Fields[] = {
    // TX deviation on, raw value 0x582 (not Hz) for the TX DAC gain in
    // hwconfig.h
    { BK4819_REG_40, 0x1fff, 0x1582, 0x1582, 0x0000 },
    // TX: 4.5 kHz RF / 3.75 kHz weak-signal filter, 12.5 kHz channel.
    // RX: overwritten with c62_rx_reg43 by applyM17Fields()
    { BK4819_REG_43, 0xffff, 0x7808, 0x7808, 0x0000 },
    { BK4819_REG_47, 0x0002, 0x0002, 0x0000, 0x0002 }, // Bit 1
    // RX gain1 -6 dB, RX gain2 0x3f
    { BK4819_REG_48, 0x0ff0, 0x07f0, 0x0400, 0x03f0 },
    { BK4819_REG_7D, 0x001f, 0x0000, 0x0000, 0x0000 }, // Minimum mic gain
    { BK4819_REG_7E, 0x8000, 0x0000, 0x8000, 0x0000 }, // AGC fix mode in TX
};

static uint16_t fmFields[ARRAY_SIZE(m17Fields)];
static bool flatFieldsApplied;

/**
 * Digital modes receive through the flat, wide M17 audio path: M17,
 * TETRA, DMR, NXDN, P25, YSF and D-STAR.
 */
static bool flatMode(enum opmode mode)
{
    return (mode == OPMODE_M17) || (mode == OPMODE_TETRA)
        || (mode == OPMODE_DMR) || (mode == OPMODE_NXDN)
        || (mode == OPMODE_P25) || (mode == OPMODE_YSF)
        || (mode == OPMODE_DSTAR) || (mode == OPMODE_POCSAG)
        || (mode == OPMODE_TETRAPOL);
}

/**
 * APRS receives with FM audio but transmits its AFSK through the M17 TX
 * path: no TX audio AGC (REG_4B), pre-emphasis or speech filters, so the
 * deviation follows the sample level alone, on M17's calibration.
 */
static bool flatTx(enum opmode mode)
{
    return flatMode(mode) || (mode == OPMODE_APRS);
}

static bool     tpGainSaved;
static bool     tpGainActive;
static uint16_t tpSavedR13;
static uint16_t tpSavedR14;
static uint16_t tpSavedR7E;
static uint8_t  tpRfGainMode; /* 0=Auto, 1=Auto+6dB, 2=Fixe Max, 3=Fixe+6dB, 4=Fixe 0dB, 5=Fixe-12dB */

static void applyTetrapolRfGain(void)
{
    if (!tpGainSaved) {
        tpSavedR13  = BK4819_readReg(&c62_bk4819, BK4819_REG_13);
        tpSavedR14  = BK4819_readReg(&c62_bk4819, BK4819_REG_14);
        tpSavedR7E  = BK4819_readReg(&c62_bk4819, BK4819_REG_7E);
        tpGainSaved = true;
    }
    uint16_t r7e = BK4819_readReg(&c62_bk4819, BK4819_REG_7E);
    switch (tpRfGainMode) {
        case 1: /* Auto +6dB (boosted AGC ceiling) */
            BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, r7e & ~0x8000u);
            BK4819_writeReg(&c62_bk4819, BK4819_REG_13, 0x03FFu);
            BK4819_writeReg(&c62_bk4819, BK4819_REG_14, 0x03BEu);
            tpGainActive = true;
            break;
        case 2: /* Fixe Max (full LNA_S + LNA + MIX + PGA) */
            BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, (r7e & ~0xF000u) | 0xB000u);
            BK4819_writeReg(&c62_bk4819, BK4819_REG_13, 0x03FFu);
            tpGainActive = true;
            break;
        case 3: /* Fixe +6dB */
            BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, (r7e & ~0xF000u) | 0xB000u);
            BK4819_writeReg(&c62_bk4819, BK4819_REG_13, 0x03BEu);
            tpGainActive = true;
            break;
        case 4: /* Fixe 0dB */
            BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, (r7e & ~0xF000u) | 0xB000u);
            BK4819_writeReg(&c62_bk4819, BK4819_REG_13, 0x02BAu);
            tpGainActive = true;
            break;
        case 5: /* Fixe -12dB */
            BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, (r7e & ~0xF000u) | 0xB000u);
            BK4819_writeReg(&c62_bk4819, BK4819_REG_13, 0x0198u);
            tpGainActive = true;
            break;
        case 0:
        default: /* Auto (stock BK4819 AGC) */
            if (tpGainActive) {
                BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, (r7e & ~0xF000u) | (tpSavedR7E & 0xF000u));
                BK4819_writeReg(&c62_bk4819, BK4819_REG_13, tpSavedR13);
                BK4819_writeReg(&c62_bk4819, BK4819_REG_14, tpSavedR14);
                tpGainActive = false;
            }
            break;
    }
}

static void restoreTetrapolRfGain(void)
{
    if (!tpGainActive || !tpGainSaved)
        return;
    uint16_t r7e = BK4819_readReg(&c62_bk4819, BK4819_REG_7E);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, (r7e & ~0xF000u) | (tpSavedR7E & 0xF000u));
    BK4819_writeReg(&c62_bk4819, BK4819_REG_13, tpSavedR13);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_14, tpSavedR14);
    tpGainActive = false;
}

uint8_t radio_tetrapolRfGainGet(void)
{
    return tpRfGainMode;
}

void radio_tetrapolRfGainSet(uint8_t mode)
{
    tpRfGainMode = (uint8_t)(mode % 6u);
#ifdef CONFIG_TETRAPOL
    if (radioMode == OPMODE_TETRAPOL && radioStatus == RX)
        applyTetrapolRfGain();
#endif
}

/* The BK4819 GPIOs to control the C62 LNA and PA */
enum {
    GPIO_VHF_RX_LNA = 0,
    GPIO_UHF_RX_LNA,
    GPIO_VHF_TX_PA,
    GPIO_UHF_TX_PA,
    GPIO_ALC_TX_LED
};

/* FM RX front-end attenuator / external LNA control (for VHF band noise / overload) */
static bool     fmAttenSaved;
static bool     fmAttenActive;
static uint16_t fmSavedR13;
static uint16_t fmSavedR7E;
static uint8_t  fmRfAttenMode; /* 0=Off, 1=-6dB, 2=-12dB, 3=-24dB, 4=LNA Off, 5=LNA-12dB */

static void applyFmRfAtten(void)
{
    if (!fmAttenSaved) {
        fmSavedR13   = BK4819_readReg(&c62_bk4819, BK4819_REG_13);
        fmSavedR7E   = BK4819_readReg(&c62_bk4819, BK4819_REG_7E);
        fmAttenSaved = true;
    }
    bool lnaOff = (fmRfAttenMode == 4u || fmRfAttenMode == 5u);
    if (lnaOff) {
        gpioDev_clear(&c62_bk4819_gpio, GPIO_VHF_RX_LNA);
        gpioDev_clear(&c62_bk4819_gpio, GPIO_UHF_RX_LNA);
    } else if (rxVhf) {
        gpioDev_clear(&c62_bk4819_gpio, GPIO_UHF_RX_LNA);
        gpioDev_set(&c62_bk4819_gpio, GPIO_VHF_RX_LNA);
    } else {
        gpioDev_clear(&c62_bk4819_gpio, GPIO_VHF_RX_LNA);
        gpioDev_set(&c62_bk4819_gpio, GPIO_UHF_RX_LNA);
    }

    uint16_t r7e = BK4819_readReg(&c62_bk4819, BK4819_REG_7E);
    switch (fmRfAttenMode) {
        case 1: /* -6 dB fixed */
            BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, (r7e & ~0xF000u) | 0xB000u);
            BK4819_writeReg(&c62_bk4819, BK4819_REG_13, 0x02BAu);
            fmAttenActive = true;
            break;
        case 2: /* -12 dB fixed */
        case 5: /* LNA Off + -12 dB fixed */
            BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, (r7e & ~0xF000u) | 0xB000u);
            BK4819_writeReg(&c62_bk4819, BK4819_REG_13, 0x0198u);
            fmAttenActive = true;
            break;
        case 3: /* -24 dB fixed */
            BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, (r7e & ~0xF000u) | 0xB000u);
            BK4819_writeReg(&c62_bk4819, BK4819_REG_13, 0x0054u);
            fmAttenActive = true;
            break;
        case 4: /* LNA Off, BK4819 Auto AGC */
            BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, (r7e & ~0xF000u) | (fmSavedR7E & 0xF000u));
            BK4819_writeReg(&c62_bk4819, BK4819_REG_13, fmSavedR13);
            fmAttenActive = true;
            break;
        case 0:
        default: /* Off: stock LNA ON + Auto AGC */
            if (fmAttenActive) {
                BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, (r7e & ~0xF000u) | (fmSavedR7E & 0xF000u));
                BK4819_writeReg(&c62_bk4819, BK4819_REG_13, fmSavedR13);
                fmAttenActive = false;
            }
            break;
    }
}

static void restoreFmRfAtten(void)
{
    if (!fmAttenActive || !fmAttenSaved)
        return;
    uint16_t r7e = BK4819_readReg(&c62_bk4819, BK4819_REG_7E);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, (r7e & ~0xF000u) | (fmSavedR7E & 0xF000u));
    BK4819_writeReg(&c62_bk4819, BK4819_REG_13, fmSavedR13);
    fmAttenActive = false;
}

uint8_t radio_fmRfAttenGet(void)
{
    return fmRfAttenMode;
}

void radio_fmRfAttenSet(uint8_t mode)
{
    fmRfAttenMode = (uint8_t)(mode % 6u);
    if (radioMode == OPMODE_FM && radioStatus == RX)
        applyFmRfAtten();
}

/**
 * Restore the FM values saved by radio_setOpmode() and turn flat audio off.
 */
static void restoreFmFields()
{
    restoreTetrapolRfGain();
    if (!flatFieldsApplied)
        return;
    for (size_t i = 0; i < ARRAY_SIZE(m17Fields); i++) {
        const auto &field = m17Fields[i];
        uint16_t value = BK4819_readReg(&c62_bk4819, field.reg);
        BK4819_writeReg(&c62_bk4819, field.reg,
                        (value & ~field.mask) | fmFields[i]);
    }
    bk4819_setFlatAudio(&c62_bk4819, false);
    flatFieldsApplied = false;
}

/**
 * Apply the M17 audio settings for receiving or transmitting.
 *
 * @param transmit: true for TX, false for RX.
 */
static void applyM17Fields(bool transmit)
{
    flatFieldsApplied = true;
    bk4819_setFlatAudio(&c62_bk4819, true);

    for (size_t i = 0; i < ARRAY_SIZE(m17Fields); i++) {
        const auto &field = m17Fields[i];
        uint16_t value = BK4819_readReg(&c62_bk4819, field.reg) & ~field.mask;
        value |= transmit ? field.tx | (fmFields[i] & field.txFm) : field.rx;
        BK4819_writeReg(&c62_bk4819, field.reg, value);
    }

    if (transmit) {
        int8_t trim = state.settings.digTxDevTrim;
        if (trim < -20) trim = -20;
        if (trim > 20)  trim = 20;
        if (trim != 0) {
            int32_t dev = ((int32_t)0x582 * (100 + (int32_t)trim)) / 100;
            if (dev < 0x100) dev = 0x100;
            if (dev > 0x0FFF) dev = 0x0FFF;
            BK4819_writeReg(&c62_bk4819, BK4819_REG_40,
                            (uint16_t)(0x1000u | (uint16_t)dev));
        }
    } else {
        uint16_t r43 = c62_rx_reg43;
#ifdef CONFIG_TETRAPOL
        /* 12.5 kHz narrow RF filter (3.75 kHz / 3.0 kHz weak) for 10 kHz GMSK 8k */
        if (radioMode == OPMODE_TETRAPOL)
            r43 = 0x5808u;
#endif
        BK4819_writeReg(&c62_bk4819, BK4819_REG_43, r43);
    }

#ifdef C62_TETRA_IF_DC_FILTER
    /*
     * TETRA receive: re-enable the RX IF DC filter (REG_7E<2:0>, default
     * 0b110) that the flat audio mode bypasses. With it off, the IF DC
     * offset of this low-IF receiver reaches the demodulator as a tone at
     * the IF (16.9 kHz in 25 kHz mode), one-sided: it distorts the +3pi/4
     * symbols much more than the -3pi/4 ones. The wanted signal is centred
     * on the IF, so filtering DC at the IF input does not touch it.
     */
    if (!transmit && (radioMode == OPMODE_TETRA
#ifdef CONFIG_TETRAPOL
                      || radioMode == OPMODE_TETRAPOL
#endif
                      )) {
        uint16_t value = BK4819_readReg(&c62_bk4819, BK4819_REG_7E);
        BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, (value & ~0x0007) | 0x0006);
    }
#endif
#ifdef CONFIG_TETRAPOL
    if (!transmit && radioMode == OPMODE_TETRAPOL)
        applyTetrapolRfGain();
    else
        restoreTetrapolRfGain();
#endif
}

void radio_init(const rtxStatus_t *rtxState)
{
    config = rtxState;
    radioStatus = OFF;
    radioMode = OPMODE_FM;
    flatFieldsApplied = false;

    BK4819_SetAF(&c62_bk4819, 0);

#ifdef CONFIG_BCAST_FM
    /* The BK1080's bit-banged bus, chip powered off until the FM radio */
    i2cBitbang_init(c62_bk1080.i2c);
    gpioPin_setMode(&c62_bk1080.pwr, OUTPUT);
    gpioPin_set(&c62_bk1080.pwr);
#endif

    gpioDev_setMode(&c62_bk4819_gpio, GPIO_VHF_RX_LNA, OUTPUT_ACTIVE_LOW);
    gpioDev_setMode(&c62_bk4819_gpio, GPIO_UHF_RX_LNA, OUTPUT_ACTIVE_LOW);
    gpioDev_setMode(&c62_bk4819_gpio, GPIO_VHF_TX_PA, OUTPUT);
    gpioDev_setMode(&c62_bk4819_gpio, GPIO_UHF_TX_PA, OUTPUT);
    gpioDev_setMode(&c62_bk4819_gpio, GPIO_ALC_TX_LED, OUTPUT);
}

void radio_terminate()
{
}

void radio_tuneVcxo(const int16_t vhfOffset, const int16_t uhfOffset)
{
    (void)vhfOffset;
    (void)uhfOffset;
}

void radio_setOpmode(const enum opmode mode)
{
    if (mode == radioMode)
        return;

    // Ensure RTX and AF output are off before changing mode registers
    radio_disableRtx();
    radio_disableAfOutput();

    if (flatMode(radioMode) || flatFieldsApplied)
        restoreFmFields();

    // Save the FM values; radio_enableRx/Tx() apply the M17 ones
    if (flatTx(mode)) {
        for (size_t i = 0; i < ARRAY_SIZE(m17Fields); i++) {
            const auto &field = m17Fields[i];
            fmFields[i] = BK4819_readReg(&c62_bk4819, field.reg) & field.mask;
        }
    }

    radioMode = mode;
}

/**
 * Set the CTCSS/DCS generator and detector for a tone of the rtx
 * configuration: a CTCSS frequency in tenths of Hz, or a DCS code
 * (RTX_TONE_DCS, core/cps.h).
 *
 * @param tone: the tone.
 * @param transmit: for transmitting, else for receiving.
 */
static void setTone(uint16_t tone, bool transmit)
{
#ifdef CONFIG_DCS
    if (tone & RTX_TONE_DCS) {
        uint32_t cw = dcsCodeWord(tone & 0x1ff, (tone & RTX_TONE_DCS_INV) != 0);
        /*
         * CDCSS (mode bit 10 clear), 23-bit code (bit 11 clear), the codeword
         * as given (an inverted code is
         * already inverted), no auto bandwidth, TX gain 51; REG_07 2775 is
         * the 134.4 bit/s clock; REG_08 takes the codeword's low then
         * high 12 bits
         */
        BK4819_writeReg(&c62_bk4819, BK4819_REG_51,
                        BK4819_REG51_TX_CTCDSS_ENABLE
                            | BK4819_REG51_CTCDCSS_TX_GAIN1T(
                                BK4819_CTCDCSS_TX_GAIN1));
        BK4819_writeReg(&c62_bk4819, BK4819_REG_07, 2775);
        BK4819_writeReg(&c62_bk4819, BK4819_REG_08, cw & 0xfff);
        BK4819_writeReg(&c62_bk4819, BK4819_REG_08,
                        0x8000 | ((cw >> 12) & 0xfff));
        return;
    }
#endif
    if (transmit)
        bk4819_enable_tx_ctcss(&c62_bk4819, tone);
    else
        bk4819_enable_rx_ctcss(&c62_bk4819, tone);
}

bool radio_checkRxDigitalSquelch()
{
#ifdef CONFIG_DCS
    /*
     * DCS: the code programmed, received as it is (REG_0C bit 14) or
     * inverted (bit 15). Both open the squelch: the discriminator's
     * polarity decides which one a code arrives as.
     */
    if (config != NULL && config->rxToneEn && (config->rxTone & RTX_TONE_DCS))
        return (BK4819_readReg(&c62_bk4819, BK4819_REG_0C)
                & (BK4819_FLAG_CDCSS_PCR | BK4819_FLAG_CDCSS_PNR))
            != 0;
#endif
    return bk4819_get_ctcss(&c62_bk4819);
}

/*
 * AM aviation & 433 MHz receiver register save/restore (F4HWN BK4819 profile):
 * REG_43 = 0x4858 (8.33 kHz AM filter), REG_49 = 0x1920 + REG_14 = 0x0000
 * (fast hardware Auto-AGC calibrated for AM), REG_73<4> = 1 (AFC off),
 * REG_48 = 0xB3CF (max AF DAC gain), REG_28<8> = 1 (RX noise gate).
 */
static bool     amActive;
static bool     amSaved;
static uint16_t amSavedR13;
static uint16_t amSavedR14;
static uint16_t amSavedR28;
static uint16_t amSavedR31;
static uint16_t amSavedR49;
static uint16_t amSavedR4A;
static uint16_t amSavedR73;
static uint16_t amSavedR7E;

/*
 * Validated AM Aviation profile (locked):
 *   RF Filter: 8.33k default (adjustable 6.25k/8.33k/12.5k/18k/25k)
 *   AGC: AutoRap (REG_49 = 0x1920, REG_14 = 0x0000, REG_7E<15> = 0)
 *   RF Gain: -6 dB (REG_13 = 0x02BA)
 *   Demod: AM Doux (REG_4A = 0x5040, REG_47 = 0x6740)
 *   AF Gain: EC (REG_48 = 0xB3EC)
 *   AF Filter: 300-3k (REG_2B RX bits cleared)
 *   AFC: Off (REG_73<4> = 1), Noise gate: On (REG_28<8> = 1), Compander: Off
 */
static struct radioAmTune amTune = {
    1, /* rfFilter: 8.33k (user-adjustable) */
    0, /* agcMode: AutoRap (locked) */
    3, /* rfGain: -6dB 0x02BA (locked) */
    2, /* demodMode: AM Doux 0x5040 (locked) */
    6, /* afGain: EC 0xB3EC (locked) */
    0, /* afFilter: 300-3k (locked) */
    0, /* afcOff: AFC Off (locked) */
    1, /* noiseGate: On (locked) */
    0, /* compander: Off (locked) */
};

struct radioAmTune *radio_amTuneGet(void)
{
    return &amTune;
}

static void applyAmRegs(void)
{
    static const uint16_t rfFiltTbl[5] = { 0x4858u, 0x4858u, 0x4008u, 0x4028u, 0x7E28u };
    uint8_t rf = amTune.rfFilter < 5 ? amTune.rfFilter : 1;

    /* AFC Off (REG_73<4> = 1) */
    BK4819_writeReg(&c62_bk4819, BK4819_REG_73, amSavedR73 | 0x0010u);
    /* AM Doux demod threshold (REG_4A = 0x5040) */
    BK4819_writeReg(&c62_bk4819, BK4819_REG_4A, 0x5040u);
    /* AutoRap AGC (REG_7E<15> = 0, REG_13 = -6dB, REG_14 = 0, REG_49 = 0x1920) */
    BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, amSavedR7E & ~0x8000u);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_13, 0x02BAu);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_14, 0x0000u);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_49, 0x1920u);
    /* Adjustable RF filter bandwidth (default 8.33 kHz = 0x4858) */
    BK4819_writeReg(&c62_bk4819, BK4819_REG_43, rfFiltTbl[rf]);
    /* AF filter: 300-3k voice bandpass */
    uint16_t r2b = BK4819_readReg(&c62_bk4819, BK4819_REG_2B) & ~0x0707u;
    BK4819_writeReg(&c62_bk4819, BK4819_REG_2B, r2b);
    /* AF Gain: EC (0xB3EC) */
    BK4819_writeReg(&c62_bk4819, BK4819_REG_48, 0xB3ECu);
    /* Noise gate: On (REG_28<8> = 1) */
    BK4819_writeReg(&c62_bk4819, BK4819_REG_28, amSavedR28 | 0x0100u);
    /* Compander: Off (REG_31<3> = 0) */
    BK4819_writeReg(&c62_bk4819, BK4819_REG_31, amSavedR31 & ~0x0008u);
}

void radio_amTuneApply(void)
{
    if (radioMode != OPMODE_AM || radioStatus != RX)
        return;
    applyAmRegs();
}

static void restoreAmFields()
{
    if (!amActive)
        return;
    BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, amSavedR7E);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_73, amSavedR73);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_4A, amSavedR4A);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_49, amSavedR49);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_31, amSavedR31);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_28, amSavedR28);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_14, amSavedR14);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_13, amSavedR13);
    amActive = false;
}

void radio_enableAfOutput()
{
    if (flatMode(radioMode))
        BK4819_SetAF(&c62_bk4819, BK4819_AF_TYPE_BYPASS);
    else if (radioMode == OPMODE_AM && amTune.demodMode != 3)
        BK4819_writeReg(&c62_bk4819, BK4819_REG_47, 0x6740u);
    else
        bk4819_set_modulation(&c62_bk4819, true);
}

void radio_disableAfOutput()
{
    BK4819_SetAF(&c62_bk4819, 0);
}

void radio_enableRx()
{
    gpioDev_clear(&c62_bk4819_gpio, GPIO_VHF_RX_LNA);
    gpioDev_clear(&c62_bk4819_gpio, GPIO_UHF_RX_LNA);
    gpioDev_clear(&c62_bk4819_gpio, GPIO_VHF_TX_PA);
    gpioDev_clear(&c62_bk4819_gpio, GPIO_UHF_TX_PA);
    gpioDev_clear(&c62_bk4819_gpio, GPIO_ALC_TX_LED);

    //Before enable RX path delay to allow hardware to settle
    delayMs(5);

    rxVhf = vhfLna(config->rxFrequency);
    if (rxVhf) {
        gpioDev_set(&c62_bk4819_gpio, GPIO_VHF_RX_LNA);
    } else {
        gpioDev_set(&c62_bk4819_gpio, GPIO_UHF_RX_LNA);
    }

    bk4819_set_freq(&c62_bk4819, config->rxFrequency + rxOffset);

    if (flatMode(radioMode)) {
        restoreAmFields();
        restoreFmRfAtten();
        applyM17Fields(false);
    } else {
        if (flatFieldsApplied)
            restoreFmFields();
        uint16_t r2b = BK4819_readReg(&c62_bk4819, BK4819_REG_2B);
        if (radioMode == OPMODE_AM) {
            restoreFmRfAtten();
            if (!amSaved) {
                amSavedR13 = BK4819_readReg(&c62_bk4819, BK4819_REG_13);
                amSavedR14 = BK4819_readReg(&c62_bk4819, BK4819_REG_14);
                amSavedR28 = BK4819_readReg(&c62_bk4819, BK4819_REG_28);
                amSavedR31 = BK4819_readReg(&c62_bk4819, BK4819_REG_31);
                amSavedR49 = BK4819_readReg(&c62_bk4819, BK4819_REG_49);
                amSavedR4A = BK4819_readReg(&c62_bk4819, BK4819_REG_4A);
                amSavedR73 = BK4819_readReg(&c62_bk4819, BK4819_REG_73);
                amSavedR7E = BK4819_readReg(&c62_bk4819, BK4819_REG_7E);
                amSaved = true;
            }
            amActive = true;
            applyAmRegs();
            BK4819_writeReg(&c62_bk4819, BK4819_REG_51, 0);
        } else {
            restoreAmFields();
            uint16_t r28 = BK4819_readReg(&c62_bk4819, BK4819_REG_28);
            BK4819_writeReg(&c62_bk4819, BK4819_REG_28,
                            state.settings.rxNoiseGate ? (r28 | 0x0100u)
                                                       : (r28 & ~0x0100u));
            BK4819_writeReg(&c62_bk4819, BK4819_REG_2B, r2b & ~0x0707u);
            BK4819_writeReg(&c62_bk4819, BK4819_REG_48, 0xB3C1u);
            bk4819_SetFilterBandwidth(&c62_bk4819, config->bandwidth);
            applyFmRfAtten();
            if (config->rxToneEn)
                setTone(config->rxTone, false);
            else
                BK4819_writeReg(&c62_bk4819, BK4819_REG_51, 0);
        }
    }

    bk4819_rx_on(&c62_bk4819);
    radioStatus = RX;
}

/**
 * Check whether freq lies within the hardware's permitted VHF or UHF TX band.
 */
static bool radio_txFreqAllowed(freq_t freq)
{
    const hwInfo_t *hw = platform_getHwInfo();
    if (hw == NULL)
        return false;

    if (hw->vhf_band) {
        freq_t lo = (freq_t)hw->vhf_minFreq * 1000000u;
        freq_t hi = (freq_t)hw->vhf_maxFreq * 1000000u;
        if (freq >= lo && freq <= hi)
            return true;
    }
    if (hw->uhf_band) {
        freq_t lo = (freq_t)hw->uhf_minFreq * 1000000u;
        freq_t hi = (freq_t)hw->uhf_maxFreq * 1000000u;
        if (freq >= lo && freq <= hi)
            return true;
    }
    return false;
}

void radio_enableTx()
{
    if (config->txDisable == 1 || radioMode == OPMODE_TETRA)
        return;
#ifndef CONFIG_P25_TX
    if (radioMode == OPMODE_P25)
        return;
#endif
#ifndef CONFIG_YSF_TX
    if (radioMode == OPMODE_YSF)
        return;
#endif
#ifndef CONFIG_DSTAR_TX
    if (radioMode == OPMODE_DSTAR)
        return;
#endif
    if (radioMode == OPMODE_POCSAG || radioMode == OPMODE_AM
        || radioMode == OPMODE_AUTO || radioMode == OPMODE_TETRAPOL)
        return;
#ifdef CONFIG_APRS
    /* APRS transmits on amateur 2 m and 70 cm bands only (belt-and-suspenders
     * hardware guard alongside OpMode_APRS and core/aprs) */
    if (radioMode == OPMODE_APRS && !aprs_txAllowed(config->txFrequency))
        return;
#else
    if (radioMode == OPMODE_APRS)
        return;
#endif
#ifndef CONFIG_NXDN_TX
    /* NXDN transmits only in the transmit test build (C62_NXDN_TX) */
    if (radioMode == OPMODE_NXDN)
        return;
#endif
#ifndef CONFIG_DMR_TX
    /* DMR transmits only when CONFIG_DMR_TX is enabled */
    if (radioMode == OPMODE_DMR)
        return;
#endif

    if (!radio_txFreqAllowed(config->txFrequency)) {
        if (radioStatus == TX)
            radio_disableRtx();
        rtx_setTxRefuse(TX_REFUSE_BAND);
        return;
    }

    gpioDev_clear(&c62_bk4819_gpio, GPIO_VHF_RX_LNA);
    gpioDev_clear(&c62_bk4819_gpio, GPIO_UHF_RX_LNA);
    gpioDev_clear(&c62_bk4819_gpio, GPIO_VHF_TX_PA);
    gpioDev_clear(&c62_bk4819_gpio, GPIO_UHF_TX_PA);
    gpioDev_clear(&c62_bk4819_gpio, GPIO_ALC_TX_LED);

    //Before enable TX path delay to allow hardware to settle
    delayMs(5);

    bk4819_set_freq(&c62_bk4819, config->txFrequency);

    if (flatTx(radioMode))
        applyM17Fields(true);
    else if (config->txToneEn)
        setTone(config->txTone, true);
    else
        BK4819_writeReg(&c62_bk4819, BK4819_REG_51, 0);

    BK4819_writeReg(&c62_bk4819, BK4819_REG_70, 0);
    unmuteAfTx();

    if (config->txFrequency < 174000000) {
        gpioDev_set(&c62_bk4819_gpio, GPIO_VHF_TX_PA);
    } else {
        gpioDev_set(&c62_bk4819_gpio, GPIO_UHF_TX_PA);
    }

    gpioDev_set(&c62_bk4819_gpio, GPIO_ALC_TX_LED);

    // depending on power level set PWM duty cycle for APC voltage control
    // Need table for this instead of quadratic mapping,
    // and also consider frequency dependence of PA efficiency
    // and battery voltage, but for now just use a crude quadratic mapping
    uint8_t power_percent =
        std::min(config->txPower * config->txPower * 100 / (5000 * 5000), 100U);
    if (power_percent > 60)
        power_percent = 60; // limit to 60% duty cycle for safety
    set_tx_power(power_percent);

    bk4819_tx_on(&c62_bk4819);
    radioStatus = TX;
    txLastFreq = config->txFrequency;
    txLastPower = config->txPower;
    txLastBw = config->bandwidth;
    txLastToneEn = config->txToneEn;
    txLastTone = config->txTone;

    if (!flatTx(radioMode) && config->toneEn)
        setTx1750(true);
    else
        tx1750Active = false;
}

void radio_disableRtx()
{
    BK4819_writeReg(&c62_bk4819, BK4819_REG_70, 0);
    unmuteAfTx();
    tx1750Active = false;
    bk4819_disable_ctdcss(&c62_bk4819);

    gpioDev_clear(&c62_bk4819_gpio, GPIO_VHF_RX_LNA);
    gpioDev_clear(&c62_bk4819_gpio, GPIO_UHF_RX_LNA);
    gpioDev_clear(&c62_bk4819_gpio, GPIO_VHF_TX_PA);
    gpioDev_clear(&c62_bk4819_gpio, GPIO_UHF_TX_PA);
    gpioDev_clear(&c62_bk4819_gpio, GPIO_ALC_TX_LED);

    bk4819_rtx_off(&c62_bk4819);

    // APRS: back to the FM values for receiving (or mode exit)
    if (radioMode == OPMODE_APRS && flatFieldsApplied)
        restoreFmFields();

    radioStatus = OFF;
}

void radio_updateConfiguration()
{
    /*
     * TETRA, P25, YSF and D-STAR receive: the frequency is the only setting
     * that matters (fixed flat audio path, no tones), and trunk/call following
     * retunes within a timeslot/grant. On the same LNA, set the synthesizer
     * alone, without the LNA switching and settling delay of radio_enableRx().
     */
    if (radioStatus == RX
        && (radioMode == OPMODE_TETRA || radioMode == OPMODE_P25
            || radioMode == OPMODE_YSF || radioMode == OPMODE_DSTAR)
        && vhfLna(config->rxFrequency) == rxVhf) {
        bk4819_set_freq(&c62_bk4819, config->rxFrequency + rxOffset);
        return;
    }

    /*
     * Update VCO frequency and tuning parameters if current operating status
     * is different from OFF.
     * This is done by calling again the corresponding functions, which is safe
     * to do and avoids code duplication.
     */
    if (radioStatus == RX)
        radio_enableRx();
    /*
     * Flat-TX digital modes and APRS stream continuous frames: re-keying on
     * a benign config update would drop the PA for 5 ms and cut the frame.
     * Still drop TX immediately if txDisable is asserted.
     */
    if (radioStatus == TX) {
        if (config->txDisable == 1) {
            radio_disableRtx();
        } else if (!flatTx(radioMode)) {
            bool rfChanged = (config->txFrequency != txLastFreq)
                          || (config->txPower != txLastPower)
                          || (config->bandwidth != txLastBw)
                          || (config->txToneEn != txLastToneEn)
                          || (config->txTone != txLastTone);
            if (rfChanged)
                radio_enableTx();
            else if (config->toneEn != tx1750Active)
                setTx1750(config->toneEn);
        }
    }
}

rssi_t radio_getRssi()
{
#ifdef C62_REG43_SWEEP
    /* Called by the rtx thread in RX, so it can own the BK4819 here */
    if (flatMode(radioMode) && radioStatus == RX) {
        int64_t now = k_uptime_get();
        bool recording = true;
#ifdef C62_BASEBAND_DUMP
        recording = baseband_dump_recording();
#endif
        if (reg43SweepStarted && recording)
            reg43SweepElapsed += now - reg43SweepLast;
        reg43SweepLast = now;
        if (!reg43SweepStarted || reg43SweepElapsed >= C62_REG43_SWEEP_MS) {
            if (reg43SweepStarted)
                reg43SweepIndex = (reg43SweepIndex + 1)
                                % ARRAY_SIZE(reg43Sweep);
            reg43SweepStarted = true;
            reg43SweepElapsed = 0;
            c62_rx_reg43 = reg43Sweep[reg43SweepIndex];
            BK4819_writeReg(&c62_bk4819, BK4819_REG_43, c62_rx_reg43);
        }
    }
#endif
    return bk4819_get_rssi(&c62_bk4819);
}

#ifdef CONFIG_FAST_COPY
/*
 * Fast copy, with the BK4819's frequency scanner (REG_32, result in REG_0D
 * and REG_0E, in 10 Hz units) and its CTCSS/DCS scanner (REG_68 to 6A), as
 * the Quansheng UV-K5 uses them.
 */
#define FREQ_SCAN_ON ((290u << 1) | 1u) /* Scan time 0.2 s */
#define FREQ_SCAN_OFF (290u << 1)

void radio_fastCopyStart()
{
    radioStatus = OFF;
    /*
     * Front end on, both bands: with it off (as on the UV-K5), the C62 did
     * not hear a UV-K5 on high power right next to it. Readings of noise
     * jump around and never agree three times in a row (fast_copy.c)
     */
    gpioDev_set(&c62_bk4819_gpio, GPIO_VHF_RX_LNA);
    gpioDev_set(&c62_bk4819_gpio, GPIO_UHF_RX_LNA);
    BK4819_SetAF(&c62_bk4819, 0);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_32, FREQ_SCAN_OFF);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_32, FREQ_SCAN_ON);
}

bool radio_fastCopyFreq(uint32_t *hz)
{
    uint16_t high = BK4819_readReg(&c62_bk4819, BK4819_REG_0D);
    if (high & 0x8000)
        return false; /* Still scanning */

    uint16_t low = BK4819_readReg(&c62_bk4819, BK4819_REG_0E);
    *hz = ((((uint32_t)high & 0x7ff) << 16) | low) * 10;
    BK4819_writeReg(&c62_bk4819, BK4819_REG_32, FREQ_SCAN_OFF);
    return true;
}

void radio_fastCopyTone(uint32_t hz)
{
    BK4819_writeReg(&c62_bk4819, BK4819_REG_32, FREQ_SCAN_OFF);
    bk4819_set_freq(&c62_bk4819, hz);
    /* CTCSS/DCS generator off, detectors on: they report what they hear */
    BK4819_writeReg(&c62_bk4819, BK4819_REG_51, 0);
    bk4819_rx_on(&c62_bk4819);
}

static bool decodeRxTone(uint16_t *tone)
{
    uint16_t high = BK4819_readReg(&c62_bk4819, BK4819_REG_69);
    if ((high & 0x8000) == 0) {
        uint16_t low = BK4819_readReg(&c62_bk4819, BK4819_REG_6A);
        uint32_t cw = (((uint32_t)high & 0xfff) << 12) | (low & 0xfff);
        bool inv = false;
        int code = dcsDecode(cw, &inv);
        if (code >= 0) {
            *tone = (uint16_t)(RTX_TONE_DCS | (inv ? RTX_TONE_DCS_INV : 0)
                               | code);
            return true;
        }
        /* Non-DCS pattern (e.g. a CTCSS sine wave clocking REG_69): fall
         * through to check REG_68 instead of aborting. */
    }

    uint16_t ctc = BK4819_readReg(&c62_bk4819, BK4819_REG_68);
    if ((ctc & 0x8000) == 0) {
        /* Tenths of Hz (26 MHz XTAL: raw / 20.64888, rounded) */
        uint16_t hz10 =
            (uint16_t)(((uint32_t)(ctc & 0x1fff) * 4843u + 5000u) / 10000u);
        if (hz10 >= 600u && hz10 <= 2600u) {
            *tone = hz10;
            return true;
        }
    }
    return false;
}

bool radio_fastCopyToneResult(uint16_t *tone)
{
    return decodeRxTone(tone);
}

uint16_t radio_readRxTone(void)
{
    if (radioStatus != RX || flatMode(radioMode))
        return 0;

    uint16_t tone = 0;
    return decodeRxTone(&tone) ? tone : 0;
}

void radio_fastCopyStop()
{
    BK4819_writeReg(&c62_bk4819, BK4819_REG_32, FREQ_SCAN_OFF);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_51, 0);
}
#endif

#ifdef CONFIG_BCAST_FM
/* Band 1 of the BK1080: 76 to 108 MHz (clamped to 86-108 MHz in bcast.h) */
#define BCAST_BAND 1

void radio_bcastPower(uint32_t hz)
{
    BK1080_Init(&c62_bk1080, hz, BCAST_BAND);
}

void radio_bcastTune(uint32_t hz)
{
    BK1080_SetFrequency(&c62_bk1080, hz, BCAST_BAND);
}

void radio_bcastMute(bool mute)
{
    BK1080_Mute(&c62_bk1080, mute);
}

void radio_bcastSignal(uint8_t *rssi, uint8_t *snr, bool *railed)
{
    uint16_t r10 = BK1080_ReadRegister(&c62_bk1080, BK1080_REG_10);
    uint16_t r07 = BK1080_ReadRegister(&c62_bk1080, BK1080_REG_07);
    *rssi = (uint8_t)BK1080_REG_10_GET_RSSI(r10);
    *snr = (uint8_t)BK1080_REG_07_GET_SNR(r07);
    *railed = (r10 & BK1080_REG_10_MASK_AFCRL) != 0;
}
#endif

#ifdef CONFIG_SPECTRUM
/*
 * Spectrum view: retune and read REG_67, as the UV-K5's spectrum mod does.
 * After the retune and rx_on restart the RSSI needs SETTLE_US, asleep.
 * Measured on the C62 (quiet band, nor30=0): 1.5 ms reads -147 dBm, 5 ms
 * -122, 12 ms -107, 20 ms -102, 40 ms -101 (the floor; receive -104).
 * Tuning knobs for the real radio.
 */
#define SPECTRUM_LNA_SETTLE_US 1000 /* Extra, after switching the LNA */
#if defined(C62_REMOTE)
/* Live knobs for the remote's sk command (c62_remote.c), same defaults */
extern "C" {
volatile int32_t c62_spSettleUs = 20000;
volatile int32_t c62_spGainIdx = -1;
volatile int32_t c62_spReg43 = 0;
volatile int32_t c62_spLnaMode = 0;
volatile int32_t c62_spNoR30 = 0;
}
#define SPECTRUM_SETTLE_US c62_spSettleUs
#define SPECTRUM_FIXED_GAIN_IDX c62_spGainIdx
#define SPECTRUM_REG43 c62_spReg43
#define SPECTRUM_LNA_MODE c62_spLnaMode
#define SPECTRUM_NO_R30 c62_spNoR30
#else
#define SPECTRUM_SETTLE_US 20000
/* AGC gain index 0..3 (REG_7E<14:12>) fixed while sweeping, -1 automatic
 * as in receive: a fixed max gain overloads on strong carriers (spurs) */
#ifndef SPECTRUM_FIXED_GAIN_IDX
#define SPECTRUM_FIXED_GAIN_IDX -1
#endif
#define SPECTRUM_REG43 0    /* REG_43 for every point, 0: spectrumReg43() */
#define SPECTRUM_LNA_MODE 0 /* 0 per band, 1 both LNAs on, 2 both off */
#define SPECTRUM_NO_R30 0   /* 1: retune with REG_38/39 only, no rx_on */
#endif

static int8_t spectrumLna;   /* LNA state: 0 UHF, 1 VHF, 2 both, 3 none,
                              -1 unknown */
static uint16_t spectrumR43; /* REG_43 (RX filters) of FM receive */
static uint16_t spectrumBw = 0x7f08; /* REG_43 for the sweep's step */
static uint32_t spectrumLastHz;      /* Previous point, 0 for none */
static uint16_t spectrumR7E;         /* REG_7E (AGC mode) of FM receive */
static bool spectrumGainFixed;       /* REG_7E changed by this sweep */

/*
 * @return REG_43, whole, for points step Hz apart: RF and weak-signal
 * filters about as wide as the step, as egzumer's UV-K5 spectrum
 * (scanStepBWRegValues).
 */
static uint16_t spectrumReg43(uint32_t step)
{
    if (step <= 2500)
        return 0x0058;
    if (step <= 5000)
        return 0x2458;
    if (step <= 6250)
        return 0x4858;
    if (step <= 10000)
        return 0x6c48;
    if (step < 25000)
        return 0x7f08;
    return 0x3628;
}

void radio_spectrumStart()
{
    BK4819_SetAF(&c62_bk4819, 0);
    bk4819_disable_ctdcss(&c62_bk4819);
    /* The last sweep's filters until two points give the step */
    spectrumR43 = BK4819_readReg(&c62_bk4819, BK4819_REG_43);
    BK4819_writeReg(&c62_bk4819, BK4819_REG_43, spectrumBw);
    spectrumLastHz = 0;
    int32_t gain = SPECTRUM_FIXED_GAIN_IDX;
    spectrumGainFixed = gain >= 0;
    if (spectrumGainFixed) {
        spectrumR7E = BK4819_readReg(&c62_bk4819, BK4819_REG_7E);
        BK4819_writeReg(&c62_bk4819, BK4819_REG_7E,
                        (spectrumR7E & ~0xf000) | 0x8000 | ((gain & 3) << 12));
    }
    /* LNA set on the first point, whatever receive left on */
    spectrumLna = -1;
    /*
     * Not receiving: an rtx reconfiguration meanwhile must not retune to
     * the rx frequency (radio_updateConfiguration()). The FM mode calls
     * radio_enableRx() again after the sweep.
     */
    radioStatus = OFF;
}

/* @return one RSSI read, dBm, or SPECTRUM_NONE for an empty/railed one */
static rssi_t spectrumRead()
{
    uint16_t raw = BK4819_readReg(&c62_bk4819, BK4819_REG_67) & 0x1ff;
    if (raw == 0 || raw == 0x1ff)
        return -160;
    return (raw / 2) - 160;
}

rssi_t radio_spectrumRssi(uint32_t hz)
{
    int32_t lnaMode = SPECTRUM_LNA_MODE;
    int8_t lna = lnaMode == 1 ? 2 : (lnaMode == 2 ? 3 : (vhfLna(hz) ? 1 : 0));
    if (lna != spectrumLna) {
        bool vhf = lna == 1 || lna == 2;
        bool uhf = lna == 0 || lna == 2;
        if (!vhf)
            gpioDev_clear(&c62_bk4819_gpio, GPIO_VHF_RX_LNA);
        if (!uhf)
            gpioDev_clear(&c62_bk4819_gpio, GPIO_UHF_RX_LNA);
        if (vhf)
            gpioDev_set(&c62_bk4819_gpio, GPIO_VHF_RX_LNA);
        if (uhf)
            gpioDev_set(&c62_bk4819_gpio, GPIO_UHF_RX_LNA);
        /* Also on the first point: receive may have left the other LNA on,
         * or none (1 ms a sweep) */
        delayUs(SPECTRUM_LNA_SETTLE_US);
        spectrumLna = lna;
    }
    /*
     * Filters for the step, written on a change only.
     * ponytail: step inferred from consecutive points (radio.h does not
     * pass it), so a view jump mid-sweep can mis-set one point; pass the
     * step to radio_spectrumStart() if that shows.
     */
    int32_t reg43 = SPECTRUM_REG43;
    if (reg43 != 0 || (spectrumLastHz != 0 && hz > spectrumLastHz)) {
        uint16_t bw = reg43 != 0 ? (uint16_t)reg43 :
                                   spectrumReg43(hz - spectrumLastHz);
        if (bw != spectrumBw) {
            spectrumBw = bw;
            BK4819_writeReg(&c62_bk4819, BK4819_REG_43, bw);
        }
    }
    spectrumLastHz = hz;
    if (SPECTRUM_NO_R30) {
        /* Synthesizer only: bk4819_set_freq() without bk4819_rx_on() */
        uint32_t f = (hz + rxOffset) / 10;
        BK4819_writeReg(&c62_bk4819, BK4819_REG_39, (f >> 16) & 0xffff);
        BK4819_writeReg(&c62_bk4819, BK4819_REG_38, f & 0xffff);
    } else {
        bk4819_set_freq(&c62_bk4819, hz + rxOffset);
    }
    /* Asleep, not delayUs()'s busy wait: the UI runs meanwhile */
    k_usleep(SPECTRUM_SETTLE_US);

    return spectrumRead();
}

void radio_spectrumStop()
{
    BK4819_writeReg(&c62_bk4819, BK4819_REG_43, spectrumR43);
    if (spectrumGainFixed)
        BK4819_writeReg(&c62_bk4819, BK4819_REG_7E, spectrumR7E);
    gpioDev_clear(&c62_bk4819_gpio, GPIO_VHF_RX_LNA);
    gpioDev_clear(&c62_bk4819_gpio, GPIO_UHF_RX_LNA);
}
#endif

void radio_setTxTone(uint16_t hz)
{
    if (radioStatus != TX)
        return;

    writeTxTone(hz);
}

#ifdef CONFIG_DTMF
void radio_setTxDtmf(uint16_t low, uint16_t high)
{
    if (radioStatus != TX)
        return;

    uint16_t r30 = BK4819_readReg(&c62_bk4819, BK4819_REG_30);
    if (low == 0) {
        if (tx1750Active) {
            setTx1750(true);
            return;
        }
        BK4819_writeReg(&c62_bk4819, BK4819_REG_70, 0);
        /* Microphone ADC back on, AF TX unmuted */
        BK4819_writeReg(&c62_bk4819, BK4819_REG_30,
                        r30 | BK4819_REG30_MIC_ADC_ENABLE);
        unmuteAfTx();
        return;
    }

    /* Mute the mic ADC via REG_30<2> (not REG_50<15>, which mutes the tone
     * generators too) and drive both tones for the 26 MHz XTAL */
    BK4819_writeReg(&c62_bk4819, BK4819_REG_30,
                    r30 & ~BK4819_REG30_MIC_ADC_ENABLE);
    unmuteAfTx();
    BK4819_writeReg(&c62_bk4819, BK4819_REG_71, bk4819ToneWord(low));
    BK4819_writeReg(&c62_bk4819, BK4819_REG_72, bk4819ToneWord(high));
    BK4819_writeReg(&c62_bk4819, BK4819_REG_70,
                    BK4819_REG_70_MASK_ENABLE_TONE1
                        | (83u << BK4819_REG_70_SHIFT_TONE1_TUNING_GAIN)
                        | BK4819_REG_70_MASK_ENABLE_TONE2
                        | (83u << BK4819_REG_70_SHIFT_TONE2_TUNING_GAIN));
}
#endif

enum opstatus radio_getStatus()
{
    return radioStatus;
}

extern "C" void c62_setRxOffset(int32_t hz)
{
    rxOffset = hz;
    if (radioStatus == RX && config != NULL)
        bk4819_set_freq(&c62_bk4819, config->rxFrequency + hz);
}

extern "C" int32_t c62_getRxOffset(void)
{
    return rxOffset;
}

#ifdef CONFIG_TETRA_AFC
void radio_setRxOffset(int32_t hz)
{
    c62_setRxOffset(hz);
}
#endif
