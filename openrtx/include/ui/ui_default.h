/*
 * SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 * 
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef UI_DEFAULT_H
#define UI_DEFAULT_H

#include <stdbool.h>
#include "core/state.h"
#include "core/graphics.h"
#include "interfaces/keyboard.h"
#include <stdint.h>
#include "core/event.h"
#include "hwconfig.h"
#include "core/ui.h"
#ifdef CONFIG_SELFTEST
#include "interfaces/selftest.h"

/* Self test results kept for the parts page */
#define SELFTEST_ITEMS 16
#endif

// Maximum menu entry length
#define MAX_ENTRY_LEN 21
// Frequency digits
#define FREQ_DIGITS 7
// Time & Date digits
#define TIMEDATE_DIGITS 10
// Max number of UI events
#define MAX_NUM_EVENTS 16

enum uiScreen
{
    MAIN_VFO = 0,
    MAIN_VFO_INPUT,
    MAIN_MEM,
    MODE_VFO,
    MODE_MEM,
    MENU_TOP,
    MENU_BANK,
    MENU_CHANNEL,
    MENU_CONTACTS,
    MENU_GPS,
    MENU_SETTINGS,
    MENU_BACKUP_RESTORE,
    MENU_BACKUP,
    MENU_RESTORE,
    MENU_INFO,
    MENU_ABOUT,
    SETTINGS_TIMEDATE,
    SETTINGS_TIMEDATE_SET,
    SETTINGS_DISPLAY,
    SETTINGS_GPS,
    SETTINGS_RADIO,
    SETTINGS_M17,
    SETTINGS_FM,
    SETTINGS_ACCESSIBILITY,
    SETTINGS_RESET2DEFAULTS,
    LOW_BAT,
    TETRA_RECENT,
    TETRA_RECENT_DETAIL,
    TETRA_FIELD_TEST,
    SETTINGS_TETRA,
    FAST_COPY,
    SPECTRUM,
    TONE_PICK,
    BCAST_FM,
    TETRA_MESSAGES,
    TETRA_MESSAGE,
    TETRA_ACTIVITY,
    TETRA_ACTIVITY_DETAIL,
    SELF_TEST,
    SETTINGS_DMR,
    CALL_HISTORY,
    CALL_HISTORY_DETAIL,
    SETTINGS_NXDN,
    SETTINGS_REPEATER,
    SPECTRUM_MENU,
    APRS_MENU,
    APRS_LIST,
    APRS_DETAIL,
    APRS_MSGS,
    SETTINGS_P25,
    P25_RECENT,
    SETTINGS_YSF,
    YSF_RECENT,
    SETTINGS_DSTAR,
    DSTAR_RECENT,
    DSTAR_REF_PICK,
    POCSAG_LIST,
    SETTINGS_AM_LAB,
    SETTINGS_HASH_KEYS,
    SETTINGS_POCSAG,
    TETRAPOL_LIST,
    SETTINGS_TETRAPOL,
    MENU_ZONES,
    ZONE_ACTION,
    ZONE_CHANNELS,
    ZONE_NAME,
    DW_MENU,
    RANGE_SCAN_MENU,
    RANGE_SCAN,
    CHEDIT_LIST,
    CHEDIT_ACTION,
    CHEDIT_FORM,
    MODE_PICK,
    UI_SCREEN_COUNT
};

/* The call history (0 on the main screens): the calls saved on the radio,
 * a page a mode (protocols/TETRA/TetraCallStore.h) */
#if defined(CONFIG_REPLAY) && defined(CONFIG_DMR_RX) \
    && defined(CONFIG_TETRA_CALLREC)
#define UI_CALL_HISTORY
#endif

/* FM scan: what it does after stopping on a signal (settings.scanResume) */
enum scanResume
{
    SCAN_RESUME_CARRIER = 0, // Goes on once the signal has gone a while
    SCAN_RESUME_TIME,        // Goes on after a few seconds, signal or not
    SCAN_RESUME_STOP,        // Ends the scan there
    SCAN_RESUME_NUM
};

enum SetRxTx
{
    SET_RX = 0,
    SET_TX
};

// This enum is needed to have item numbers that match
// menu elements even if some elements may be missing (GPS)
enum menuItems
{
    M_SETTINGS = 0,
#ifndef CONFIG_CHLIST
    M_BANK,   /* The channel list has no banks */
#endif
    M_CHANNEL,
    M_CONTACTS,
#ifdef CONFIG_GPS
    M_GPS,
#endif
#ifdef CONFIG_BCAST_FM
    M_BCAST,
#endif
#ifdef CONFIG_SPECTRUM
    M_SPECTRUM,
#endif
#ifdef CONFIG_APRS
    M_APRS,
#endif
    M_DUALWATCH,
#ifdef CONFIG_SCAN
    M_RANGE_SCAN,
#endif
#ifdef CONFIG_MEMCH
    M_CHEDIT,
#endif
    M_ZONES,
#ifdef CONFIG_TETRA
    M_MESSAGES,
    M_ACTIVITY,
#endif
#ifdef CONFIG_SELFTEST
    M_SELF_TEST,
#endif
#ifdef CONFIG_TETRA
    M_FIELD_TEST,
#endif
    M_INFO,
    M_ABOUT
};

enum settingsItems
{
    S_DISPLAY = 0,
#ifdef CONFIG_RTC
    S_TIMEDATE,
#endif
#ifdef CONFIG_GPS
    S_GPS,
#endif
    S_RADIO,
    S_REPEATER,
#ifdef CONFIG_M17
    S_M17,
#endif
    S_FM,
    S_AM,
#ifdef CONFIG_TETRA
    S_TETRA,
#endif
#ifdef CONFIG_DMR_RX
    S_DMR,
#endif
#ifdef CONFIG_NXDN_RX
    S_NXDN,
#endif
#ifdef CONFIG_P25
    S_P25,
#endif
#ifdef CONFIG_YSF
    S_YSF,
#endif
#ifdef CONFIG_DSTAR
    S_DSTAR,
#endif
#ifdef CONFIG_POCSAG
    S_POCSAG,
#endif
#ifdef CONFIG_TETRAPOL
    S_TETRAPOL,
#endif
    S_ACCESSIBILITY,
    S_HASH_KEYS,
    S_RESET2DEFAULTS,
};

enum backupRestoreItems
{
    BR_BACKUP = 0,
    BR_RESTORE
};

enum displayItems
{
#ifdef CONFIG_SCREEN_BRIGHTNESS
    D_BRIGHTNESS = 0,
#endif
#ifdef CONFIG_SCREEN_CONTRAST
    D_CONTRAST,
#endif
    D_TIMER,
    D_DIM_TIMER,
    D_DIM_LEVEL,
    D_BATTERY,
    D_THEME
};

#ifdef CONFIG_GPS
enum settingsGPSItems
{
    G_ENABLED = 0,
#ifdef CONFIG_RTC
    G_SET_TIME,
    G_TIMEZONE
#endif
};
#endif

enum settingsAccessibilityItems
{
    A_MACRO_LATCH = 0,
    A_LEVEL,
    A_PHONETIC,
};

#ifdef CONFIG_TETRA
enum settingsTetraItems
{
    T_FOLLOW = 0,
    T_JOIN,
    T_ROAM,
    T_ALARM_BEEP,
    T_KEEP_FILTER,
    T_LAST_CALL,
#ifdef CONFIG_TETRA_CALLREC
    T_SAVE_CALLS,
#endif
#ifdef CONFIG_TETRA_AFC
    T_AFC,
#endif
    T_CLEAR_IGNORED,
    T_DMO_ONLY,
};
#endif

enum progKeyAction
{
    PKEY_DEFAULT = 0,
    PKEY_TORCH,
    PKEY_MONITOR,
    PKEY_REPLAY,
    PKEY_SCAN,
    PKEY_POWER,
    PKEY_MODE_PICK,
    PKEY_BAND_SCOPE,
    PKEY_LOCK,
    PKEY_DUAL_WATCH,
    PKEY_NONE,
    PKEY_COUNT
};

enum settingsRadioItems
{
    R_OFFSET,
    R_DIRECTION,
    R_POWER,
    R_STEP,
    R_TX_TIMEOUT,
    R_FM_BCL,
    R_AUDIO_EQ,
#ifdef CONFIG_ROGER_BEEP
    R_TALK_PERMIT,
    R_ROGER_BEEP,
#endif
#ifdef CONFIG_VOX
    R_VOX,
    R_VOX_DELAY,
#endif
#ifdef CONFIG_SCAN
    R_SCAN_RESUME,
    R_SCAN_MODES,
    R_SCAN_HOLD,
    R_CLEAR_SKIP,
#endif
    R_ZONE,
    R_SMETER,
    R_NOISE_GATE,
    R_DIG_RX_BOOST,
    R_DIG_MIC_GAIN,
    R_DIG_TX_DEV,
    R_STARTUP_SND,
    R_KEY_BEEP,
    R_P1_SHORT,
    R_P1_LONG,
    R_P2_SHORT,
    R_P2_LONG,
};

enum settingsM17Items
{
    M17_CALLSIGN = 0,
    M17_METATEXT,
    M17_CAN,
    M17_CAN_RX,
#ifdef CONFIG_TETRA_CALLREC
    M17_SAVE_CALLS,
#endif
};

enum settingsFMItems
{
    FM_SQUELCH = 0,
    FM_WIDTH,
    FM_TX_TONE,
    FM_RX_TONE,
    FM_TSQ,
    FM_RF_ATTEN,
#ifdef CONFIG_DTMF
    FM_TX_HASH,
#endif
#ifdef CONFIG_TETRA_CALLREC
    FM_SAVE_CALLS,
#endif
};

enum settingsAmLabItems
{
    AM_SQUELCH = 0,
    AM_RF_FILT,
    AM_LAB_NUM
};

#ifdef CONFIG_POCSAG
enum settingsPocsagItems
{
    POC_BAUD = 0,
    POC_CLEAR_ONLY,
    POC_POLARITY,
    POC_FORMAT,
    POC_RIC,
    POC_MESSAGES,
    POC_CLEAR_HIST,
    POC_NUM
};
#endif

#ifdef CONFIG_TETRAPOL
enum settingsTetrapolItems
{
    TP_FOLLOW = 0,
    TP_SKIP_ENC,
    TP_BAND_PLAN,
    TP_RF_GAIN,
    TP_HISTORY,
    TP_CLEAR_HIST,
    TP_NUM
};
#endif

#ifdef CONFIG_NXDN_RX
enum settingsNxdnItems
{
    NXDN_RATE = 0,
    NXDN_RAN,
    NXDN_FOLLOW,
    NXDN_ENCRYPTED,
#ifdef CONFIG_NXDN_TX
    NXDN_TX_RAN,
    NXDN_TX_TG,
    NXDN_TX_ID,
    NXDN_ADMIT,
#endif
#ifdef CONFIG_TETRA_CALLREC
    NXDN_SAVE_CALLS,
#endif
};
#endif

#ifdef CONFIG_DMR_RX
enum settingsDmrItems
{
    DMR_TIMESLOT = 0,
    DMR_COLOUR_CODE,
    DMR_TG_FILTER,
    DMR_HIDE_ENC,
    DMR_BP_KEY,
#ifdef CONFIG_DMR_TX
    DMR_TX_CC,
    DMR_TX_CC_FOLLOW,
    DMR_TX_TG,
    DMR_TX_TYPE,
    DMR_TX_ID,
    DMR_ADMIT,
    DMR_REPEATER_TX,
#endif
#ifdef CONFIG_TETRA_CALLREC
    DMR_SAVE_CALLS,
#endif
};
#endif

#ifdef CONFIG_P25
enum settingsP25Items
{
    P25_S_NAC = 0,
    P25_S_FOLLOW,
    P25_S_ENC,
    P25_S_TG_LIST,
    P25_S_CLEAR_LO,
    P25_S_HANG,
    P25_S_EMERG,
    P25_S_PRIV,
#ifdef CONFIG_P25_TX
    P25_S_TX_NAC,
    P25_S_TX_TG,
    P25_S_TX_ID,
#endif
};
#endif

#ifdef CONFIG_YSF
enum settingsYsfItems
{
    S_YSF_DGID = 0,
#ifdef CONFIG_YSF_TX
    S_YSF_TX_DGID,
    S_YSF_CALLSIGN,
    S_YSF_RADIO_ID,
#endif
};
#endif

#ifdef CONFIG_DSTAR
enum settingsDstarItems
{
#ifdef CONFIG_DSTAR_TX
    S_DSTAR_CALLSIGN = 0,
    S_DSTAR_HOTSPOT,
    S_DSTAR_UR,
    S_DSTAR_RPT1,
    S_DSTAR_RPT2,
    S_DSTAR_TEXT,
#else
    S_DSTAR_MODE = 0,
#endif
};
#endif

#ifdef CONFIG_APRS
enum aprsMenuItems
{
    APRS_M_START = 0,
    APRS_M_PRESET,
    APRS_M_CUSTOM,
    APRS_M_CALL,
    APRS_M_SSID,
    APRS_M_POS,
    APRS_M_SYM,
    APRS_M_PATH,
    APRS_M_MSG,
    APRS_M_AUTO_BCN,
    APRS_M_NUM
};
#endif

#ifdef CONFIG_MEMCH
/* On-radio Channel Editor actions (Menu > Channel edit) */
enum cheditActions
{
    CHEDIT_ACT_EDIT = 0,
    CHEDIT_ACT_SAVE_VFO,
    CHEDIT_ACT_GOTO,
    CHEDIT_ACT_DELETE,
    CHEDIT_ACT_NUM
};

/* Logical field IDs in CHEDIT_FORM (dynamic rows by channel mode) */
enum cheditField
{
    CHEDIT_F_NAME = 0,
    CHEDIT_F_MODE,
    CHEDIT_F_RX_FREQ,
    CHEDIT_F_TX_FREQ,
    CHEDIT_F_WIDTH,
    CHEDIT_F_POWER,
    CHEDIT_F_RX_ONLY,
    CHEDIT_F_FM_RX_TONE,
    CHEDIT_F_FM_TX_TONE,
    CHEDIT_F_DMR_CC,
    CHEDIT_F_DMR_SLOT,
    CHEDIT_F_DMR_TX_TG,
    CHEDIT_F_NXDN_RAN,
    CHEDIT_F_NXDN_TX_TG,
    CHEDIT_F_P25_NAC,
    CHEDIT_F_YSF_DGID,
    CHEDIT_F_YSF_TX_DGID,
    CHEDIT_F_M17_CAN,
    CHEDIT_F_SAVE
};
#endif

/**
 * Struct containing a set of positions and sizes that get
 * calculated for the selected display size.
 * Using these parameters make the UI automatically adapt
 * To displays of different sizes
 */
typedef struct layout_t
{
    uint16_t hline_h;
    uint16_t top_h;
    uint16_t line1_h;
    uint16_t line2_h;
    uint16_t line3_h;
    uint16_t line3_large_h;
    uint16_t line4_h;
    uint16_t menu_h;
    uint16_t bottom_h;
    uint16_t bottom_pad;
    uint16_t status_v_pad;
    uint16_t horizontal_pad;
    uint16_t text_v_offset;
    point_t top_pos;
    point_t line1_pos;
    point_t line2_pos;
    point_t line3_pos;
    point_t line3_large_pos;
    point_t line4_pos;
    point_t bottom_pos;
    fontSize_t top_font;
    symbolSize_t top_symbol_size;
    fontSize_t line1_font;
    symbolSize_t line1_symbol_size;
    fontSize_t line2_font;
    symbolSize_t line2_symbol_size;
    fontSize_t line3_font;
    symbolSize_t line3_symbol_size;
    fontSize_t line3_large_font;
    fontSize_t line4_font;
    symbolSize_t line4_symbol_size;
    fontSize_t bottom_font;
    fontSize_t input_font;
    fontSize_t menu_font;
    fontSize_t message_font;
} layout_t;

/**
 * This structs contains state variables internal to the
 * UI that need to be kept between executions of the UI
 * This state does not need to be saved on device poweroff
 */
typedef struct ui_state_t
{
    // Index of the currently selected menu entry
    uint8_t menu_selected;
    // If true we can change a menu entry value with UP/DOWN
    bool edit_mode;
    bool input_locked;
    // Variables used for VFO input
    uint8_t input_number;
    uint8_t input_position;
    uint8_t input_set;
    long long last_keypress;
    freq_t new_rx_frequency;
    freq_t new_tx_frequency;
    char new_rx_freq_buf[14];
    char new_tx_freq_buf[14];
    size_t m17_meta_text_scroll_position;
    long long m17_meta_text_last_scroll_tick;
    char new_meta_text[53];
    bool edit_meta_text;
#ifdef CONFIG_RTC
    // Variables used for Time & Date input
    datetime_t new_timedate;
    char new_date_buf[9];
    char new_time_buf[9];
#endif
    char new_callsign[10];
    freq_t new_offset;
    // Memory channel number being typed, 0 digits when none
    uint16_t ch_entry;
    uint8_t ch_entry_digits;
    long long ch_entry_tick;
    // Which state to return to when we exit menu
    uint8_t last_main_state;
    // Menu > Channels: 0 while the modes are listed, else the mode listed
    // plus 1 (its channels)
    uint8_t channel_mode;
    // Call history: the saved call shown, the mode listed, and the screen
    // to go back to
    uint32_t history_seq;
    uint8_t history_mode;
    uint8_t history_back;
#ifdef CONFIG_MEMCH
    // Menu > Channel edit: full on-radio channel editor state
    char new_name[16];
    uint8_t chedit_slot;
    uint8_t chedit_action;
    uint8_t chedit_row;
    bool chedit_delete_armed;
    bool chedit_overwrite_armed;
    bool chedit_naming;
    bool chedit_hex_edit;
    uint16_t chedit_jump;
    uint8_t chedit_jump_digits;
    long long chedit_jump_tick;
#endif
    // Tone picker: TX, RX, or both (TSQ), the kind selected (TP_KIND_...),
    // whether its list is open, the choice selected in it (_ui_tonePick...()),
    // digits typed to jump and when the last one was
    bool tone_pick_tx;
    bool tone_pick_both;
    uint8_t tone_pick_kind;
    bool tone_pick_list;
    uint16_t tone_pick_pos;
    char tone_pick_digits[4];
    long long tone_pick_tick;
    // Mode picker selection
    uint8_t mode_pick_sel;
    // Torch LED state (for top-bar indicator)
    bool torch_on;
#ifdef CONFIG_P25
    // P25 recent calls detail overlay toggle
    bool p25_recent_detail;
#endif
#ifdef CONFIG_DSTAR
    // Compact D-STAR reflector picker state
    uint8_t dstar_ref_field;
    uint8_t dstar_ref_prefix;
    uint16_t dstar_ref_num;
    uint8_t dstar_ref_mod;
#endif
#ifdef CONFIG_TETRA
    // Messages: the one selected or shown, 0 the newest
    uint8_t msg_sel;
    // Activity: the talkgroup selected or shown, 0 the busiest
    uint8_t activity_sel;
#endif
#ifdef CONFIG_SELFTEST
    // Self test: the page (SELFTEST_PAGE_...), the first line shown, the
    // results of the checks, and on the keys page the keys seen so far,
    // the last ones pressed and whether long
    uint8_t selftest_page;
    uint16_t selftest_scroll;
    uint8_t selftest_count;
    struct selftestItem selftest_items[SELFTEST_ITEMS];
    uint32_t selftest_keys_seen;
    uint32_t selftest_keys_last;
    bool selftest_keys_long;
#endif
#ifdef CONFIG_TETRA_CALLREC
    // A saved call's delete waiting for a second long press
    bool saved_delete_armed;
#endif
#ifdef CONFIG_SCAN
    // FM scan: running, its direction (+1 or -1), listening or stopped on a
    // signal, when it last hopped or stopped, when the squelch was last
    // open, checks in a row with the squelch open, and memory channels
    bool scan_on;
    int8_t scan_dir;
    bool scan_stopped;
    long long scan_tick;
    long long scan_heard;
    uint8_t scan_opens;
    uint16_t scan_count;
    uint8_t scan_mode;     // Mode it started in: its channels are scanned
    bool scan_switched;    // The last hop changed the mode: longer settle
    int16_t scan_from_index; // Where it started: memory channel, or ...
    channel_t scan_from;     // ... the VFO channel
    // Custom Range Scanner (Menu > Range scan)
    bool rscan_busy;
    int8_t rscan_dir;
    long long rscan_tick;
    long long rscan_stop_tick;
    channel_t rscan_saved;
    uint8_t rscan_saved_scr;
    uint16_t rscan_tone;
    uint16_t rscan_cand_tone;
    uint8_t rscan_cand_hits;
#endif
#ifdef CONFIG_BCAST_FM
    // Broadcast FM screen: digits of a frequency being typed, a number or
    // arrow key waiting for its release (its long press does more), and a
    // short message ("saved P3") with when it was shown
    char bcast_digits[5];
    uint32_t bcast_pending;
    const char *bcast_note;
    long long bcast_note_tick;
#endif
#ifdef CONFIG_SPECTRUM
    // Spectrum view: the frequency in the middle and the zoom; Band scope:
    // the pan step (0 = Auto, 1..n = freq_steps[idx-1]) and whether it opened
    // the view; the frequency listened to, and the one to give back on leaving
    uint32_t spec_center;
    uint32_t spec_cursor;
    freq_t spec_rx;
    freq_t spec_tx;
    uint8_t spec_zoom;
    uint8_t spec_step_index;
    bool spec_from_menu;
    bool spec_peak_hold;
#endif
#ifdef CONFIG_APRS
    // APRS detail: the station shown, and how many lines it is scrolled
    char aprs_call[10];
    uint8_t aprs_scroll;
    // APRS heard list cursor tracked by callsign
    char aprs_cursor_call[10];
    // APRS messaging inbox & canned reply picker
    uint8_t aprs_msg_sel;
    bool aprs_reply_open;
    uint8_t aprs_reply_sel;
    // APRS lat/lon keypad editor (0=lat, 1=lon)
    uint8_t aprs_pos_field;
    char aprs_pos_buf[12];
    // APRS auto-beacon next tick
    long long aprs_bcn_next_tick;
#endif
    // Dual-Watch / Priority Channel (Menu > Dual watch)
    bool dw_active;
    bool dw_holding;
    freq_t dw_saved_rx;
    freq_t dw_saved_tx;
    long long dw_tick;
#if defined(CONFIG_UI_NO_KEYBOARD)
    uint8_t macro_menu_selected;
#endif // UI_NO_KEYBOARD
}
ui_state_t;

#ifdef CONFIG_SPECTRUM
/* Spectrum view zooms (ui_modes.c): the first is the narrowest */
#define SPECTRUM_ZOOMS 8
#define SPECTRUM_ZOOM_START 3

struct spectrumSweep;

/** @return the distance between the points at a zoom, Hz. */
uint32_t _ui_spectrumStep(uint8_t zoom);

/** @return the strongest point of a sweep, or -1 before the first. */
int _ui_spectrumPeak(const struct spectrumSweep *s);

/** Clear the peak-hold trace (on view/zoom change or toggle). */
void _ui_spectrumPeakClear(void);
#endif

#ifdef CONFIG_APRS
/** @return the aprs_presets[] index of the APRS frequency, -1 for none. */
int _ui_aprsPreset(void);
#endif

#ifdef CONFIG_SELFTEST
/* Self test pages */
enum {
    SELFTEST_PAGE_PARTS = 0, /**< Each part answers or not */
    SELFTEST_PAGE_LIVE,      /**< Signal, battery, audio levels, now */
    SELFTEST_PAGE_KEYS,      /**< Each key, lit once pressed */
    SELFTEST_PAGE_REGS,      /**< Radio chip registers */
    SELFTEST_PAGES
};

/** Draw the self test (ui_menu.c). */
void _ui_drawSelfTest(ui_state_t *ui_state);
#endif

#ifdef CONFIG_TETRA
/* Calls heard and saved, as one list (_ui_callList()) */
#define UI_CALLS_MAX 48

struct uiCall {
    uint8_t mode;      /**< enum opmode */
    uint32_t dst;      /**< Called talkgroup or radio, 0 if unknown; FM:
                            the frequency; M17: the callsign's low 32 bits */
    uint32_t src;      /**< Who talked, 0 if unknown */
    uint16_t dstHi;    /**< M17: the callsigns' high 16 bits */
    uint16_t srcHi;
    bool group;        /**< Group call */
    bool encrypted;    /**< Encryption was signalled */
    bool voice;        /**< Clear speech was heard */
    int8_t recent;     /**< Index in the recent calls, -1 if not there */
    long long tick;    /**< Last heard since power on, 0 if before */
    long long first;   /**< First heard since power on, 0 if not known */
    uint16_t heard;    /**< Transmissions heard, 0 if not known */
    bool saved;        /**< A recording is kept */
    uint32_t seq;      /**< Its number in the store */
    uint32_t frames;   /**< Its frame slots (callStore_slotUs()) */
    uint16_t year;     /**< Its start, network time; 0 if not known */
    uint16_t day;      /**< Day of the year, 0 for 1 January */
    uint32_t sec;      /**< Seconds since midnight */
};

/**
 * The calls of the mode listed (_ui_callListMode()), newest first. TETRA:
 * the calls heard since power on and the calls saved on the radio, as one
 * list, a saved call heard since power on the same row as its call, older
 * saved calls after. The other modes: their saved calls.
 *
 * @param out: the list.
 * @param max: room in it.
 * @return the number of calls.
 */
uint16_t _ui_callList(struct uiCall *out, uint16_t max);

/**
 * One call of _ui_callList().
 *
 * @return false if there are not that many.
 */
bool _ui_callAt(uint16_t n, struct uiCall *out);

/** @return the number of calls in _ui_callList(). */
uint16_t _ui_callCount(void);

/** The mode whose calls are listed (enum opmode); TETRA at first. */
void _ui_callListMode(uint8_t mode);

/** @return the mode whose calls are listed. */
uint8_t _ui_callListModeGet(void);
#endif

/**
 * First row of a list on screen: the list scrolls only when the selection
 * would leave the screen, so moving back up moves the selection bar, not
 * the list.
 *
 * @param sel: selected row.
 * @param rows: rows on the screen.
 * @param count: rows in the list, 0 if not known.
 * @return the first row to draw.
 */
uint16_t _ui_listFirst(uint16_t sel, uint16_t rows, uint16_t count);

extern layout_t layout;
extern state_t last_state;
extern bool    macro_latched;
extern const char *menu_items[];
extern const char *settings_items[];
extern const char *display_items[];
extern const char *settings_gps_items[];
extern const char *settings_radio_items[];
extern const char *settings_m17_items[];
extern const char *settings_fm_items[];
extern const char * settings_accessibility_items[];
#ifdef CONFIG_TETRA
extern const char *settings_tetra_items[];
extern const uint8_t settings_tetra_num;
#endif
/**
 * The Settings menu item on a row: the modes first, the one in use at the
 * top, then the rest.
 *
 * @param row: the row shown.
 * @param mode: the mode in use.
 * @return enum settingsItems.
 */
uint8_t _ui_settingsItemAt(uint8_t row, uint8_t mode);
#ifdef CONFIG_DMR_RX
extern const char *settings_dmr_items[];
extern const uint8_t settings_dmr_num;
#endif
#ifdef CONFIG_NXDN_RX
extern const uint8_t settings_nxdn_num;
#endif
#ifdef CONFIG_P25
extern const char *settings_p25_items[];
extern const uint8_t settings_p25_num;
#endif
#ifdef CONFIG_YSF
extern const char *settings_ysf_items[];
extern const uint8_t settings_ysf_num;
#endif
#ifdef CONFIG_DSTAR
extern const char *settings_dstar_items[];
extern const uint8_t settings_dstar_num;
#endif
#ifdef CONFIG_MEMCH
extern channel_t ui_chedit_ch;
uint8_t _ui_cheditFormCount(void);
uint8_t _ui_cheditFormField(uint8_t row);
#endif
void _ui_freqTyped(char *buf, const ui_state_t *ui);
void _ui_channelCacheInvalidate(void);
void _ui_drawModePick(ui_state_t *ui_state);
const char *_ui_progKeyName(uint8_t action);
#ifdef CONFIG_APRS
void _ui_drawAprsMsgs(ui_state_t *ui_state);
#endif
#ifdef CONFIG_DSTAR
void _ui_drawDstarRefPick(ui_state_t *ui_state);
#endif
extern const char *backup_restore_items[];

/**
 * A channel's FM tone as text: a CTCSS tone, e.g. 88.5, or a DCS code,
 * e.g. D023N (CONFIG_DCS).
 */
void _ui_toneName(char *buf, size_t len, uint8_t index, bool dcs, bool inv);

/**
 * Step an FM tone through the CTCSS tones, then (CONFIG_DCS) the DCS codes,
 * normal then inverted.
 */
void _ui_stepTone(uint8_t *index, bool *dcs, bool *inv, int step);

/*
 * Tone picker: the kind first, then its tones or codes. Every choice has a
 * position: Off, the CTCSS tones, then the DCS codes normal and inverted.
 */

enum {
    TP_KIND_OFF = 0,
    TP_KIND_CTCSS,
    TP_KIND_DCS,     //< CONFIG_DCS
    TP_KIND_DCS_INV, //< CONFIG_DCS
};

/** @return the number of choices. */
uint16_t _ui_tonePickCount(void);

/** @return the number of kinds: Off, CTCSS, with CONFIG_DCS DCS normal and
 * inverted. */
uint8_t _ui_tonePickKinds(void);

/** @return the first position of a kind. */
uint16_t _ui_tonePickStart(uint8_t kind);

/** @return the position after the last of a kind. */
uint16_t _ui_tonePickEnd(uint8_t kind);

/** @return the kind of a position. */
uint8_t _ui_tonePickKind(uint16_t pos);

/** @return the position of a channel's tone setting. */
uint16_t _ui_tonePickPos(bool enabled, uint8_t index, bool dcs, bool inv);

/** The tone setting at a position. */
void _ui_tonePickGet(uint16_t pos, bool *enabled, uint8_t *index, bool *dcs,
                     bool *inv);

/**
 * @param kind: the kind searched.
 * @param digits: digits typed: the whole Hz of a CTCSS tone, or the octal
 * digits of a DCS code.
 * @return the first position of the kind starting with them, or -1.
 */
int _ui_tonePickFind(uint8_t kind, const char *digits);

/** Draw the picker. */
void _ui_drawTonePick(ui_state_t *ui_state);
extern const char *info_items[];
extern const char *authors[];
extern const uint8_t menu_num;
extern const uint8_t settings_num;
extern const uint8_t display_num;
extern const uint8_t settings_gps_num;
extern const uint8_t settings_radio_num;

/**
 * Settings > Radio and Settings > Repeater show the items of
 * enum settingsRadioItems: Repeater the offset and its direction, Radio the
 * others.
 *
 * @param screen: SETTINGS_RADIO or SETTINGS_REPEATER.
 * @param row: the row shown.
 * @return the item, enum settingsRadioItems.
 */
uint8_t _ui_radioItemAt(uint8_t screen, uint8_t row);

/** @return the rows of Settings > Radio or Settings > Repeater */
uint8_t _ui_radioRows(uint8_t screen);
extern const uint8_t settings_m17_num;
extern const uint8_t settings_fm_num;
extern const uint8_t settings_accessibility_num;
extern const uint8_t backup_restore_num;
extern const uint8_t info_num;
extern const uint8_t author_num;
extern const color_t color_black;
extern const color_t color_grey;
extern const color_t color_white;
extern const color_t yellow_fab413;

void _ui_drawSettingsAmLab(ui_state_t *ui_state);
void _ui_drawSettingsHashKeys(ui_state_t *ui_state);
const char *_ui_hashKeyName(uint8_t action);
#ifdef CONFIG_POCSAG
void _ui_drawSettingsPocsag(ui_state_t *ui_state);
#endif
#ifdef CONFIG_TETRAPOL
void _ui_drawSettingsTetrapol(ui_state_t *ui_state);
void _ui_drawTetrapolList(ui_state_t *ui_state);
#endif
const char *ui_autoModeStatus(void);
uint32_t ui_getRxTxTimerSec(bool *isTx);

#endif /* UI_DEFAULT_H */
