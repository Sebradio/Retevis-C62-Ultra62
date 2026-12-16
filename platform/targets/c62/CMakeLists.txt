# SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
#
# SPDX-License-Identifier: GPL-3.0-or-later

#
# CMake configuration file for the Retevis C62 OpenRTX target
#
cmake_minimum_required(VERSION 3.20.0)

zephyr_compile_definitions(PSRAM_CHIP_SIZE=4) # 4MBytes PSRAM!

target_sources(app
  PRIVATE
    ${OPENRTX_ROOT}/platform/mcu/CSK6011B/drivers/delays.c

    ${OPENRTX_ROOT}/platform/drivers/GPIO/gpio_zephyr.c
    ${OPENRTX_ROOT}/platform/drivers/GPIO/gpio_bk4819.c
    ${OPENRTX_ROOT}/platform/drivers/SPI/spi_zephyr.c
    ${OPENRTX_ROOT}/platform/drivers/SPI/spi_zephyr_bus.c
    ${OPENRTX_ROOT}/platform/drivers/I2C/i2c_bitbang.c

    ${OPENRTX_ROOT}/platform/drivers/baseband/BK4819.c
    ${OPENRTX_ROOT}/platform/drivers/baseband/BK1080.c

    ${OPENRTX_ROOT}/platform/drivers/NVM/nvmem_c62.c
    ${OPENRTX_ROOT}/platform/drivers/NVM/eeep.c
    ${OPENRTX_ROOT}/platform/drivers/NVM/flash_zephyr.c

    ${OPENRTX_ROOT}/platform/drivers/display/display_c62.c
    ${OPENRTX_ROOT}/platform/drivers/baseband/radio_C62.cpp
    ${OPENRTX_ROOT}/platform/drivers/keyboard/keyboard_c62.c
    ${OPENRTX_ROOT}/platform/drivers/audio/audio_c62.c
    ${OPENRTX_ROOT}/platform/drivers/audio/csk6_codec.c

    ${OPENRTX_ROOT}/platform/targets/c62/platform.c
    ${OPENRTX_ROOT}/platform/targets/c62/crash_c62.c
    ${OPENRTX_ROOT}/platform/targets/c62/hwconfig.c
    ${OPENRTX_ROOT}/platform/targets/c62/dsp.c
    ${OPENRTX_ROOT}/platform/targets/c62/lsf.c
    ${OPENRTX_ROOT}/platform/targets/c62/selftest_c62.c
)

#
# Experimental RX options, set with e.g.
#   west build -b c62 -d build_c62 . -- -DC62_BASEBAND_DUMP_BAUD=2000000
# CMake caches them in the build directory: pass them again with a new value
# or use a fresh build directory to change them.
#
# C62_WIDE_RX: widest BK4819 RX channel filter in M17 mode (REG_43 0x7e28).
# C62_BASEBAND_DUMP: stream the raw 48 kHz RX audio over the console UART,
#   muting the log. See platform/drivers/audio/baseband_dump_c62.h and
#   scripts/c62_bbdump.py.
# C62_REG43_SWEEP: in M17 RX, cycle REG_43 through test values, each for
#   C62_REG43_SWEEP_MS. Use it with the dump to measure each setting.
#
option(C62_WIDE_RX "Widest BK4819 RX filter in M17 mode" ON)
option(C62_BASEBAND_DUMP "Stream raw RX baseband over UART" OFF)
# C62_REMOTE: remote control over the programming cable, for automated tests
#   (scripts/c62_remote.py). The cable's TX line is the PTT pad, which
#   becomes UART RX: PTT does not work in these builds.
option(C62_REMOTE "Remote control over the programming cable (no PTT)" OFF)
# The C62 programming cables top out at 115200 baud (11.5 kB/s), far below
# the 96 kB/s of a 48 kHz s16 stream: use burst mode there. Streaming needs
# at least 1500000 baud for s16 or 921600 for 12-bit samples.
set(C62_BASEBAND_DUMP_BAUD 115200 CACHE STRING "Baseband dump baud rate")
set(C62_BASEBAND_DUMP_FORMAT 1 CACHE STRING
    "Baseband dump sample format: 1 = s16, 2 = 12-bit packed")
option(C62_BASEBAND_DUMP_BURST
       "Fill 1 MiB of PSRAM, send it, repeat (gapless at any baud rate)" ON)
# C62_BASEBAND_DUMP_TRIGGER: in burst mode, record round and round and send
#   a burst only when the NXDN receiver locks: a few seconds from before the
#   lock and after it. For catching short transmissions.
option(C62_BASEBAND_DUMP_TRIGGER "Baseband dump on an NXDN lock" OFF)
option(C62_REG43_SWEEP "Cycle REG_43 test values in M17 RX" OFF)
# C62_TETRA: TETRA TMO downlink and DMO receive mode ("T" under key 5), decoded with
#   libtetra, which west fetches to modules/lib/libtetra.
option(C62_TETRA "TETRA receive mode" ON)
# C62_TETRA_IF_DC_FILTER: keep the BK4819 RX IF DC filter on in T mode (the
#   flat audio mode bypasses it). OFF to compare.
option(C62_TETRA_IF_DC_FILTER "BK4819 RX IF DC filter in TETRA mode" ON)
# C62_TETRA_SPEECH: play clear TETRA speech with OpenACELP, which west
#   fetches to modules/lib/openacelp.
option(C62_TETRA_SPEECH "TETRA speech with OpenACELP" ON)
# C62_TETRA_FOLLOW: follow calls to the traffic carriers of a trunked cell
#   (openrtx/include/protocols/TETRA/TetraFollow.h). OFF to stay on the
#   tuned main carrier.
option(C62_TETRA_FOLLOW "TETRA call following" ON)
# C62_TETRA_ROAM: move to the best cell of the network as the radio moves
#   (openrtx/include/protocols/TETRA/TetraRoam.h), and search the network's
#   carriers when the signal is lost. OFF to stay on the tuned frequency.
option(C62_TETRA_ROAM "TETRA cell tracking" ON)
# C62_TETRA_LOG: a text line for each thing the TETRA receiver decodes or
#   decides (lock, cell, calls, retunes, cell moves) on the console UART,
#   at 115200 baud, and the last C62_TETRA_LOG_HISTORY bytes of them kept in
#   PSRAM, sent with side key + 0. See openrtx/include/protocols/TETRA/
#   TetraLog.h and scripts/c62_log.py. It uses the same UART as
#   C62_BASEBAND_DUMP: build with one or the other.
option(C62_TETRA_LOG "TETRA receive log over UART" ON)
# C62_PCLINK: send what the speaker plays (8 kHz IMA ADPCM) and what is being
#   received (mode, talkgroup, names...) to a computer over the programming
#   cable, between the TETRA log's lines, for a page in the browser
#   (platform/targets/c62/pclink_c62.h). Needs C62_TETRA_LOG, which sends it.
#   The computer can change the mode too: its commands come in on the PTT
#   pad, which stays the PTT while the button is pressed.
option(C62_PCLINK "Speaker audio and call status to a PC over the cable" ON)
set(C62_TETRA_LOG_HISTORY 65536 CACHE STRING
    "TETRA log kept in PSRAM, bytes")
# C62_DMR: DMR receive mode ("D" after T under key 5): who calls whom on each
#   timeslot, from the link control (openrtx/include/protocols/DMR/
#   DmrLink.h). Receive only. Its log lines go to the TETRA log
#   (C62_TETRA_LOG).
option(C62_DMR "DMR receive mode" ON)
# C62_DMR_VOICE: play DMR speech, AMBE+2, decoded by mbelib-neo
#   (lib/mbelib-neo, DmrSpeech.h). Off by default and left out of the release
#   binaries: executables built from it may be covered by patents
#   (lib/mbelib-neo/README.OpenRTX). Needs C62_DMR.
option(C62_DMR_VOICE "DMR speech, with mbelib-neo (see lib/mbelib-neo)" OFF)
# C62_DMR_TX: DMR transmit test. PTT in D mode sends a call (header,
#   voice superframes, terminator), the microphone's speech encoded by
#   mbelib-neo with C62_DMR_VOICE, else silence, to C62_DMR_TX_TG from
#   C62_DMR_TX_SRC on colour code 1, carrier on throughout, at the channel's
#   power (OpMode_DMR.cpp), on any frequency: staying within your licence
#   is up to you. Needs C62_DMR. Off by default.
option(C62_DMR_TX "DMR transmit test" OFF)
# C62_NXDN: NXDN48 receive mode ("N" after D under key 5), conventional:
#   who calls whom and the RAN (openrtx/include/protocols/NXDN/NxdnLink.h),
#   and the speech with C62_DMR_VOICE (the same AMBE+2 decoder). On a
#   NEXEDGE Type-C control channel it follows the voice calls to their
#   traffic channels (NxdnTrunk.h). Receive only. Needs C62_DMR.
option(C62_NXDN "NXDN receive mode" ON)
# C62_NXDN_TX: NXDN48 transmit test. PTT in N mode, on a channel that
#   transmits (or VFO), sends a conventional group call: header, voice
#   frames, TX_REL, to the talkgroup, from the unit ID and on the RAN of
#   Settings > NXDN; the speech as DMR's (C62_DMR_VOICE), else silence. Not
#   on a trunked control channel. Needs C62_NXDN and C62_DMR_TX. Off by
#   default; staying within your licence is up to you.
option(C62_NXDN_TX "NXDN transmit test" OFF)
# C62_P25: P25 Phase 1 FDMA receive mode ("P" after N under key 5),
#   conventional and trunked (openrtx/include/protocols/P25/P25Link.h).
#   Receive only. Its log lines go to the TETRA log (C62_TETRA_LOG).
option(C62_P25 "P25 Phase 1 receive mode" ON)
# C62_P25_TRUNK: follow Phase 1 trunked voice grants from control channel
#   TSBKs/MBTs (openrtx/include/protocols/P25/P25Trunk.h). Needs C62_P25.
option(C62_P25_TRUNK "P25 Phase 1 trunk following" ON)
# C62_P25_VOICE: play P25 IMBE speech, decoded by mbelib-neo
#   (lib/mbelib-neo, P25Speech.h). Off by default and left out of the
#   release binaries: executables built from it may be covered by patents
#   (lib/mbelib-neo/README.OpenRTX). Needs C62_P25.
option(C62_P25_VOICE "P25 IMBE speech, with mbelib-neo (see lib/mbelib-neo)" OFF)
option(C62_P25_TX "P25 Phase 1 conventional transmit" OFF)
# C62_YSF: Yaesu System Fusion (YSF) receive mode ("Y" after P under key 5),
#   C4FM 4800 baud (openrtx/include/protocols/YSF/YsfLink.h). Receive only
#   unless C62_YSF_TX is enabled. Its log lines go to the TETRA log.
option(C62_YSF "YSF receive mode" ON)
# C62_YSF_VOICE: play YSF AMBE/IMBE speech, decoded by mbelib-neo
#   (lib/mbelib-neo, YsfSpeech.h). Off by default and left out of the release
#   binaries: executables built from it may be covered by patents
#   (lib/mbelib-neo/README.OpenRTX). Needs C62_YSF.
option(C62_YSF_VOICE "YSF AMBE/IMBE speech, with mbelib-neo" OFF)
option(C62_YSF_TX "YSF DN transmit" OFF)
# C62_DSTAR: D-STAR DV 4800 baud GMSK receive mode ("S" after Y under key 5).
option(C62_DSTAR "D-STAR DV receive mode" ON)
option(C62_DSTAR_VOICE "D-STAR AMBE 3600x2400 speech, with mbelib-neo" OFF)
option(C62_DSTAR_TX "D-STAR DV transmit" OFF)
set(C62_DMR_TX_SRC 37271 CACHE STRING "DMR transmit test: this radio's ID")
set(C62_DMR_TX_TG 37270 CACHE STRING "DMR transmit test: talkgroup called")
set(C62_REG43_SWEEP_MS 1400 CACHE STRING "REG_43 sweep dwell time, ms")
# C62_CHANNELS: also build the channel list image build_c62/zephyr/
#   channels.bin from this list, to flash at 0x2c0000 next to the firmware.
#   The firmware reads whichever image is flashed there: one firmware for
#   every list. Format: platform/drivers/CPS/cps_io_builtin.c and
#   openrtx/include/protocols/TETRA/TetraIds.h; scripts/chlist.py builds
#   images without CMake. Relative to the OpenRTX directory, e.g.
#   scripts/c62/channels/ttc_tetra.h. Empty: no image built.
set(C62_CHANNELS "" CACHE STRING "Channel list to build channels.bin from")

if(C62_WIDE_RX)
  target_compile_definitions(app PRIVATE C62_WIDE_RX)
endif()
if(C62_REG43_SWEEP)
  target_compile_definitions(app PRIVATE C62_REG43_SWEEP
                             C62_REG43_SWEEP_MS=${C62_REG43_SWEEP_MS})
endif()
if(C62_REMOTE AND NOT C62_BASEBAND_DUMP)
  message(FATAL_ERROR "C62_REMOTE needs C62_BASEBAND_DUMP: its replies are "
                      "dump control packets")
endif()
if(C62_REMOTE)
  target_sources(app PRIVATE ${OPENRTX_ROOT}/platform/drivers/audio/c62_remote.c)
  target_compile_definitions(app PRIVATE C62_REMOTE)
endif()
if(C62_BASEBAND_DUMP)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/platform/drivers/audio/baseband_dump_c62.c)
  target_compile_definitions(app PRIVATE C62_BASEBAND_DUMP
    C62_BASEBAND_DUMP_BAUD=${C62_BASEBAND_DUMP_BAUD}
    C62_BASEBAND_DUMP_FORMAT=${C62_BASEBAND_DUMP_FORMAT})
  if(C62_BASEBAND_DUMP_BURST)
    target_compile_definitions(app PRIVATE C62_BASEBAND_DUMP_BURST=1)
  else()
    target_compile_definitions(app PRIVATE C62_BASEBAND_DUMP_BURST=0)
  endif()
  if(C62_BASEBAND_DUMP_TRIGGER)
    target_compile_definitions(app PRIVATE C62_BASEBAND_DUMP_TRIGGER)
  endif()
endif()
if(C62_TETRA)
  set(C62_LIBTETRA ${WEST_TOPDIR}/modules/lib/libtetra)
  if(NOT EXISTS ${C62_LIBTETRA}/CMakeLists.txt)
    message(FATAL_ERROR "libtetra not found in ${C62_LIBTETRA}: run "
                        "'west update --group-filter +csk6', or build with "
                        "-DC62_TETRA=OFF")
  endif()
  # Downlink receiver only: no uplink recognition or decoding, which would
  # cost CPU time while searching for a cell
  set(TETRA_UPLINK_DETECT OFF)
  set(TETRA_UPLINK_DECODE OFF)
  add_subdirectory(${C62_LIBTETRA} ${CMAKE_BINARY_DIR}/libtetra)
  # Build it with the Zephyr compiler flags (CPU, FPU, ABI), without a link
  # dependency on zephyr_interface: libtetra may export its target
  target_compile_options(tetra PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_COMPILE_OPTIONS>)
  target_compile_definitions(tetra PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_COMPILE_DEFINITIONS>)
  target_include_directories(tetra PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_INCLUDE_DIRECTORIES>)
  target_include_directories(tetra SYSTEM PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_SYSTEM_INCLUDE_DIRECTORIES>)
  target_link_libraries(app PRIVATE tetra)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/TetraActivity.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/TetraCalls.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/TetraBurst.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/TetraDemod.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/TetraFilter.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/TetraFocus.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/TetraFollow.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/TetraIds.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/TetraRoam.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/TetraStatus.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/TetraConfig.c
    ${OPENRTX_ROOT}/openrtx/src/rtx/OpMode_TETRA.cpp)
  target_compile_definitions(app PRIVATE CONFIG_TETRA)
  if(C62_TETRA_IF_DC_FILTER)
    target_compile_definitions(app PRIVATE C62_TETRA_IF_DC_FILTER)
  endif()
  if(C62_TETRA_FOLLOW)
    target_compile_definitions(app PRIVATE CONFIG_TETRA_FOLLOW)
  endif()
  if(C62_TETRA_ROAM)
    target_compile_definitions(app PRIVATE CONFIG_TETRA_ROAM)
  endif()
  if(C62_TETRA_LOG)
    if(C62_BASEBAND_DUMP)
      message(FATAL_ERROR "C62_TETRA_LOG and C62_BASEBAND_DUMP both use the "
                          "console UART: build with -DC62_BASEBAND_DUMP=OFF "
                          "for the log or -DC62_TETRA_LOG=OFF for the dump")
    endif()
    target_sources(app PRIVATE
      ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/TetraLog.c
      ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/TetraLogEvents.c
      ${OPENRTX_ROOT}/platform/targets/c62/tetra_log_c62.c)
    target_compile_definitions(app PRIVATE CONFIG_TETRA_LOG
      C62_TETRA_LOG_HISTORY=${C62_TETRA_LOG_HISTORY})
    if(C62_PCLINK)
      target_sources(app PRIVATE
        ${OPENRTX_ROOT}/platform/targets/c62/pclink_c62.c)
      target_compile_definitions(app PRIVATE C62_PCLINK)
      # Commands from the computer on the PTT pad; C62_REMOTE has it already
      if(NOT C62_REMOTE)
        target_sources(app PRIVATE
          ${OPENRTX_ROOT}/platform/targets/c62/pclink_cmd_c62.c
          ${OPENRTX_ROOT}/platform/targets/c62/pclink_settings_c62.c
          ${OPENRTX_ROOT}/platform/targets/c62/pclink_tx_c62.c)
        target_compile_definitions(app PRIVATE C62_PCLINK_CMD
                                   CONFIG_REMOTE_AUDIO)
      endif()
    endif()
  endif()

  if(C62_TETRA_SPEECH)
    set(C62_OPENACELP ${WEST_TOPDIR}/modules/lib/openacelp)
    if(NOT EXISTS ${C62_OPENACELP}/src/oa_tables_tetra.c)
      message(FATAL_ERROR "OpenACELP not found in ${C62_OPENACELP}: run "
                          "'west update --group-filter +csk6', or build with "
                          "-DC62_TETRA_SPEECH=OFF")
    endif()
    target_sources(app PRIVATE
      ${C62_OPENACELP}/src/oa_dsp.c
      ${C62_OPENACELP}/src/oa_bits.c
      ${C62_OPENACELP}/src/oa_dec.c
      ${C62_OPENACELP}/src/oa_tables_tetra.c)
    target_include_directories(app PRIVATE
      ${C62_OPENACELP}/include ${C62_OPENACELP}/src)
    target_compile_definitions(app PRIVATE CONFIG_TETRA_SPEECH)
    # Calls saved on the radio: the speech decoder plays them back
    target_sources(app PRIVATE
      ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/TetraCallRec.c)
    target_compile_definitions(app PRIVATE CONFIG_TETRA_CALLREC)
  endif()
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openrtx/src/protocols/TETRA/TetraSpeech.c)
endif()

# FM channels saved on the radio, after the channel list's (core/memch.h,
# stored by platform/drivers/NVM/nvmem_c62.c)
target_compile_definitions(app PRIVATE CONFIG_MEMCH)

# What is changed of a memory channel in the settings kept (core/chedits.h)
target_sources(app PRIVATE ${OPENRTX_ROOT}/openrtx/src/core/chedits.c)
target_compile_definitions(app PRIVATE CONFIG_CHEDITS)
target_sources(app PRIVATE ${OPENRTX_ROOT}/openrtx/src/core/zones.c)

# FM fast copy (CONFIG_FAST_COPY in hwconfig.h)
target_sources(app PRIVATE ${OPENRTX_ROOT}/openrtx/src/core/fast_copy.c)
target_sources(app PRIVATE ${OPENRTX_ROOT}/openrtx/src/core/spectrum.c)
# APRS receive (CONFIG_APRS in hwconfig.h)
target_sources(app PRIVATE
  ${OPENRTX_ROOT}/openrtx/src/core/aprs.c
  ${OPENRTX_ROOT}/openrtx/src/rtx/OpMode_APRS.cpp
  ${OPENRTX_ROOT}/openrtx/src/protocols/APRS/Afsk.c
  ${OPENRTX_ROOT}/openrtx/src/protocols/APRS/Ax25.c)
# POCSAG receive (CONFIG_POCSAG in hwconfig.h)
target_sources(app PRIVATE
  ${OPENRTX_ROOT}/openrtx/src/protocols/POCSAG/Pocsag.c
  ${OPENRTX_ROOT}/openrtx/src/rtx/OpMode_POCSAG.cpp)
# TETRAPOL receive + RP-CELP voice (CONFIG_TETRAPOL in hwconfig.h)
target_sources(app PRIVATE
  ${OPENRTX_ROOT}/openrtx/src/protocols/TETRAPOL/Tetrapol.c
  ${OPENRTX_ROOT}/openrtx/src/protocols/TETRAPOL/TetrapolRpcelp.c
  ${OPENRTX_ROOT}/openrtx/src/rtx/OpMode_TETRAPOL.cpp)
target_sources(app PRIVATE ${OPENRTX_ROOT}/openrtx/src/core/bcast.c)
target_sources(app PRIVATE ${OPENRTX_ROOT}/openrtx/src/core/replay.c)
target_sources(app PRIVATE ${OPENRTX_ROOT}/openrtx/src/core/dtmf.c)
target_sources(app PRIVATE ${OPENRTX_ROOT}/openrtx/src/core/startup_sound.c)

if(C62_NXDN AND NOT C62_DMR)
  message(FATAL_ERROR "C62_NXDN requires C62_DMR=ON")
endif()
if(C62_NXDN_TX AND NOT (C62_DMR AND C62_DMR_TX AND C62_NXDN))
  message(FATAL_ERROR "C62_NXDN_TX requires C62_DMR=ON, C62_DMR_TX=ON, and C62_NXDN=ON")
endif()

if(C62_DMR)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/DmrFec.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/DmrDemod.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/DmrLink.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/DmrStatus.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/DmrVoice.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/DmrSpeech.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/DmrCrypt.c
    ${OPENRTX_ROOT}/openrtx/src/rtx/OpMode_DMR.cpp)
  target_compile_definitions(app PRIVATE CONFIG_DMR_RX)
  if(C62_NXDN)
    target_sources(app PRIVATE
      ${OPENRTX_ROOT}/openrtx/src/protocols/NXDN/NxdnDemod.c
      ${OPENRTX_ROOT}/openrtx/src/protocols/NXDN/NxdnCoding.c
      ${OPENRTX_ROOT}/openrtx/src/protocols/NXDN/NxdnLink.c
      ${OPENRTX_ROOT}/openrtx/src/protocols/NXDN/NxdnStatus.c
      ${OPENRTX_ROOT}/openrtx/src/protocols/NXDN/NxdnTrunk.c
      ${OPENRTX_ROOT}/openrtx/src/rtx/OpMode_NXDN.cpp)
    target_compile_definitions(app PRIVATE CONFIG_NXDN_RX)
  endif()
  if(C62_DMR_TX)
    target_sources(app PRIVATE
      ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/DmrTx.c
      ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/DmrMod.c)
    if(C62_NXDN AND C62_NXDN_TX)
      target_sources(app PRIVATE
        ${OPENRTX_ROOT}/openrtx/src/protocols/NXDN/NxdnTx.c)
      target_compile_definitions(app PRIVATE CONFIG_NXDN_TX)
    endif()
    target_compile_definitions(app PRIVATE CONFIG_DMR_TX
      C62_DMR_TX_SRC=${C62_DMR_TX_SRC} C62_DMR_TX_TG=${C62_DMR_TX_TG})
  endif()
endif()

if((C62_DMR AND C62_DMR_TX) OR (C62_P25 AND C62_P25_TX)
   OR (C62_YSF AND C62_YSF_TX) OR (C62_DSTAR AND C62_DSTAR_TX))
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openrtx/src/protocols/DMR/DmrTxVoice.c)
endif()

if(C62_P25)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openrtx/src/protocols/P25/P25Fec.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/P25/P25Demod.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/P25/P25Link.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/P25/P25Status.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/P25/P25Speech.c
    ${OPENRTX_ROOT}/openrtx/src/rtx/OpMode_P25.cpp)
  target_compile_definitions(app PRIVATE CONFIG_P25)
  if(C62_P25_TRUNK)
    target_sources(app PRIVATE
      ${OPENRTX_ROOT}/openrtx/src/protocols/P25/P25Trunk.c)
    target_compile_definitions(app PRIVATE CONFIG_P25_TRUNK)
  endif()
  if(C62_P25_VOICE)
    target_compile_definitions(app PRIVATE CONFIG_P25_VOICE)
  endif()
  if(C62_P25_TX)
    target_sources(app PRIVATE
      ${OPENRTX_ROOT}/openrtx/src/protocols/P25/P25Tx.c)
    target_compile_definitions(app PRIVATE CONFIG_P25_TX)
  endif()
endif()

if(C62_YSF)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openrtx/src/protocols/YSF/YsfFec.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/YSF/YsfDemod.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/YSF/YsfLink.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/YSF/YsfStatus.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/YSF/YsfSpeech.c
    ${OPENRTX_ROOT}/openrtx/src/rtx/OpMode_YSF.cpp)
  target_compile_definitions(app PRIVATE CONFIG_YSF)
  if(C62_YSF_VOICE)
    target_compile_definitions(app PRIVATE CONFIG_YSF_VOICE)
  endif()
  if(C62_YSF_TX)
    target_sources(app PRIVATE
      ${OPENRTX_ROOT}/openrtx/src/protocols/YSF/YsfTx.c)
    target_compile_definitions(app PRIVATE CONFIG_YSF_TX)
  endif()
endif()

if(C62_DSTAR)
  target_sources(app PRIVATE
    ${OPENRTX_ROOT}/openrtx/src/protocols/DSTAR/DstarFec.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/DSTAR/DstarDemod.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/DSTAR/DstarLink.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/DSTAR/DstarStatus.c
    ${OPENRTX_ROOT}/openrtx/src/protocols/DSTAR/DstarSpeech.c
    ${OPENRTX_ROOT}/openrtx/src/rtx/OpMode_DSTAR.cpp)
  target_compile_definitions(app PRIVATE CONFIG_DSTAR)
  if(C62_DSTAR_VOICE)
    target_compile_definitions(app PRIVATE CONFIG_DSTAR_VOICE)
  endif()
  if(C62_DSTAR_TX)
    target_sources(app PRIVATE
      ${OPENRTX_ROOT}/openrtx/src/protocols/DSTAR/DstarTx.c)
    target_compile_definitions(app PRIVATE CONFIG_DSTAR_TX)
  endif()
endif()

if((C62_DMR AND C62_DMR_VOICE) OR (C62_P25 AND C62_P25_VOICE)
   OR (C62_YSF AND C62_YSF_VOICE) OR (C62_DSTAR AND C62_DSTAR_VOICE))
  # mbelib-neo's AMBE+2 and IMBE decoders and the FFT they use
  # (lib/mbelib-neo/README.OpenRTX): built for speed, their allocations,
  # DCT caches, and shared speech buffers in PSRAM/DTCM
  set(MBELIB_NEO ${OPENRTX_ROOT}/lib/mbelib-neo)
  set(MBELIB_SOURCES
      ${MBELIB_NEO}/src/core/mbelib.c
      ${MBELIB_NEO}/src/core/mbe_voiced.c
      ${MBELIB_NEO}/src/core/mbe_pcm_convert.c
      ${MBELIB_NEO}/src/core/mbe_adaptive.c
      ${MBELIB_NEO}/src/core/mbe_subframe.c
      ${MBELIB_NEO}/src/core/mbe_unvoiced_fft.c
      ${MBELIB_NEO}/src/core/mbe_cpu.c
      ${MBELIB_NEO}/src/ambe/ambe3600x2450.c
      ${MBELIB_NEO}/src/ambe/ambe3600x2400.c
      ${MBELIB_NEO}/src/ambe/dstar_frame.c
      ${MBELIB_NEO}/src/ambe/ambe_common.c
      ${MBELIB_NEO}/src/ecc/ecc.c
      ${MBELIB_NEO}/src/ecc/ecc_const.c
      ${MBELIB_NEO}/src/ecc/ecc_soft.c
      ${MBELIB_NEO}/src/ecc/ecc_soft_search.c
      ${MBELIB_NEO}/src/imbe/imbe7200x4400.c
      ${MBELIB_NEO}/pffft/src/pffft.c
      ${MBELIB_NEO}/pffft/src/pffft_common.c
      ${MBELIB_NEO}/openrtx_alloc.c
  )
  # With DMR/YSF/P25 transmit, build the mbelib-neo speech encoders
  set(C62_ANY_TX_VOICE OFF)
  if((C62_DMR AND C62_DMR_VOICE AND C62_DMR_TX)
     OR (C62_YSF AND C62_YSF_VOICE AND C62_YSF_TX)
     OR (C62_P25 AND C62_P25_VOICE AND C62_P25_TX)
     OR (C62_DSTAR AND C62_DSTAR_VOICE AND C62_DSTAR_TX))
    set(C62_ANY_TX_VOICE ON)
    list(APPEND MBELIB_SOURCES
        ${MBELIB_NEO}/src/ambe/ambe3600x2450_enc.c
        ${MBELIB_NEO}/src/ambe/ambe3600x2400_enc.c
        ${MBELIB_NEO}/src/ambe/ambe_encoder.c
        ${MBELIB_NEO}/src/ambe/ambe_enc_search.c
        ${MBELIB_NEO}/src/core/mbe_encoder.c
        ${MBELIB_NEO}/src/core/mbe_speech_analysis.c
        ${MBELIB_NEO}/src/core/mbe_tone_detect.c
        ${MBELIB_NEO}/src/core/mbe_tone_fit.c)
    if(C62_P25 AND C62_P25_VOICE AND C62_P25_TX)
      list(APPEND MBELIB_SOURCES
          ${MBELIB_NEO}/src/imbe/imbe7200x4400_enc.c)
    endif()
  endif()
  # In single precision (openrtx_float.h): its doubles ran in software on
  # the single-precision FPU, 70% of the decoder's time. Not PFFFT, which
  # takes long double for its twiddles, once, and has no doubles to share
  set(MBELIB_DOUBLE_SOURCES
      ${MBELIB_NEO}/pffft/src/pffft.c
      ${MBELIB_NEO}/pffft/src/pffft_common.c
      ${MBELIB_NEO}/openrtx_alloc.c)
  set(MBELIB_FLOAT_SOURCES ${MBELIB_SOURCES})
  list(REMOVE_ITEM MBELIB_FLOAT_SOURCES ${MBELIB_DOUBLE_SOURCES})
  set_source_files_properties(${MBELIB_FLOAT_SOURCES} PROPERTIES
    COMPILE_OPTIONS
      "-include;${MBELIB_NEO}/openrtx_float.h;-fsingle-precision-constant")
  # A library of its own, so that its options apply to its sources only;
  # with the Zephyr compiler flags, as libtetra
  add_library(mbelib_neo STATIC ${MBELIB_SOURCES})
  add_dependencies(mbelib_neo
    syscall_list_h_target driver_validation_h_target kobj_types_h_target)
  target_compile_options(mbelib_neo PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_COMPILE_OPTIONS>
    -O2 -w -include ${MBELIB_NEO}/openrtx_alloc.h
    # Speed on the C62 (11 ms a frame before): fused multiply-adds, which
    # -std=c99 (ISO) leaves off, and sqrtf() as the FPU's instruction
    # rather than a call that sets errno; the last bits of rounding change
    -ffp-contract=fast -fno-math-errno)
  target_compile_definitions(mbelib_neo PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_COMPILE_DEFINITIONS>
    MBE_OPENRTX MBE_STATIC PFFFT_STATIC_DEFINE PFFFT_SIMD_DISABLE=1)
  target_include_directories(mbelib_neo PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_INCLUDE_DIRECTORIES>
    ${MBELIB_NEO}/include
    ${MBELIB_NEO}/src/internal
    ${MBELIB_NEO}/pffft/include
    ${MBELIB_NEO}/pffft/include/pffft
    ${MBELIB_NEO}/pffft/src)
  target_include_directories(mbelib_neo SYSTEM PRIVATE
    $<TARGET_PROPERTY:zephyr_interface,INTERFACE_SYSTEM_INCLUDE_DIRECTORIES>)
  target_link_libraries(app PRIVATE mbelib_neo)
  target_include_directories(app PRIVATE ${MBELIB_NEO}/include)
  target_compile_definitions(app PRIVATE MBE_STATIC)
  if(C62_DMR AND C62_DMR_VOICE)
    target_compile_definitions(app PRIVATE CONFIG_DMR_VOICE)
  endif()
  if(C62_ANY_TX_VOICE)
    target_compile_definitions(mbelib_neo PRIVATE MBE_OPENRTX_ENCODER)
    target_compile_definitions(app PRIVATE CONFIG_DMR_TX_VOICE)
    if(C62_P25 AND C62_P25_VOICE AND C62_P25_TX)
      target_compile_definitions(app PRIVATE CONFIG_P25_TX_VOICE)
    endif()
    if(C62_DSTAR AND C62_DSTAR_VOICE AND C62_DSTAR_TX)
      target_compile_definitions(app PRIVATE CONFIG_DSTAR_TX_VOICE)
    endif()
  endif()
endif()

# Channels and TETRA names come from the channel list image in flash
target_sources(app PRIVATE
  ${OPENRTX_ROOT}/openrtx/src/core/chlist.c
  ${OPENRTX_ROOT}/platform/drivers/CPS/cps_io_builtin.c)
target_compile_definitions(app PRIVATE CONFIG_CHLIST)

if(C62_CHANNELS)
  get_filename_component(C62_CHANNELS_FILE ${C62_CHANNELS} ABSOLUTE
                         BASE_DIR ${OPENRTX_ROOT})
  if(NOT EXISTS ${C62_CHANNELS_FILE})
    message(FATAL_ERROR "C62_CHANNELS: ${C62_CHANNELS_FILE} not found")
  endif()
  set(C62_CHANNELS_BIN ${CMAKE_BINARY_DIR}/zephyr/channels.bin)
  # 0x10000: size of channel_list_partition in c62.dts
  add_custom_command(
    OUTPUT ${C62_CHANNELS_BIN}
    COMMAND ${PYTHON_EXECUTABLE} ${OPENRTX_ROOT}/scripts/chlist.py
            ${C62_CHANNELS_FILE} -o ${C62_CHANNELS_BIN} --max-size 0x10000
    DEPENDS ${C62_CHANNELS_FILE} ${OPENRTX_ROOT}/scripts/chlist.py
    COMMENT "Channel list image channels.bin")
  add_custom_target(c62_channels ALL DEPENDS ${C62_CHANNELS_BIN})
endif()

message(STATUS "C62: wide RX ${C62_WIDE_RX}, DMR ${C62_DMR} "
               "(voice ${C62_DMR_VOICE}, tx ${C62_DMR_TX}), NXDN ${C62_NXDN} "
               "(tx ${C62_NXDN_TX}), P25 ${C62_P25} "
               "(trunk ${C62_P25_TRUNK}, voice ${C62_P25_VOICE}, tx ${C62_P25_TX}), "
               "YSF ${C62_YSF} (voice ${C62_YSF_VOICE}, tx ${C62_YSF_TX}), "
               "DSTAR ${C62_DSTAR} (voice ${C62_DSTAR_VOICE}, tx ${C62_DSTAR_TX}), "
               "TETRA ${C62_TETRA} "
               "(speech ${C62_TETRA_SPEECH}, follow ${C62_TETRA_FOLLOW}, "
               "roam ${C62_TETRA_ROAM}), REG_43 sweep ${C62_REG43_SWEEP}, "
               "baseband dump ${C62_BASEBAND_DUMP} "
               "(${C62_BASEBAND_DUMP_BAUD} baud, format "
               "${C62_BASEBAND_DUMP_FORMAT}, burst ${C62_BASEBAND_DUMP_BURST}), "
               "channels '${C62_CHANNELS}'")

add_subdirectory(services)
zephyr_library_link_libraries(lsf_client)
zephyr_linker_sources(DATA_SECTIONS lsf_service.ld)

target_include_directories(app
  PRIVATE
    ${OPENRTX_ROOT}/platform/targets/c62
)

target_compile_definitions(app PRIVATE PLATFORM_C62)

# C62-only integer printf wrap: saves ~13 KB flash (no %f/%e/%g in C62 code)
zephyr_ld_options(
  -Wl,--wrap=snprintf
  -Wl,--wrap=vsnprintf
  -Wl,--wrap=sprintf
)

#
# DSP firmware, flashed separately at 0x100000 (dsp_firmware partition). The
# firmware does not boot without it, and it must match the audio code, so the
# build pins one image by hash: by default it is downloaded from OpenRTX's
# lsf-zephyr-sdk, or C62_DSP_FIRMWARE (CMake or environment variable) gives a
# local copy for offline builds. Either way it ends up next to zephyr.bin.
#
set(C62_DSP_FIRMWARE_URL
    "https://raw.githubusercontent.com/OpenRTX/lsf-zephyr-sdk/2ac605527dcde3e90c814bb4175546cc7fbd36da/resources/dsp_firmware.bin")
set(C62_DSP_FIRMWARE_SHA256
    "9579b617f048c646465118f6d0b9e1b765b4d7d811ff9c8649c5754fe45a8903")
set(C62_DSP_FIRMWARE_OUT ${CMAKE_BINARY_DIR}/zephyr/dsp_firmware.bin)

if(NOT DEFINED C62_DSP_FIRMWARE AND DEFINED ENV{C62_DSP_FIRMWARE})
  set(C62_DSP_FIRMWARE $ENV{C62_DSP_FIRMWARE})
endif()

# A relative path is from the OpenRTX root. Check the hash here, as a
# mismatch in file(DOWNLOAD) stops with CMake's own error.
if(C62_DSP_FIRMWARE)
  get_filename_component(c62_dsp_local "${C62_DSP_FIRMWARE}" ABSOLUTE
                         BASE_DIR "${OPENRTX_ROOT}")
  if(EXISTS "${c62_dsp_local}")
    file(SHA256 "${c62_dsp_local}" c62_dsp_local_sha256)
  endif()
  if(NOT "${c62_dsp_local_sha256}" STREQUAL "${C62_DSP_FIRMWARE_SHA256}")
    message(FATAL_ERROR "C62_DSP_FIRMWARE ${c62_dsp_local} is missing or is "
                        "not the pinned DSP firmware (sha256 "
                        "${C62_DSP_FIRMWARE_SHA256}).")
  endif()
  configure_file("${c62_dsp_local}" "${C62_DSP_FIRMWARE_OUT}" COPYONLY)
else()
  # Skipped when the file is already there with the expected hash
  file(DOWNLOAD "${C62_DSP_FIRMWARE_URL}" "${C62_DSP_FIRMWARE_OUT}"
       EXPECTED_HASH SHA256=${C62_DSP_FIRMWARE_SHA256}
       TLS_VERIFY ON
       STATUS c62_dsp_status)
  list(GET c62_dsp_status 0 c62_dsp_error)
  if(c62_dsp_error)
    list(GET c62_dsp_status 1 c62_dsp_message)
    message(FATAL_ERROR "Could not get the C62 DSP firmware from "
                        "${C62_DSP_FIRMWARE_URL} (${c62_dsp_message}). Set "
                        "C62_DSP_FIRMWARE to a local copy with sha256 "
                        "${C62_DSP_FIRMWARE_SHA256}.")
  endif()
endif()

message(STATUS "C62 DSP firmware: ${C62_DSP_FIRMWARE_OUT}, flash at 0x100000")
