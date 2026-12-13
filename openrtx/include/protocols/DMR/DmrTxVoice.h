/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef OPENRTX_DMR_TX_VOICE_H
#define OPENRTX_DMR_TX_VOICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * DMR speech to transmit (CONFIG_DMR_TX_VOICE): the microphone, 20 ms at a
 * time, encoded to AMBE+2 by mbelib-neo on a thread of its own, three frames
 * to each voice burst. Without CONFIG_DMR_TX_VOICE there is no speech:
 * dmrTxVoice_burst() always returns false.
 */

/**
 * Start: the microphone on, the encoding thread started.
 *
 * @return true if started.
 */
bool dmrTxVoice_start(void);

/**
 * Start IMBE 7200x4400 encoding (P25 Phase 1): microphone on, encoding thread
 * started in IMBE mode.
 *
 * @return true if started.
 */
bool dmrTxVoice_startImbe(void);

/**
 * Start AMBE 3600x2400 encoding (D-STAR DV): microphone on, encoding thread
 * started in AMBE 2400 mode.
 *
 * @return true if started.
 */
bool dmrTxVoice_startDstar(void);

/**
 * Stop: the encoding thread ended, the microphone off.
 */
void dmrTxVoice_stop(void);

/**
 * The speech of the next voice burst: three frames encoded, encrypted if a
 * key is given (Enhanced Privacy, DmrCrypt.h), interleaved.
 *
 * @param speech: 216 bits, one bit per byte, for dmrTx_voiceBurst().
 * @param key: the 40-bit key, NULL for a clear call.
 * @param mi: with a key, the superframe's MI.
 * @param pos: with a key, the burst in the superframe, 0 (A) to 5 (F).
 * @return false if three frames are not ready yet (speech left untouched);
 * with a key, DMR's silence is encrypted in their place, and it is true.
 */
bool dmrTxVoice_burst(uint8_t *speech, const uint8_t *key, uint32_t mi,
                      unsigned pos);

/**
 * Set Motorola Basic Privacy key index (0 = Off, 1..255).
 */
void dmrTxVoice_setBpKey(uint8_t keyId);

/**
 * The speech of the next NXDN voice frame: four frames encoded, each as 72
 * bits (dmrVoice_packFrame()), not encrypted.
 *
 * @param vch: 288 bits, one bit per byte, for nxdnTx_voiceFrame().
 * @return false if four frames are not ready yet (vch left untouched).
 */
bool dmrTxVoice_frames72(uint8_t *vch);

/**
 * The speech of the next YSF DN (DT=2) superframe: five AMBE+2 2450 frames
 * (49 bits each, one bit per byte).
 *
 * @param bits: 5 x 49 bits, one bit per byte, for ysfTx_dnFrame().
 * @return false if five frames are not ready yet (bits left untouched).
 */
bool dmrTxVoice_frames49(char bits[5][49]);

/**
 * The speech of the next P25 Phase 1 LDU1/LDU2 superframe: nine IMBE
 * 7200x4400 frames FEC-coded and TIA-102.BABA §7.5 interleaved (144 bits =
 * 18 bytes each, MSB first).
 *
 * @param frames: 9 x 18 bytes, for p25Tx_ldu1() / p25Tx_ldu2().
 * @return false if nine frames are not ready yet (frames left untouched).
 */
bool dmrTxVoice_framesImbe(uint8_t frames[9][18]);

/**
 * The speech of the next D-STAR DV frame: one AMBE 3600x2400 frame
 * FEC-coded and packed into 9 bytes (72 bits) via mbe_encodeDStarDVData().
 *
 * @param bytes: 9 bytes, for dstarTx_voiceFrame().
 * @return false if a frame is not ready yet (bytes left untouched).
 */
bool dmrTxVoice_framesDstar(uint8_t bytes[9]);

/**
 * End the speech: what the microphone has given so far is encoded, then
 * silence, then tones sent as AMBE+2 tone frames (the roger beep).
 * dmrTxVoice_drained() tells when all of it has been taken by
 * dmrTxVoice_burst().
 *
 * @param tones: one frequency per 20 ms frame, Hz, 0 for a pause; at most
 * ROGER_BEEP_MAX_FRAMES (rogerBeep_frames()). NULL with n 0 for none.
 * @param n: number of frames.
 */
void dmrTxVoice_finish(const uint16_t *tones, size_t n);

/**
 * @return true once the speech is ended and every frame of it sent (or the
 * speech never started).
 */
bool dmrTxVoice_drained(void);

/**
 * Statistics since the last start, for the log.
 *
 * @param frames: frames encoded.
 * @param underruns: voice bursts sent with silence, the speech not ready.
 * @param encodeUs: longest encode of a frame, in microseconds.
 */
void dmrTxVoice_stats(uint32_t *frames, uint32_t *underruns,
                      uint32_t *encodeUs);

/**
 * The microphone's level since the last start, before the gain, for the log.
 *
 * @param peak: largest sample magnitude, of 32767.
 * @param rms: root mean square.
 * @param gain: the automatic gain at the end, times.
 */
void dmrTxVoice_micLevel(uint32_t *peak, uint32_t *rms, uint32_t *gain);

#ifdef __cplusplus
}
#endif

#endif /* OPENRTX_DMR_TX_VOICE_H */
