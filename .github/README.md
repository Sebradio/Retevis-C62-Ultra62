<!--
 - SPDX-FileCopyrightText: Copyright 2020-2026 OpenRTX Contributors
 -
 - SPDX-License-Identifier: GPL-3.0-or-later
-->

<!--
 - Made by scripts/c62/sync_readme.py from scripts/c62/README.md: edit that
 - file, then run the script.
-->

> **Ultra 62 Custom FR** — firmware multi-modes pour le Retevis C62, basé sur
> [Ultra 62](https://github.com/ralfstingervip/Retevis-C62-Ultra62) / [Super62](https://github.com/jkzh0u/Super62) / [OpenRTX](https://github.com/OpenRTX/OpenRTX).
> **[Web Flasher en 1 clic](https://sebradio.github.io/Retevis-C62-Ultra62/)** ·
> **[Dépôt GitHub](https://github.com/Sebradio/Retevis-C62-Ultra62)** ·
> **[Releases](https://github.com/Sebradio/Retevis-C62-Ultra62/releases)**

# Ultra 62 Custom FR — Firmware Multi-Modes pour Retevis C62

Cette version personnalisée transforme le **Retevis C62** en un émetteur-récepteur / scanner numérique et analogique complet, avec des ajouts exclusifs en français.

> ### ⚡ [Suite Web Ultra 62 FR — Flasher, Éditer les Canaux & Moniteur Direct](https://sebradio.github.io/Retevis-C62-Ultra62/)
> Tout fonctionne directement dans **Chrome** ou **Edge** (aucun logiciel à installer) en 3 onglets :
> 1. **[Flasher Radio](https://sebradio.github.io/Retevis-C62-Ultra62/#flash)** — Guide Mode Burn, sauvegarde/restauration 4 Mo & 64 Ko, et flash en 1 clic du firmware **Ultra 62 Custom FR**.
> 2. **[Éditeur de Canaux](https://sebradio.github.io/Retevis-C62-Ultra62/#channels)** — Éditeur visuel pour tous les modes (y compris **POCSAG**), import/export `.h`, `.bin`, CHIRP CSV, RadioID CSV, et flash en 1 clic à `0x2C0000`.
> 3. **[Moniteur Direct](https://sebradio.github.io/Retevis-C62-Ultra62/#monitor)** — Miroir d'écran 160×128 en direct (+ capture PNG), audio 8 kHz (+ enregistrement WAV), réglages radio en direct, clavier virtuel et journal d'appels/APRS.
>
> **[Releases](https://github.com/Sebradio/Retevis-C62-Ultra62/releases)** · **[Changelog](../scripts/c62/CHANGELOG.md)** · **[Guide de Flash](../scripts/c62/FLASHING.md)** · **[Manuel TETRA](../scripts/c62/TETRA.md)**

---

## Nouveautés de cette édition FR (`v2.1.0-fr1`)

- **Décodeur POCSAG (RX)** : démodulation 2-FSK **512 / 1200 / 2400 bauds** (auto-détection + polarité auto-inversée) sur la bande de base 48 kHz, correction d'erreurs **BCH(31,21)**, décodage numérique et alphanumérique, historique de 32 messages en PSRAM.
- **Motorola Basic Privacy (DMR)** : chiffrement/déchiffrement avec les **clés 1 à 255** en RX et TX (`Settings > DMR > Basic Priv`).
- **Mode Relais / Split DMR** : option `Settings > DMR > Repeater TX` (`Simplex` / `Split` continu).
- **Zones & Scan des mémoires avancé** : support du bloc `"ZONE"` dans `channels.bin` (et zones automatiques par mode), filtrage par zone (`Settings > Radio > Zone`), exclusion temporaire (`#`) et remise à zéro (`*`) en scan.
- **TETRA Direct (DMO uniquement)** : option `Settings > TETRA > DMO only` pour verrouiller la réception sur le mode Direct.
- **Interface & Suite Web en français** : table `FrenchStrings.h` + interface Web traduite.

---

## Fonctionnalités d'origine (Ultra 62 v2.1)

### Modes supportés (`Touche latérale + 5` ou Sélecteur de mode)

- **FM** — Analog RX/TX with CTCSS/DCS tones, repeater shifts, **Monitor** &
  **Reverse** (check repeater input), 12.5 / 25 kHz bandwidth, **TOT** (60 /
  120 / 180 s / Off), **BCL** (Off / Carrier / Diff tone), **Fast Copy** (long
  `*`), band & memory **Scan** (long `0`), **Dual-Watch** priority channel,
  **Custom Range Scanner** with live CTCSS/DCS readout, VOX, DTMF / 1750 Hz
  tone burst, Talk Permit & Roger beeps, and a signal meter with squelch marker.
- **Band Scope** (`Menu > Band scope` or `Side key + 0` from **any mode**) —
  Auto-switches to FM and restores your previous mode cleanly on exit: 80-bar
  live spectrum + 16-color waterfall, locked center with movable listen cursor
  (`Up` / `Down`), zoom (`*` / `#`), `Enter` to tune VFO to the cursor, and
  squelch-gated cursor audio (`SQ0–6 MUTE`, `SQ7+` live audio).
- **APRS** (`Menu > APRS`) — Built-in 1200 baud AFSK / AX.25 **RX & TX**
  (24 kHz software demodulator + flat-path TX): regional frequency presets +
  custom frequency, on-radio heard list, **standalone on-radio Position & Status
  beacons** (lat/lon, symbol & path presets, custom comment, auto-beacon timer
  or `#` immediate beacon), **on-radio Message Inbox & reply**, live AF level
  meter, plus a PC-link **KISS-over-TCP** bridge (`scripts/c62_kiss.py`, port
  `8001`).
- **D-STAR DV** (`S` mode) — 4800 baud GMSK **RX & TX** with AMBE 3600×2400
  voice (`ultra62-full.bin`), late-entry Data Sync + slow-data header &
  20-char text recovery, recent calls (`0`), skip (`ESC`), repeater split TX,
  **Reflector quick-link** (`REF`/`XRF`/`DCS`), and `Settings > D-STAR`
  (`UR`, `RPT1`, `RPT2`, `Power`).
- **P25 Phase 1** (`P` mode) — Conventional & **trunked** RX (control-channel
  auto-follow, multi-CC hunting, CC quality `%`, NAC lock `*`, TG hold `#`,
  skip `ESC`, recent calls `0`, 16-entry RAM talkgroup lockouts, Monitor-All,
  encrypted call detection & mute, multi-system `SYS()` TG aliases), IMBE
  7200×4400 voice decode, and **conventional P25 TX** with repeater split
  support (`Settings > P25`).
- **Yaesu System Fusion / YSF** (`Y` mode) — C4FM RX for **DN** (AMBE+2) &
  **VW** (IMBE) with DG-ID filter/lock (`*`), callsign display, recent calls
  (`0`), and **YSF DN TX** with repeater split & per-channel TX DG-ID
  (`Settings > YSF`).
- **DMR** (`D` mode) — RX & **simplex DMO TX** (Pi-Star / MMDVM simplex
  hotspot compatible) with AMBE+2 voice, **Talker Alias** decode, timeslot
  filter (`#`), colour code lock (`*`), per-channel TG/CC/TS & contact flags,
  on-radio TG lockouts, and `Settings > DMR`.
- **TETRA** (`T` mode) — TMO downlink & DMO RX with OpenACELP clear speech,
  multi-carrier call following, automatic cell roaming, flash-saved calls,
  talkgroup filters/holds/priorities/alarms, on-radio Ignore/Save talkgroups,
  SDS messages, activity stats, and Field Test screen. See the complete
  **[TETRA Mode Manual (TETRA.md)](../scripts/c62/TETRA.md)**.
- **NXDN48** (`N` mode) — Conventional & NEXEDGE Type-C trunked RX with RAN
  filter, per-channel RAN/TG/LCN, and talkgroup aliases, plus **NXDN48
  conventional TX** enabled in `ultra62-full.bin` (`C62_NXDN_TX=ON`).
- **M17** — Open-source digital voice RX/TX (Codec2 3200).

### Everyday Extras

- **Quick Mode Picker & Programmable Keys (`P1`/`P2`)** — Jump directly to any
  mode from the Mode Picker and customize short/long actions on `P1`/`P2`
  (Torch, Monitor, Reverse, Replay, Band Scope, etc.), plus digital RX boost,
  TX mic gain, key beep, and startup sound toggle.

- **On-Radio Channel Editor (`Menu > Channel edit`)** — Create, edit, jump to,
  or delete up to **200 multi-mode channels** (`M1–M200`) right on the radio
  keypad across all 8 modes (Name, Mode, RX/TX freq, Bandwidth, Power, RX-Only,
  CTCSS/DCS tones, DMR CC/Slot, P25 NAC, YSF DG-ID, M17 CAN).
- **Dual-Watch / Priority Channel (`Menu > Dual watch`)** — Set a priority
  frequency and toggle On/Off; the radio periodically checks it while idle on
  FM and holds on activity (`DW` / `DW RX` badge).
- **Custom Range Scanner (`Menu > Range scan`)** — Scan any frequency span with
  custom step and live **CTCSS / DCS tone readout** via BK4819 (`Up`/`Down`
  skip, `Enter` tune VFO).
- **Broadcast FM Radio (`Menu > FM radio`)** — 87.5–108 MHz on the built-in
  BK1080 chip with seek & 9 station presets (mutes automatically when your FM
  channel receives).
- **Instant Replay (`P2`)** — Replays the last **15 s** of received audio in
  any mode, plus on-radio call history (`0`). Tuned alongside a 64 KB TETRA log
  ring for generous PSRAM headroom even with all voice & TX modes enabled.
- **Torch (`P1`)** — Top white LED on/off anytime, even with the screen asleep.
- **3-Tab Browser Suite** — Flash firmware (`#flash`), edit & flash channel
  lists visually (`#channels`), or connect in normal mode for live 160×128
  screen mirror, speaker audio, virtual keypad, and call/APRS log (`#monitor`)
  at **[ralfstingervip.github.io/Retevis-C62-Ultra62](https://ralfstingervip.github.io/Retevis-C62-Ultra62/)**.
- **Settings Persistence & Custom Channel Lists** — Settings and active
  frequency/mode auto-save after 5 s; build channel lists visually in the
  Browser Channel Editor or with `scripts/chlist.py` (FM, DMR, P25
  conv/trunked, YSF, D-STAR, TETRA, NXDN, M17).

## Legal & Responsible Use

- **Transmitting requires an appropriate licence:** Operating a transmitter on
  amateur, GMRS, commercial, or public-safety frequencies without the required
  licence and station authorization is illegal in most jurisdictions. Verify
  local band plans and emission rules before enabling TX on any channel.
- **Receive-only modes:** TETRA (`T`) and trunked P25 sites (`P25_SITE`) are
  strictly receive-only in firmware.
- **Vocoder patents:** `ultra62-full.bin` includes software AMBE/IMBE vocoders
  (`mbelib-neo`) for DMR, NXDN, P25, YSF, and D-STAR voice. If you require a
  patent-free build, flash **`ultra62-novoice.bin`** (which retains FM, APRS,
  M17 Codec2, TETRA OpenACELP, and digital metadata decode).
- **Hardware limits:** The Retevis C62 is rated for **137–174 MHz** (VHF) and
  **400–480 MHz** (UHF). Always keep a valid 50 Ω antenna or dummy load
  attached before pressing PTT.

---

## Quick Start

### 1. Browser Suite (Easiest — No Install)

Open **[ralfstingervip.github.io/Retevis-C62-Ultra62](https://ralfstingervip.github.io/Retevis-C62-Ultra62/)**
in **Chrome** or **Edge**:

1. Plug a 2-pin Kenwood USB programming cable into your computer.
2. On the **[Flash Radio](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#flash)** tab,
   put the C62 into **burn mode**: radio **off**, plug the cable firmly in,
   **hold the lower side key** (below PTT), turn the radio **on**, hold 1 s,
   then release. The screen stays **dark**. *(Never press PTT while flashing.)*
3. Click **Back Up Radio (4 MB)** first and save your 4 MB
   `c62-backup-YYYY-MM-DD.bin` somewhere safe (it holds per-unit calibration at
   `0x3B0000` and is the only way back to stock firmware; you can also take a
   fast 64 KB calibration backup or settings backup).
4. Re-enter burn mode, select **Ultra 62 Full** (`ultra62-full.bin`),
   **No-Voice** (`ultra62-novoice.bin`), or a custom `.bin` — plus
   `dsp_firmware.bin` on your first flash — and click **Connect & Flash Radio**
   *(identical regions like DSP are automatically skipped via MD5)*.
5. *(Optional)* Switch to the
   **[Channel Editor](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#channels)** tab
   to build a multi-mode channel table (or import `.h` / `.bin` / CHIRP CSV /
   RadioID CSV) and flash `channels.bin` (`0x2C0000`) in one click.
6. Reboot normally and check **Menu > Self test** ([FIRST_FLASH.md](../scripts/c62/FIRST_FLASH.md)),
   or open the **[Live Monitor](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#monitor)**
   tab to mirror the screen, listen to live audio, edit radio settings, and
   control the radio!

### 2. Command-Line Alternative (`cskburn`)

Prefer the terminal or flashing a local Docker build? See
**[FLASHING.md](../scripts/c62/FLASHING.md)** for macOS, Linux, and Windows steps. In brief
(re-enter burn mode before each command):

```bash
# 1. Back up your radio's 4 MB flash first (once, per unit)
cskburn -s /dev/ttyUSB0 -C 6 -b 115200 -v --read 0x0:0x400000:backup.bin

# 2. Flash DSP firmware (first time) + Ultra 62 firmware
cskburn -s /dev/ttyUSB0 -C 6 -b 115200 -v --verify-all \
    0x100000 dsp_firmware.bin \
    0x000000 ultra62-full.bin

# 3. Optional: flash your custom channel list
cskburn -s /dev/ttyUSB0 -C 6 -b 115200 -v --verify-all 0x2c0000 channels.bin
```

---

## Button Quick Reference

| On the radio | Name here |
|---|---|
| Green key (top left) | **Enter** / **Green** (opens Menu) |
| Red key (top right) | **ESC** / **Red** (back, cancel, VFO/Memory) |
| Round rocker between them | **Up** / **Down** |
| **P1** / **P2** | Torch / Instant Replay |
| Side button below PTT | **Side key** (shortcut modifier) |

### Main Screen (Any Mode)

| Button | Action |
|---|---|
| **Green** (Enter) | Open **Menu** (`Channels`, `Channel edit`, `Band scope`, `Range scan`, `Dual watch`, `APRS`, `FM radio`, `Field test`, `Self test`, `Settings`, …) |
| **Red** (ESC) | Switch VFO / Memory mode (FM; long **Red** in T mode) · Skip active call in DMR / P25 / YSF / D-STAR / NXDN |
| **Up** / **Down** | VFO: step frequency · Memory: previous / next channel in the same mode |
| **1–9** | VFO: direct frequency entry (7 digits, or **Enter** early) · Memory: type channel number |
| Long **1–9** | Same as **Side key + number** without holding the side key (long **9** also unlocks keypad) |
| **0** | Call history / recent calls (`FM`, `M17`, `D`, `N`, `P`, `Y`, `S`) · Calls list (`T`) |
| Long **0** | FM: scan memory channels or VFO band · T: best-signal cell search |
| Long **\*** | FM: **Fast Copy** frequency + CTCSS/DCS from a nearby radio |
| **P1** | **Torch** LED on / off (any screen, even asleep) |
| **P2** | **Instant Replay** last transmission (press again for older; hold to stop) |

### Shortcuts (`Side key + number`)

Hold **Side key** and press a number (or long-press **Side key** alone to latch
shortcut mode; press again to unlatch):

| Side key + | Action |
|---|---|
| **5** | Cycle mode: **FM → M17 → T (TETRA) → D (DMR) → N (NXDN) → P (P25) → Y (YSF) → S (D-STAR)** |
| **1 / 2 / 3** | FM: CTCSS mode / tone down / tone up |
| **4** | FM: bandwidth 12.5 / 25 kHz |
| **6** | Transmit power (1 / 2.5 / 5 W) |
| **7 / 8** | Display brightness down / up |
| **9** | Lock / unlock keypad |
| **0** | Open **Band Scope** from **any mode** (auto-restores previous mode on exit) |

### Digital Mode Keys

| Mode | `#` | `*` | `Red` (ESC) | `0` |
|---|---|---|---|---|
| **P25 (`P`)** | Hold / release active Talkgroup | Lock / unlock active NAC | Skip current call | Recent calls |
| **YSF (`Y`)** | — | Lock / unlock active DG-ID | Skip current call | Recent calls |
| **D-STAR (`S`)** | — | — | Skip current call | Recent calls |
| **DMR (`D`)** | Timeslot filter (Both / TS1 / TS2) | Lock / unlock Colour Code | Skip current call | Call history |
| **TETRA (`T`)** | Short: next TG filter · Long: hold TG | Short: prev TG filter · Long: toggle signal figures | Short: skip current call · Long: VFO/Mem | Short: calls list · Long: best-signal cell search |
| **NXDN (`N`)** | — | — | Skip current call | Call history |

---

## Mode & Feature Guides

### On-Radio Channel Editor (`Menu > Channel edit`)

- Create, edit, jump to, or delete up to **200 multi-mode channels** (`M1–M200`)
  directly on the radio keypad — no PC required.
- Supports all **8 modes** (FM, DMR, P25, YSF, D-STAR, TETRA, NXDN, M17) with
  per-channel settings: **Name**, **Mode**, **RX/TX frequency**, **Bandwidth**,
  **Power**, **RX-Only**, **CTCSS/DCS tones**, **DMR CC/Slot**, **P25 NAC**,
  **YSF DG-ID**, and **M17 CAN**.

### Dual-Watch (`Menu > Dual watch`) & Range Scanner (`Menu > Range scan`)

- **Dual-Watch / Priority Channel:** Set a priority watch frequency and toggle
  **On/Off** in `Menu > Dual watch`. While idle on FM, the radio periodically
  checks the priority channel and holds on activity (`DW` / `DW RX` status
  badge).
- **Custom Range Scanner:** Set **Lower freq**, **Upper freq**, and **Step**,
  then pick **Start**. Scans continuously with live **CTCSS / DCS tone
  readout** via the BK4819; press `Up`/`Down` to skip and **Green** (`Enter`)
  to tune the VFO to the active signal.

### Band Scope (`Menu > Band scope` or `Side key + 0`)

- Works from **any operating mode** — starting it from P25, YSF, D-STAR, DMR,
  TETRA, NXDN, or M17 automatically switches to FM for the sweep and restores
  your previous mode cleanly on exit.
- Set **Center**, **Bandwidth** (`200 kHz` to `20 MHz`), and **Step** (`1` to
  `100 kHz`), then choose **Start**.
- **Keys in scope:** `Up` / `Down` move the yellow listen cursor; `*` / `#`
  zoom in/out; **Green** tunes the VFO to the cursor; **Red** exits.
- **Cursor audio:** Because the C62 noise floor sits around `-101` to `-104 dBm`,
  squelch levels `0–6` show `SQx MUTE` (continuous silent sweep), while squelch
  `7+` (`-97 dBm` and up) unmutes live audio at the cursor with a green `RX`
  badge.

### APRS (`Menu > APRS` & `scripts/c62_kiss.py`)

- Built-in 1200 baud Bell 202 AFSK / AX.25 modem (**24 kHz** software
  demodulator + flat-path TX calibrated to `±3.0 kHz` peak deviation).
- Choose a regional **Preset** (Australia `145.175`, N. America `144.390`,
  Europe `144.800`, New Zealand `144.575`, China `144.640`, Japan `144.660`,
  Brazil `145.570`, Argentina `144.930`, Philippines `144.740`, ISS `145.825`,
  UHF R1 `432.500`) or enter any **Custom** frequency, then select **Start**.
- **Standalone On-Radio Position & Status Beacons:** Configure **SSID**,
  **Position** (`Lat`/`Lon`), **Symbol**, **Path** (`WIDE1-1`,
  `WIDE1-1,WIDE2-1`, `WIDE2-1`, `ARISS`, Direct), **Comment** / **Message**
  (6 canned messages), and **Auto Bcn** (`Off / 1 / 5 / 10 / 15 min`) in
  `Menu > APRS` (or live over PC Link in the Browser Live Monitor), or press
  **`#`** on the APRS monitor screen to transmit a beacon immediately — no PC
  needed.
- **On-radio UI & Message Inbox:** Live heard list (callsign, age, packet type)
  + live AF level (`AF rms% pk peak%`) + **Inbox** for addressed APRS text
  messages; press **Green** on any station to inspect decoded position, Mic-E,
  status, or message details *(raw APRS telemetry frames are not decoded on
  radio)*.
- **PC KISS-over-TCP Bridge:** Connect YAAC, Xastir, APRSIS32, or PinPoint over
  the programming cable (`c62_kiss.py` automatically starts APRS mode on the
  radio via `@A 1`; pass `--no-autostart` to disable):

  ```bash
  pip install -r Retevis-C62-Ultra62/scripts/requirements.txt
  python3 Retevis-C62-Ultra62/scripts/c62_kiss.py --port /dev/ttyUSB0            # KISS-TCP on localhost:8001
  python3 Retevis-C62-Ultra62/scripts/c62_kiss.py --port /dev/ttyUSB0 --monitor  # live TNC2 monitor
  ```

  TX uses CSMA (squelch-gated, 100 ms slots) and is restricted to amateur VHF/UHF
  bands (`144–148 MHz` and `420–450 MHz`).

### D-STAR DV (`S` mode)

- **4800 baud GMSK RX:** Decodes D-STAR DV voice (`AMBE 3600×2400` in
  `ultra62-full.bin`) with **late-entry Data Sync** plus **slow-data header and
  20-character message recovery** when tuning in mid-transmission.
- **Keys:** Press **`0`** for recent calls and **Red** (`ESC`) to skip the
  current call.
- **D-STAR DV TX & Pi-Star Hotspot Setup** (`ultra62-full.bin` /
  `-DC62_DSTAR_TX=ON`): Configure **UR**, **RPT1**, **RPT2**, **Reflector
  quick-link** (`REF`/`XRF`/`DCS` + number + module), and **Power** in
  **Menu > Settings > D-STAR**, then key PTT on VFO or a `DSTAR_CHANNEL`
  without `RX_ONLY`.
  - **Simplex:** leave `RPT1` and `RPT2` empty (direct) and set `UR` to `CQCQCQ`.
  - **Pi-Star / MMDVM hotspot (70 cm):** set `RPT1` to your hotspot callsign
    padded to 7 chars + module `B` (e.g. `N0CALL B`), `RPT2` to your hotspot
    callsign + `G` (e.g. `N0CALL G`), and `UR` to `CQCQCQ` (or `REF001CL` to
    link / `       U` to unlink).

### P25 Phase 1 (`P` mode)

- **Conventional & Trunked RX:** Full TIA-102.BAAA/BABA/AABB stack with
  4800 baud C4FM demodulator, BCH/Golay/RS/Viterbi FEC, IMBE 7200×4400 voice
  decoding (`ultra62-full.bin`), and automatic encryption detection & mute.
- **Trunked control-channel following:** Tune any P25 Phase 1 control channel
  (or a `P25_SITE` channel list entry with multiple CCs). Displays WACN / SYS /
  RFSS / SITE and rolling CC quality `%`, automatically follows clear voice
  grants to traffic channels, skips encrypted grants without ping-ponging,
  supports **16-entry RAM talkgroup lockouts**, **Monitor-All**, patch
  supergroups, and multi-system `P25_TG(..., SYS(sysId))` aliases, and hunts
  alternate CCs if the primary CC fades.
- **Conventional P25 TX** (`ultra62-full.bin` / `-DC62_P25_TX=ON`): Configure
  **TX NAC** (hex, default `293`; per-channel NAC overrides settings),
  **Talkgroup**, **Radio ID**, and **Power** in **Menu > Settings > P25**.
  Repeater splits work via `P25_CHANNEL("Rpt", rx_hz, TX(tx_hz), nac, TX)`.
  Trunked sites remain RX-only for safety.

### Yaesu System Fusion / YSF (`Y` mode)

- **C4FM RX:** Decodes both **DN** (`DT=2`, AMBE+2) and **VW** (`DT=3`, IMBE
  7200×4400) frames, displays source/destination callsigns and DG-ID, filters by
  DG-ID (`*` or **Settings > YSF**), and logs recent calls (`0`).
- **YSF DN TX & Pi-Star DGIdGateway** (`ultra62-full.bin` / `-DC62_YSF_TX=ON`):
  Configure **TX DG-ID** (`00–99`, or per-channel `tx_dgid`), **Callsign**,
  **Radio ID**, and **Power** in **Menu > Settings > YSF**. For **Pi-Star
  DGIdGateway**, set `TX DG-ID` to the room's configured DG-ID (or `00` for
  static room) and mark your `YSF_CHANNEL` with `TX` (supporting simplex or
  repeater splits).

### DMR (`D` mode)

- Receives DMR repeaters and simplex stations with talkgroup/unit aliases
  (`DMR_ID` with optional `DMR_PRIVATE`, `DMR_BLOCK`, `DMR_PRIO(n)`),
  **Talker Alias** decode, timeslot filter (`#`), colour code lock (`*`),
  on-radio TG lockouts, call history (`0`), and AMBE+2 voice
  (`ultra62-full.bin`).
- **Simplex DMO TX** (`ultra62-full.bin` / `-DC62_DMR_TX=ON`): Designed for
  direct simplex QSOs and **simplex DMO hotspots** (Pi-Star / MMDVM simplex
  boards — full two-slot TDMA repeater timing synchronization is not
  implemented). Configure **Radio ID**, **Talkgroup**, **TX colour code**,
  **Admit**, and **Power** in **Menu > Settings > DMR** (or override TG/CC/TS
  per channel in `DMR_CHANNEL`).

### TETRA (`T` mode) & NXDN48 (`N` mode)

- **TETRA (`T`):** Receives TMO downlinks and DMO bursts in the **400–480 MHz**
  C62 UHF range with **OpenACELP** clear speech (patent-free, included in all
  builds), multi-carrier call following, automatic cell roaming, flash-saved
  calls (`0`), on-radio Ignore/Save talkgroups, SDS `Menu > Messages`,
  `Menu > Activity`, **Menu > Field test**, and a 64 KB PSRAM receive log.
  **See [TETRA.md](../scripts/c62/TETRA.md) for the full TETRA manual.**
- **NXDN48 (`N`):** Receives conventional and NEXEDGE Type-C trunked networks
  with RAN filtering, per-channel RAN/TG/LCN, and talkgroup aliases
  (`NXDN_ID`), plus **NXDN48 conventional TX** enabled in `ultra62-full.bin`
  (`-DC62_NXDN_TX=ON`; configure RAN, Talkgroup, Unit ID, Admit, and Power in
  **Settings > NXDN**).

### Host Tools & Live Monitor

| Tool | Purpose | Install / Run |
|---|---|---|
| **[Browser Suite](https://ralfstingervip.github.io/Retevis-C62-Ultra62/)** | Flash firmware, edit/read/flash channel lists, live screen/audio/settings monitor | Desktop Chrome or Edge (zero install) |
| **[C62 Programmer](https://github.com/ralfstingervip/Retevis-C62-Programmer)** | Windows desktop app: flash & backup, radio settings, APRS (aprs.fi gating + TX from the PC), live remote view with keypad | Rust: `cargo run --release` |
| **`scripts/chlist.py`** | Compile `.h` channel lists into `channels.bin` (`0x2C0000`) or inspect with `--show` | Python 3 stdlib only (no extra packages) |
| **`scripts/c62_kiss.py`** | APRS KISS-over-TCP bridge (`localhost:8001`) + TNC2 monitor + `--send-test` | `pip install -r scripts/requirements.txt` |
| **`scripts/c62_log.py`** | Live timestamped serial receive log capture (115200 baud) | `pip install -r scripts/requirements.txt` |

- **Self Test (`Menu > Self test`):** Read-only diagnostics for BK4819 radio
  chip, BK1080 FM chip, PSRAM, DSP, Audio, Battery, Channel List, Live RSSI /
  Mic, Keypad matrix, and live BK4819 registers.

---

## Prebuilt Firmware

Ready-to-flash binaries are hosted on the
**[Browser Suite](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#flash)** and
**[GitHub Releases](https://github.com/ralfstingervip/Retevis-C62-Ultra62/releases)**:

| Image | Voice Codecs & Digital TX | Best For |
|---|---|---|
| **`ultra62-full.bin`** | **Full Voice + TX:** OpenACELP (TETRA), Codec2 (M17), plus `mbelib-neo` AMBE+2, AMBE 3600×2400 & IMBE RX/TX for **P25, YSF, D-STAR, DMR & NXDN** | Full v2.1 experience: FM, APRS (+ beacons & inbox), D-STAR RX/TX, P25 conv/trunked + TX, YSF DN/VW + TX, DMR RX/TX, NXDN RX/TX, TETRA, M17, Band Scope, Dual-Watch, Range Scan & Channel Editor |
| **`ultra62-novoice.bin`** | **Patent-Free / No-Voice:** FM, Band Scope, Dual-Watch, Range Scan, Channel Editor, APRS, M17, TETRA clear speech (OpenACELP), plus metadata/trunking/header decode for P25, YSF, D-STAR, DMR & NXDN (omits AMBE / IMBE) | Regions or uses requiring patent-free builds without AMBE / IMBE |
| **`dsp_firmware.bin`** | Required CSK6 DSP image (flash once at `0x100000`) | First-time installation |

Every push to GitHub also runs the **Build C62** GitHub Actions workflow
(producing `super62.bin` + `dsp_firmware.bin` with default patent-free CMake
options).

---

## Custom Channel Lists

Channel lists live in their own flash partition (`0x2C0000`, up to 64 KB) so
you can update channels and talkgroup aliases without reflashing the firmware.

- **Easiest way:** Use the visual
  **[Browser Channel Editor](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#channels)**
  to edit FM, DMR, P25 (Conv & Trunked Sites), YSF, D-STAR, TETRA, NXDN, and
  M17 channels + talkgroup aliases, import/export `.h` or `.bin`, and flash
  `channels.bin` (`0x2C0000`) in one click.
- **Text / CLI way:** Start from [`channels/example.h`](../scripts/c62/channels/example.h) (or
  [`channels/ttc_tetra.h`](../scripts/c62/channels/ttc_tetra.h) for a full TETRA example):

```c
// FM (name, rx_hz, tx_hz [0 = RX only], bw_hz [12500/25000], rx_tone, tx_tone)
FM_CHANNEL("2m Calling", 146520000, 146520000, 25000, 0, 0)
FM_CHANNEL("70cm Rptr",  443150000, 448150000, 12500, 1035, 1035)

// P25 Phase 1 conventional (optional TX split & NAC) & trunked site + aliases
P25_CHANNEL("P25 Conv",  439125000, 0x293, TX)
P25_CHANNEL("P25 Rptr",  443150000, TX(448150000), 0x293, TX)
P25_SITE("Metro P25",    439125000, 439137500)
P25_TG(1024, "Dispatch", P25_ALLOW | P25_PRIORITY(5), SYS(0x100))
P25_RID(123456, "Unit 1")

// Yaesu System Fusion (name, rx_hz [, tx_hz | +/-shift][, rx_dgid [, tx_dgid]][, TX|RX_ONLY])
YSF_CHANNEL("YSF Local", 439125000, 0, TX)

// D-STAR DV (name, rx_hz [, tx_hz | +/-shift][, TX | RX_ONLY])
DSTAR_CHANNEL("DSTAR Simp", 433612500, TX)
DSTAR_CHANNEL("DSTAR Rptr", 443250000, +5000000, TX)

// DMR simplex DMO & contacts (optional TG, CC, TS, PRIVATE, TX/RX_ONLY)
DMR_CHANNEL("DMR Simp",  441000000, "", 99, 1, 1)
DMR_CHANNEL("DMR Rptr",  443850000, "", RX_ONLY)
DMR_ID(3020, "Regional", DMR_PRIO(5))

// TETRA carriers (400-480 MHz C62 UHF band), filters & talkgroups
CPS_CHANNEL("TETRA 1",   421012500, OPMODE_TETRA)
TETRA_FILTER(OPS, "Operations")
TETRA_ID(1001, "Dispatch", TF(OPS) | TF_PRIORITY(5))

// NXDN48 (optional TX split, RAN, TG, LCN(n), TX/RX_ONLY)
NXDN_CHANNEL("NXDN Ch1", 160830000)
NXDN_CHANNEL("NXDN TX",  433500000, 1, 100, TX)
NXDN_ID(100, "Dispatch")
```

Compile and inspect with Python 3 (no extra packages needed):

```bash
python3 Retevis-C62-Ultra62/scripts/chlist.py my_channels.h -o channels.bin
python3 Retevis-C62-Ultra62/scripts/chlist.py --show channels.bin
```

Then flash `channels.bin` at `0x2C0000` via the
**[Channel Editor](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#channels)**,
**[Flash Radio](https://ralfstingervip.github.io/Retevis-C62-Ultra62/#flash)** tab, or
`cskburn`.

---

## Build with Docker

You only need Docker and git (on Windows, run inside WSL2). The container
bundles Zephyr SDK 0.16.8, `west`, CMake, Ninja, and Meson.

```bash
mkdir c62-ws && cd c62-ws
git clone https://github.com/ralfstingervip/Retevis-C62-Ultra62.git

# Build the toolchain image once (~2 GB)
docker build -t openrtx-c62 Retevis-C62-Ultra62/scripts/c62

# Default patent-free build (downloads ListenAI Zephyr fork on first run)
docker run --rm -it --user "$(id -u):$(id -g)" \
    -v "$PWD":/work openrtx-c62

# Full Voice + Digital TX build (DMR + NXDN + P25 + YSF + D-STAR voice & TX)
docker run --rm -it --user "$(id -u):$(id -g)" \
    -v "$PWD":/work openrtx-c62 c62-build \
    -DC62_DMR_VOICE=ON -DC62_DMR_TX=ON \
    -DC62_NXDN_TX=ON \
    -DC62_P25_VOICE=ON -DC62_P25_TX=ON \
    -DC62_YSF_VOICE=ON -DC62_YSF_TX=ON \
    -DC62_DSTAR_VOICE=ON -DC62_DSTAR_TX=ON
```

Outputs are written to `Retevis-C62-Ultra62/build_c62/zephyr/`:

| File | Flash at |
|---|---|
| `Retevis-C62-Ultra62/build_c62/zephyr/zephyr.bin` | `0x000000` |
| `Retevis-C62-Ultra62/build_c62/zephyr/dsp_firmware.bin` | `0x100000` |
| `Retevis-C62-Ultra62/build_c62/zephyr/channels.bin` *(when `-DC62_CHANNELS=` is set)* | `0x2c0000` |

### CMake Build Options

CMake caches options in `build_c62`. Pass an option again to change it, or
delete `Retevis-C62-Ultra62/build_c62` for a clean build.

| Option | Default | Effect |
|---|---|---|
| `C62_DSTAR` | `ON` | D-STAR DV 4800 baud GMSK receive mode (`S`) |
| `C62_DSTAR_VOICE` | `OFF` | D-STAR AMBE 3600×2400 voice decode/encode (`mbelib-neo`) |
| `C62_DSTAR_TX` | `OFF` | D-STAR DV transmit (add `C62_DSTAR_VOICE=ON` for voice) |
| `C62_P25` | `ON` | P25 Phase 1 receive mode (`P`) |
| `C62_P25_TRUNK` | `ON` | P25 Phase 1 trunked control-channel following & multi-CC hunting |
| `C62_P25_VOICE` | `OFF` | P25 IMBE 7200×4400 voice decode/encode (`mbelib-neo`) |
| `C62_P25_TX` | `OFF` | P25 Phase 1 conventional transmit (add `C62_P25_VOICE=ON` for voice) |
| `C62_YSF` | `ON` | Yaesu System Fusion receive mode (`Y`) |
| `C62_YSF_VOICE` | `OFF` | YSF AMBE+2 (DN) & IMBE (VW) voice decode/encode (`mbelib-neo`) |
| `C62_YSF_TX` | `OFF` | YSF DN transmit (add `C62_YSF_VOICE=ON` for voice) |
| `C62_DMR` | `ON` | DMR receive mode (`D`) |
| `C62_DMR_VOICE` | `OFF` | DMR & NXDN AMBE+2 voice decode/encode (`mbelib-neo`) |
| `C62_DMR_TX` | `OFF` | DMR simplex DMO transmit (add `C62_DMR_VOICE=ON` for voice) |
| `C62_DMR_TX_SRC` | `37271` | Default DMR TX Radio ID until set in `Settings > DMR` |
| `C62_DMR_TX_TG` | `37270` | Default DMR TX Talkgroup until set in `Settings > DMR` |
| `C62_NXDN` | `ON` | NXDN48 conventional & NEXEDGE Type-C trunked receive mode (`N`; needs `C62_DMR`) |
| `C62_NXDN_TX` | `OFF` | NXDN48 conventional transmit (`ON` in `ultra62-full.bin`; needs `C62_NXDN` & `C62_DMR_TX`) |
| `C62_TETRA` | `ON` | TETRA TMO downlink & DMO receive mode (`T`, `libtetra`) |
| `C62_TETRA_SPEECH` | `ON` | Clear TETRA speech (`OpenACELP`) and flash-saved calls |
| `C62_TETRA_FOLLOW` | `ON` | Follow TETRA calls across cell traffic carriers |
| `C62_TETRA_ROAM` | `ON` | Automatic TETRA cell tracking & roaming |
| `C62_TETRA_LOG` | `ON` | Serial receive log (115200 baud) + PSRAM log ring (`Side key + 0`) |
| `C62_TETRA_LOG_HISTORY` | `65536` | Bytes of receive log retained in PSRAM (64 KB) |
| `C62_PCLINK` | `ON` | PC link over programming cable (Live Monitor audio/screen/keypad, APRS KISS bridge; needs `C62_TETRA_LOG`) |
| `C62_WIDE_RX` | `ON` | Widest documented BK4819 RX channel filter (`REG_43 = 0x7e28`) |
| `C62_CHANNELS` | empty | Build `channels.bin` alongside the firmware from the given header path |
| `C62_BASEBAND_DUMP` | `OFF` | Stream/burst raw 48 kHz RX baseband over UART (needs `C62_TETRA_LOG=OFF`) |
| `C62_BASEBAND_DUMP_BAUD` | `115200` | UART baud rate for baseband dump |
| `C62_BASEBAND_DUMP_BURST` | `ON` | Record 1 MiB bursts to PSRAM (gapless at 115200 baud) |
| `C62_BASEBAND_DUMP_FORMAT` | `1` | `1` = 16-bit PCM, `2` = 12-bit packed |
| `C62_REMOTE` | `OFF` | Automated test remote control over cable (disables PTT; needs `C62_BASEBAND_DUMP=ON`) |
| `C62_REG43_SWEEP` | `OFF` | Cycle BK4819 `REG_43` test values in M17 RX |
| `C62_REG43_SWEEP_MS` | `1400` | Dwell time per `REG_43` sweep step (ms) |

---

## Credits & License

Ultra 62 is licensed under **GPL-3.0-or-later** and stands on the shoulders of
an incredible open-source radio community:

- **RSV ([ralfstingervip](https://github.com/ralfstingervip/Retevis-C62-Ultra62))** — Ultra
  62 firmware, D-STAR DV RX/TX, P25 Phase 1 conventional/trunked RX & TX, YSF
  DN/VW RX & DN TX, APRS AFSK/AX.25 + standalone beacons & KISS-TCP bridge,
  Band Scope upgrades, Dual-Watch, Custom Range Scanner, On-Radio Channel
  Editor, and the 3-tab Browser Suite (Flasher, Channel Editor, Live Monitor).
- **Jackson Zhou ([jkzh0u / Super62](https://github.com/jkzh0u/Super62))** —
  Super62 C62 firmware, TETRA receiver/following/roaming, DMR/NXDN stack, FM
  UX, instant replay, channel lists, and browser console.
- **Wojciech Kaczmarski ([SP5WWP](https://github.com/sp5wwp))** — Retevis C62
  port, M17, **[libtetra](https://github.com/sp5wwp/libtetra)**, and
  **[OpenACELP](https://github.com/sp5wwp/OpenACELP)**.
- **[OpenRTX Contributors](https://github.com/OpenRTX/OpenRTX)** — The
  open-source multi-radio firmware foundation.
- **[mbelib-neo](https://github.com/arancormonk/mbelib-neo)** — AMBE+2 and IMBE
  vocoder implementations used in full-voice builds.
