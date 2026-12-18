/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RADIO_H
#define RADIO_H

#include <stdbool.h>
#include <stdint.h>
#include "rtx/rtx.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * This file provides a common interface for the platform-dependent low-level
 * rtx driver. Top level application code normally does not have to call directly
 * the API functions provided here, since all the transceiver managment, comprised
 * the handling of digital protocols is done by the 'rtx' module.
 *
 * The radio functionalities are controlled by means of an rtxStatus_t data
 * structure containing all the parameters required to define a given operating
 * configuration for the RF stage such as TX and RX frequencies, ...
 * The data structure is internally accessed by each of the API functions and is
 * guaranteed that the access is performed in read only mode.
 */

/**
 * Initialise low-level radio transceiver.
 *
 * @param rtxState: pointer to an rtxStatus_t structure used to describe the
 * operating configuration of the radio module.
 */
void radio_init(const rtxStatus_t *rtxState);

/**
 * Shut down low-level radio transceiver.
 */
void radio_terminate();

/**
 * Set current operating mode.
 *
 * @param mode: new operating mode.
 */
void radio_setOpmode(const enum opmode mode);

/**
 * Check if digital squelch is opened, that is if a CTC/DCS code is being
 * detected.
 *
 * @return true if RX digital squelch is enabled and if the configured CTC/DCS
 * code is present alongside the carrier.
 */
bool radio_checkRxDigitalSquelch();

/**
 * Enable AF output towards the speakers.
 */
void radio_enableAfOutput();

/**
 * Disable AF output towards the speakers.
 */
void radio_disableAfOutput();

/**
 * Enable the RX stage.
 */
void radio_enableRx();

/**
 * Enable the TX stage.
 */
void radio_enableTx();

/**
 * Disable both the RX and TX stages, as long as transmission of CTC/DCS code
 * and digital squelch.
 */
void radio_disableRtx();

/**
 * Update configuration of the radio module to match the one currently described
 * by the rtxStatus_t configuration data structure.
 * This function has to be called whenever the configuration data structure has
 * been updated, to ensure all the operating parameters of the radio driver are
 * correctly configured.
 */
void radio_updateConfiguration();

/**
 * Set a fine offset of the receive frequency, added to the configured one,
 * for an automatic frequency correction. Applied at once when receiving.
 * Implemented only by radios with CONFIG_TETRA_AFC.
 *
 * @param hz: offset in Hz.
 */
void radio_setRxOffset(int32_t hz);

/**
 * Get the current RSSI level in dBm.
 *
 * @return RSSI level in dBm.
 */
rssi_t radio_getRssi();

#ifdef CONFIG_FAST_COPY
/**
 * Fast copy (core/fast_copy.h): start measuring the frequency of a strong
 * transmitter next to the radio, with the receive front end off so that
 * only one that close gets through. While receiving.
 */
void radio_fastCopyStart();

/**
 * @param hz: the frequency measured, Hz.
 * @return true when a measurement is ready; the scanner then stops until
 * radio_fastCopyStart() again.
 */
bool radio_fastCopyFreq(uint32_t *hz);

/**
 * Listen on a frequency for a CTCSS tone or DCS code.
 *
 * @param hz: frequency, Hz.
 */
void radio_fastCopyTone(uint32_t hz);

/**
 * @param tone: the tone found, in the rtx encoding (CTCSS in tenths of Hz,
 * or a DCS code with RTX_TONE_DCS, core/cps.h).
 * @return true if one was found since radio_fastCopyTone().
 */
bool radio_fastCopyToneResult(uint16_t *tone);

/**
 * Non-disruptive readout of the currently received FM CTCSS/DCS tone
 * directly from the RF chip while RX is already open (no retune).
 * @return 0 if no tone detected, CTCSS in tenths of Hz, or RTX_TONE_DCS | code.
 */
uint16_t radio_readRxTone(void);

/** Stop the scanners. Reception is set up again with radio_enableRx(). */
void radio_fastCopyStop();
#endif

#ifdef CONFIG_BCAST_FM
/**
 * Broadcast FM receiver (core/bcast.h), a chip of its own: power it on and
 * tune it, or power it off. Its audio reaches the speaker through the
 * radio's receive audio path, with the transceiver's own audio off.
 *
 * @param hz: frequency, Hz, or 0 to power off.
 */
void radio_bcastPower(uint32_t hz);

/** @param hz: frequency to tune, Hz. */
void radio_bcastTune(uint32_t hz);

/** @param mute: true to mute the broadcast receiver's audio. */
void radio_bcastMute(bool mute);

/**
 * Signal of the broadcast station tuned.
 *
 * @param rssi: signal level, 0 to 255.
 * @param snr: signal to noise, 0 to 15.
 * @param railed: true if its frequency control is at a limit (not on a
 * station).
 */
void radio_bcastSignal(uint8_t *rssi, uint8_t *snr, bool *railed);
#endif

#ifdef CONFIG_DTMF
/**
 * Send a DTMF key's two tones while transmitting (core/dtmf.h), the
 * microphone muted meanwhile.
 *
 * @param low: row tone, Hz, or 0 to stop.
 * @param high: column tone, Hz.
 */
void radio_setTxDtmf(uint16_t low, uint16_t high);
#endif

#ifdef CONFIG_SPECTRUM
/**
 * Spectrum view (core/spectrum.h): get ready to read the signal strength
 * across a band, audio off. While receiving.
 */
void radio_spectrumStart();

/**
 * Tune to a frequency and read the signal strength there.
 *
 * @param hz: frequency, Hz.
 * @return the signal strength, dBm.
 */
rssi_t radio_spectrumRssi(uint32_t hz);

/** Done. Reception is set up again with radio_enableRx(). */
void radio_spectrumStop();
#endif

#ifdef CONFIG_ROGER_BEEP
/**
 * While transmitting, add a tone to the transmitted audio, for roger beeps
 * (core/roger_beep.h).
 *
 * @param hz: tone frequency, Hz; 0 turns the tone off.
 */
void radio_setTxTone(uint16_t hz);
#endif

/**
 * Get the current operating status of the radio module.
 *
 * @return current operating status.
 */
enum opstatus radio_getStatus();

/**
 * Live AM aviation BK4819 tuning parameters (Menu > Reglages > AM Avia).
 */
struct radioAmTune {
    uint8_t rfFilter;   /* 0=6.25k, 1=8.33k, 2=12.5k, 3=18k, 4=25k */
    uint8_t agcMode;    /* 0=Auto Rapide, 1=Auto Std, 2=Auto Doux, 3=Fixe */
    uint8_t rfGain;     /* 0=-36dB, 1=-24dB, 2=-12dB, 3=-6dB, 4=0dB, 5=Max */
    uint8_t demodMode;  /* 0=AM Std, 1=AM +6dB, 2=AM Doux, 3=FM */
    uint8_t afGain;     /* 0..7 (REG_48) */
    uint8_t afFilter;   /* 0=300-3k, 1=LPF off, 2=HPF off, 3=Plat */
    uint8_t afcOff;     /* 0=AFC Off, 1=AFC On */
    uint8_t noiseGate;  /* 0=Off, 1=On */
    uint8_t compander;  /* 0=Off, 1=RX, 2=RX+TX */
};

struct radioAmTune *radio_amTuneGet(void);
void radio_amTuneApply(void);
uint8_t radio_tetrapolRfGainGet(void);
void    radio_tetrapolRfGainSet(uint8_t mode);
uint8_t radio_fmRfAttenGet(void);
void    radio_fmRfAttenSet(uint8_t mode);

#ifdef __cplusplus
}
#endif

#endif /* RADIO_H */
