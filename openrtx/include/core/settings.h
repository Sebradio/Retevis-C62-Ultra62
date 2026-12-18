/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef SETTINGS_H
#define SETTINGS_H

#include "hwconfig.h"
#include <stdbool.h>

typedef enum
{
    TIMER_OFF =  0,
    TIMER_5S  =  1,
    TIMER_10S =  2,
    TIMER_15S =  3,
    TIMER_20S =  4,
    TIMER_25S =  5,
    TIMER_30S =  6,
    TIMER_1M  =  7,
    TIMER_2M  =  8,
    TIMER_3M  =  9,
    TIMER_4M  = 10,
    TIMER_5M  = 11,
    TIMER_15M = 12,
    TIMER_30M = 13,
    TIMER_45M = 14,
    TIMER_1H  = 15
}
display_timer_t;

/* Dimmed display: this % of the brightness, unless set (settings.dimLevel) */
#define DIM_LEVEL_DEFAULT 20
#define DIM_LEVEL_MIN 5
#define DIM_LEVEL_MAX 90
#define DIM_LEVEL_STEP 10 /* Up / down: 5, 10, 20 ... 90 */

/* The battery on the top bar (settings.batteryStyle) */
enum batteryStyle
{
    BATTERY_ICON_PERCENT = 0, /* Icon, the percentage beside it */
    BATTERY_ICON = 1,
    BATTERY_PERCENT = 2,
    BATTERY_PERCENT_IN_ICON = 3,
};

typedef struct
{
    uint8_t brightness;           // Display brightness
    uint8_t contrast;             // Display contrast
    uint8_t sqlLevel;             // Squelch level
    uint8_t voxLevel;             // VOX level, every mode that sends, 0 off
    int8_t  utc_timezone;         // Timezone, in units of half hours
    bool    gps_enabled;          // GPS active
    char    callsign[10];         // Plaintext callsign
    uint8_t display_timer   : 4,  // Standby timer
            m17_can         : 4;  // M17 CAN
    uint8_t vpLevel         : 3,  // Voice prompt level
            vpPhoneticSpell : 1,  // Phonetic spell enabled
            macroMenuLatch  : 1,  // Automatic latch of macro menu
            tetraAfcOff     : 1,  // TETRA frequency correction off
            nxdn96          : 1,  // NXDN rate: 0 = 4800 bps, 1 = 9600 bps
            _reserved       : 1;
    bool    m17_can_rx;           // Check M17 CAN on RX
    char    m17_dest[10];         // M17 destination
    bool    showBatteryIcon;      // Battery display true: icon, false: percentage
    bool    gpsSetTime;           // Use GPS to ajust RTC time
    char    M17_meta_text[53];    // M17 Meta Text to send
    int16_t tetraAfcOffset;       // TETRA frequency correction learned, Hz
#ifdef CONFIG_TETRA
    /*
     * Zero means the default for each: settings stored by a firmware without
     * these fields read back as zeros. After tetraAfcOffset, so that the
     * settings stored by sp5wwp's C62 firmware, which ends there, read the
     * same.
     */
    uint8_t tetraFollowOff   : 1,  // Do not follow calls to other carriers
            tetraRoamOff     : 1,  // Do not move between cells by itself
            tetraAlarmOff    : 1,  // No beep at the start of an alarm call
            tetraFilterReset : 1,  // Start each time with the filter TG All
            tetraJoinOff     : 1,  // Do not join calls late on other carriers
            tetraSaveCalls   : 2,  // Calls saved: 0 none, 1 all, 2 marked,
                                   // 3 in the filter (TetraCallRec.h)
            tetraLastCallOff : 1;  // Line 1 empty, not the last call
    uint8_t tetraFilter;          // Talkgroup filter last picked
#endif
#ifdef CONFIG_ROGER_BEEP
    uint8_t rogerBeep;            // Roger beep style, every mode, 0 off
    uint8_t talkPermit;           // Talk permit tone style, every mode, 0 off
#endif
#ifdef CONFIG_SCAN
    uint8_t scanResume;           // Scan resume, 0 carrier (ui_default.h)
#endif
#ifdef CONFIG_VOX
    uint8_t voxDelay;             // VOX hang time, index (core/vox.h)
#endif
#ifdef CONFIG_BCAST_FM
    uint16_t bcastFreq;           // Broadcast FM station, 100 kHz units
    uint16_t bcastPreset[9];      // Saved stations, 100 kHz units, 0 empty
#endif
#ifdef CONFIG_DTMF
    uint8_t txHash1750;           // # while transmitting: 0 DTMF #, 1 1750 Hz
#endif
#ifdef CONFIG_SETTINGS_NR_GAP
    /* Reused from removed AI noise reduction gap: keeps later offsets intact */
    int8_t  digTxDevTrim;         // Digital TX deviation trim % (-20..+20, step 5)
    uint8_t hashKey9;             // Programmable # + 9 key (low nibble: 0..15)
#endif
#ifdef CONFIG_DMR_RX
    /* Zero means show all, as for the TETRA fields */
    uint8_t dmrSlotFilter    : 2,  // DMR timeslot shown: 0 both, 1 or 2
            dmrAdmit         : 2,  // DMR TX admit: 0 always, 1 ch free, 2 CC free
            dmrTgListedOnly  : 1,  // DMR RX: only listed talkgroups
            dmrTxPrivate     : 1,  // DMR TX: 0 group, 1 private
            dmrHideEnc       : 1,  // DMR RX: hide undecrypted encrypted calls
            dmrTxCcFollowRx  : 1;  // DMR TX CC follows RX CC lock
    uint8_t dmrColourCode;        // DMR colour code shown: 0 any, else CC + 1
#endif
    uint8_t dimTimer;             // Dim the display after, display_timer_t;
                                  // zero (off) in settings stored before it
    uint8_t dimLevel;             // Dimmed brightness, % of the brightness;
                                  // 0 for the default (DIM_LEVEL_DEFAULT)
    uint16_t memChannel;          // Memory channel in use, + 1, to start on
                                  // it again; 0 in VFO mode
    /*
     * DMR transmission, kept in every build (unused without CONFIG_DMR_TX):
     * a build without them used to save its later settings over them. Zero
     * means the default, as for the TETRA fields.
     */
    uint8_t  dmrTxCc;             // Colour code sent + 1, 0 for CC1
    uint32_t dmrTxTg;             // Talkgroup called, 0 the built-in one
    uint32_t dmrTxId;             // This radio's ID, 0 the built-in one
    /* Reused from legacy unused DMR general fields: 4 bytes hold # + 1..8
     * (4 bits per key, 0..15 = enum hashKeyAction), keeping all offsets intact */
    uint8_t  hashKey12;
    uint8_t  hashKey34;
    uint8_t  hashKey56;
    uint8_t  hashKey78;
    uint8_t  saveModes;           // Calls saved, bit (1 << mode) for FM,
                                  // DMR, M17, NXDN (TETRA: tetraSaveCalls)
    uint8_t  batteryStyle  : 2,   // Top bar battery, enum batteryStyle
             rxNoiseGate   : 1,   // 1 = BK4819 RX AF noise gate (REG_28<8>)
             scanAllModes  : 1,   // Memory scan: FM, M17, DMR and NXDN
                                  // channels, not just the mode in use
             txTimeout     : 2,   // TX TOT: 0=180s, 1=60s, 2=120s, 3=Off
             fmBcl         : 2;   // FM BCL: 0=Off, 1=Carrier, 2=Diff tone
    /* NXDN, zero as before they were added */
    uint8_t  nxdnRan;             // NXDN RAN shown: 0 any, else RAN + 1
    uint8_t  nxdnNoFollow  : 1,   // Trunked: stay on the control channel
             nxdnHideEnc   : 1,   // Encrypted calls not shown or saved
             nxdnAdmit     : 2,   // NXDN TX admit: 0 always, 1 ch free, 2 RAN free
             scanHold      : 2,   // Scan carrier hold: 0=2s, 1=1s, 2=3s, 3=5s
             smeterStyle   : 1,   // S-meter style: 0=Bargraph, 1=Vintage needle
             _uiThemeOld   : 1;   // Legacy 1-bit theme flag (replaced by uiTheme)
    /* NXDN transmission, in every build; zero means the default */
    uint8_t  nxdnTxRan;           // RAN sent + 1, 0 for RAN 1
    uint16_t nxdnTxTg;            // Talkgroup called, 0 for 1
    uint16_t nxdnTxId;            // This radio's unit ID, 0 for 1
    /* APRS, in every build; zero means the default */
    uint32_t aprsFreq;            // APRS frequency, Hz, 0 for 145.175 MHz
    /* P25 Phase 1, in every build; zero means the default */
    uint16_t p25Nac;               /* 0 = Any, else NAC + 1 (1..4096) */
    uint8_t  p25NoFollow   : 1,    /* 0 = follow trunk grants, 1 = stay on CC */
             p25ShowEnc    : 1,    /* 0 = skip encrypted calls, 1 = show ENC */
             p25MonitorAll : 1,    /* 0 = allow list, 1 = monitor all TGs */
             p25HangIdx    : 2,    /* 0 = 1.5s, 1 = 0s, 2 = 3s, 3 = 5s */
             p25EmergAny   : 1,    /* 1 = emergency bypasses allow/hold */
             p25FollowUu   : 1,    /* 0 = follow UU, 1 = skip UU */
             _p25Reserved  : 1;
    /* YSF, in every build; zero means the default */
    uint8_t  ysfDgId;              /* 0 = Any (DG-ID 00), 1..99 = match DG-ID */
    uint8_t  uiTheme;              /* 0 = Classique, 1 = DM32 Dark, 2 = UV-K1 F4HWN */
    /* P25 Phase 1 transmission, in every build; zero means the default */
    uint16_t p25TxNac;             /* TX NAC + 1, 0 for 0x293 */
    uint16_t p25TxTg;              /* TX talkgroup, 0 for 10 (Pi-Star parrot) */
    uint32_t p25TxId;              /* TX radio ID (24-bit), 0 = dmrTxId/1 */
    /* YSF transmission, in every build; zero means the default */
    uint8_t  ysfTxDgId;            /* TX DG-ID 0..99 (default 00) */
    char     ysfRadioId[6];        /* 5-char YSF Radio ID + NUL, "" = "00001" */
    /* APRS on-radio beacon, in every build; zero means the default */
    uint8_t  aprsSsid;             /* 0..15 (0 = SSID 7 default) */
    uint8_t  aprsBeaconMsg;        /* 0..5 canned beacon message index */
    uint8_t  aprsBeaconInt;        /* 0=Off, 1=1m, 2=5m, 3=10m, 4=15m */
    int32_t  aprsLatE4;            /* Latitude * 10000 (0 = status only) */
    int32_t  aprsLonE4;            /* Longitude * 10000 */
    /* Dual-Watch / Priority Channel, in every build */
    uint32_t dwFreq;               /* Priority watch frequency Hz (0 = off) */
    uint8_t  dwEnabled;            /* 0 = off, 1 = on */
    /* Custom Range Scanner, in every build */
    uint32_t scanRangeLo;          /* Range scan lower Hz (0 = 144 MHz) */
    uint32_t scanRangeHi;          /* Range scan upper Hz (0 = 148 MHz) */
    uint8_t  scanRangeStep;        /* Index into freq_steps[] */
    /* D-STAR transmission, in every build; empty = defaults */
    char     dstarTxUr[9];         /* 8-char UR callsign + NUL (""="CQCQCQ  ") */
    char     dstarTxRpt1[9];       /* 8-char RPT1 + NUL (""=direct) */
    char     dstarTxRpt2[9];       /* 8-char RPT2 + NUL (""=direct) */
    /* v2.1 additions: zero means default for every field */
    uint8_t  aprsSymbol;           /* 0 = /[, 1..7 preset symbols */
    uint8_t  aprsPath;             /* 0 = WIDE1-1, 1..4 preset paths */
    uint8_t  keyP1Short;           /* Programmable P1/P2 keys (0 = default) */
    uint8_t  keyP1Long;
    uint8_t  keyP2Short;
    uint8_t  keyP2Long;
    uint32_t specCenter;           /* Saved Band Scope center Hz (0 = VFO) */
    uint8_t  specZoom;             /* Saved Band Scope zoom + 1 (0 = default) */
    uint8_t  stepIndex;            /* Saved VFO step + 1 (0 = default 12.5k) */
    uint8_t  digRxBoost      : 2,  /* Digital RX boost: 0=0dB, 1=+3dB, 2=+6dB */
             digMicGain      : 3,  /* Digital TX mic: 0=Auto, 1=4x, 2=8x, 3=16x */
             startupSoundOff : 1,  /* 1 = mute power-on tune */
             keyBeep         : 1,  /* 1 = short key beep via codec */
             uiLang          : 1;  /* 0 = English, 1 = Francais */
    uint16_t dstarRefNum;          /* Last D-STAR reflector 1..999 (0 = 1) */
    uint8_t  dstarRefPrefix;       /* 0 = REF, 1 = XRF, 2 = DCS */
    uint8_t  dstarRefMod;          /* 0 = C, 1 = A, 2 = B, 3 = C, 4 = D */
    char     aprsComment[16];      /* Custom APRS comment (15 chars + NUL) */
    uint8_t  dmrBpKey;             /* Motorola Basic Privacy key: 0=Off, 1..255 */
    uint8_t  activeZone    : 6,    /* 0 = All channels, 1..63 = Zone index */
             dmrRepeaterTx : 1,    /* 1 = allow split/repeater TX (continuous) */
             tetraDmoOnly  : 1;    /* 1 = lock TETRA to DMO (direct) only */
}
__attribute__((packed)) settings_t;

#ifdef __cplusplus
static_assert(sizeof(settings_t) <= 254,
              "settings_t exceeds eeep 254-byte record limit");
#else
_Static_assert(sizeof(settings_t) <= 254,
               "settings_t exceeds eeep 254-byte record limit");
#endif


static const settings_t default_settings =
{
    100,                          // Brightness
#ifdef CONFIG_SCREEN_CONTRAST
    CONFIG_DEFAULT_CONTRAST,      // Contrast
#else
    255,                          // Contrast
#endif
    4,                            // Squelch level, 4 = S3
    0,                            // Vox level
    0,                            // UTC Timezone
    false,                        // GPS enabled
    "N0CALL",                     // Default callsign
    TIMER_30S,                    // 30 seconds
    0,                            // M17 CAN
    0,                            // Voice prompts off
    0,                            // Phonetic spell off
    1,                            // Automatic latch of macro menu enabled
    0,                            // TETRA frequency correction on
    0,                            // NXDN rate: 0 = 4800 bps
    0,                            // not used
    false,                        // Check M17 CAN on RX
    "",                           // Empty M17 destination
    false,                        // Display battery icon
    false,                        // Update RTC with GPS
    "OpenRTX",                    // Default M17 meta text
    0,                            // No TETRA frequency correction learned
#ifdef CONFIG_TETRA
    0,                            // Follow calls
    0,                            // Cell tracking
    0,                            // Alarm beep
    0,                            // Keep the talkgroup filter
    0,                            // Join calls late
    0,                            // Do not save calls
    0,                            // not used
    0,                            // Talkgroup filter: All
#endif
#ifdef CONFIG_ROGER_BEEP
    0,                            // No roger beep
    0,                            // No talk permit tone
#endif
#ifdef CONFIG_SCAN
    0,                            // Scan resumes when the signal has gone
#endif
#ifdef CONFIG_VOX
    1,                            // VOX hang time 1 s
#endif
#ifdef CONFIG_BCAST_FM
    1000,                         // 100.0 MHz
    { 0 },                        // No stations saved
#endif
#ifdef CONFIG_DTMF
    0,                            // # sends DTMF # while transmitting
#endif
#ifdef CONFIG_SETTINGS_NR_GAP
    0,                            // Digital TX deviation trim 0%
    0,                            // Programmable # + 9 key (None)
#endif
#ifdef CONFIG_DMR_RX
    0,                            // Both timeslots
    0,                            // DMR admit always
    0,                            // DMR all TGs
    0,                            // DMR TX group
    0,                            // DMR show encrypted
    0,                            // DMR TX CC independent
    0,                            // Any colour code
#endif
    TIMER_OFF,                    // Display never dimmed
    0,                            // Dimmed to the default level
    0,                            // Started in VFO mode
    0,                            // DMR colour code 1
    0,                            // DMR built-in talkgroup
    0,                            // DMR built-in ID
    0,                            // Programmable # + 1..2 (None)
    0,                            // Programmable # + 3..4 (None)
    0,                            // Programmable # + 5..6 (None)
    0,                            // Programmable # + 7..8 (None)
    0,                            // No calls saved
    0,                            // Battery icon and percentage
    0,                            // not used
    0,                            // Memory scan: the mode in use
    0,                            // TX TOT 180 s
    0,                            // FM BCL off
    0,                            // NXDN any RAN
    0,                            // NXDN trunked calls followed
    0,                            // NXDN encrypted calls shown
    0,                            // NXDN admit always
    0,                            // Scan carrier hold 2s
    0,                            // S-meter bargraph
    0,                            // UI theme classic
    0,                            // NXDN RAN 1 sent
    0,                            // NXDN talkgroup 1 called
    0,                            // NXDN unit ID 1
    0,                            // APRS on 145.175 MHz
    0,                            // P25 any NAC
    0,                            // P25 follow trunk grants
    0,                            // P25 skip encrypted calls
    0,                            // P25 allow list
    0,                            // P25 hang 1.5s
    0,                            // P25 emergency normal
    0,                            // P25 follow UU
    0,                            // not used
    0,                            // YSF any DG-ID
    0,                            // UI theme: 0=Classique, 1=DM32 Dark, 2=UV-K1 F4HWN
    0,                            // P25 TX NAC 0x293
    0,                            // P25 TX talkgroup default
    0,                            // P25 TX radio ID default
    0,                            // YSF TX DG-ID 00
    "",                           // YSF Radio ID default ("00001")
    7,                            // APRS SSID 7
    0,                            // APRS beacon message 0
    0,                            // APRS auto-beacon off
    0,                            // APRS latitude (0 = status only)
    0,                            // APRS longitude
    0,                            // Dual-Watch frequency (0 = off)
    0,                            // Dual-Watch off
    144000000,                    // Range scan lower 144.000 MHz
    148000000,                    // Range scan upper 148.000 MHz
    4,                            // Range scan step 12.5 kHz
    "CQCQCQ",                     // D-STAR UR callsign
    "",                           // D-STAR RPT1 (direct)
    "",                           // D-STAR RPT2 (direct)
    0,                            // APRS symbol /[
    0,                            // APRS path WIDE1-1
    0,                            // P1 short default (Torch)
    0,                            // P1 long default (Monitor)
    0,                            // P2 short default (Replay)
    0,                            // P2 long default (Replay Stop)
    0,                            // Band Scope center (VFO)
    0,                            // Band Scope zoom default
    0,                            // VFO step default (12.5k)
    0,                            // Digital RX boost 0 dB
    0,                            // Digital TX mic Auto
    0,                            // Startup sound on
    0,                            // Key beep off
    0,                            // UI language English
    0,                            // D-STAR reflector 001
    0,                            // D-STAR prefix REF
    0,                            // D-STAR module C
    "",                           // APRS custom comment
    0,                            // DMR Basic Privacy off
    0,                            // Active zone All
    0,                            // DMR Repeater TX off
    0,                            // TETRA TMO+DMO auto
};

/* Programmable # + 1..9 function key actions (4 bits per key: 0..15) */
enum hashKeyAction {
    HKEY_NONE     = 0,
    HKEY_SQL_DN   = 1,
    HKEY_SQL_UP   = 2,
    HKEY_STEP     = 3,
    HKEY_MODE     = 4,
    HKEY_BW       = 5,
    HKEY_POWER    = 6,
    HKEY_SCAN     = 7,
    HKEY_ZONE     = 8,
    HKEY_MONITOR  = 9,
    HKEY_SCOPE    = 10,
    HKEY_BCAST    = 11,
    HKEY_FASTCOPY = 12,
    HKEY_THEME    = 13,
    HKEY_SMETER   = 14,
    HKEY_TORCH    = 15,
    HKEY_COUNT    = 16
};

static inline uint8_t settings_getHashKey(const settings_t *s, uint8_t idx)
{
    switch (idx) {
        case 0: return (uint8_t)(s->hashKey12 & 0x0Fu);
        case 1: return (uint8_t)((s->hashKey12 >> 4) & 0x0Fu);
        case 2: return (uint8_t)(s->hashKey34 & 0x0Fu);
        case 3: return (uint8_t)((s->hashKey34 >> 4) & 0x0Fu);
        case 4: return (uint8_t)(s->hashKey56 & 0x0Fu);
        case 5: return (uint8_t)((s->hashKey56 >> 4) & 0x0Fu);
        case 6: return (uint8_t)(s->hashKey78 & 0x0Fu);
        case 7: return (uint8_t)((s->hashKey78 >> 4) & 0x0Fu);
#ifdef CONFIG_SETTINGS_NR_GAP
        case 8: return (uint8_t)(s->hashKey9 & 0x0Fu);
#endif
        default: return HKEY_NONE;
    }
}

static inline void settings_setHashKey(settings_t *s, uint8_t idx, uint8_t val)
{
    val &= 0x0Fu;
    switch (idx) {
        case 0: s->hashKey12 = (uint8_t)((s->hashKey12 & 0xF0u) | val); break;
        case 1: s->hashKey12 = (uint8_t)((s->hashKey12 & 0x0Fu) | (val << 4)); break;
        case 2: s->hashKey34 = (uint8_t)((s->hashKey34 & 0xF0u) | val); break;
        case 3: s->hashKey34 = (uint8_t)((s->hashKey34 & 0x0Fu) | (val << 4)); break;
        case 4: s->hashKey56 = (uint8_t)((s->hashKey56 & 0xF0u) | val); break;
        case 5: s->hashKey56 = (uint8_t)((s->hashKey56 & 0x0Fu) | (val << 4)); break;
        case 6: s->hashKey78 = (uint8_t)((s->hashKey78 & 0xF0u) | val); break;
        case 7: s->hashKey78 = (uint8_t)((s->hashKey78 & 0x0Fu) | (val << 4)); break;
#ifdef CONFIG_SETTINGS_NR_GAP
        case 8: s->hashKey9  = (uint8_t)((s->hashKey9  & 0xF0u) | val); break;
#endif
        default: break;
    }
}

#endif /* SETTINGS_H */
