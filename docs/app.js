import {
  CskBurner,
  BurnError,
  FLASH_ADDR,
  FLASH_LIMITS,
  md5Bytes,
  toHex,
  formatSerialError,
} from './cskburn.js';

import {
  OPMODE,
  OPMODE_NAME,
  CTCSS_TONES,
  DCS_CODES,
  MAX_IMAGE_SIZE,
  TF_ALARM,
  SAMPLE_CHANNEL_LIST,
  compileChannelList,
  parseChannelListBin,
  parseChannelListHeader,
  exportChannelListHeader,
} from './chlist.js';

import {
  PclinkClient,
  RadioScreenRenderer,
  WebAudioPlayer,
} from './pclink.js';

// ---------------------------------------------------------------------------
// Default Manifest Fallback (used if ./firmware/manifest.json is unavailable)
// ---------------------------------------------------------------------------
const DEFAULT_MANIFEST = {
  version: 'Ultra 62',
  updated: null,
  burner: {
    file: 'burner_venus.bin',
    size: null,
    md5: null,
  },
  dsp: {
    file: 'dsp_firmware.bin',
    address: FLASH_ADDR.DSP,
    size: 466832,
    md5: null,
  },
  variants: [
    {
      id: 'full',
      name: 'C62 by F4JGF — Full',
      badge: 'Recommandé',
      tagline: 'Tous Modes + Voix Numérique + TX + 3 Thèmes',
      description:
        'FM/NFM/NFM+/WFM (86-108), AM Avia (labo), Mode AUTO, POCSAG, DMR (+ Motorola BP), TETRA, P25, D-STAR, YSF, NXDN, M17, APRS, Zones & Scan.',
      file: 'ultra62-full.bin',
      address: FLASH_ADDR.FIRMWARE,
      size: null,
      md5: null,
    },
    {
      id: 'novoice',
      name: 'Ultra 62 No-Voice',
      badge: 'Patent-Free',
      tagline: 'All Modes without AMBE/IMBE Vocoders',
      description:
        'FM, Band Scope, APRS RX/TX, M17, TETRA, plus P25, D-STAR, YSF, DMR, and NXDN digital metadata without vocoder audio.',
      file: 'ultra62-novoice.bin',
      address: FLASH_ADDR.FIRMWARE,
      size: null,
      md5: null,
    },
  ],
};

// ---------------------------------------------------------------------------
// Application State
// ---------------------------------------------------------------------------
const CHLIST_STORAGE_KEY = 'ultra62.chlist.v1';
const BACKUP_DONE_KEY = 'ultra62.backupDone';

const RADIO_USB_FILTERS = Object.freeze([
  { usbVendorId: 0x1a86 }, // WCH CH340/CH341
  { usbVendorId: 0x10c4 }, // Silicon Labs CP210x
  { usbVendorId: 0x0403 }, // FTDI
  { usbVendorId: 0x067b }, // Prolific PL2303
]);

const state = {
  serialSupported: typeof navigator !== 'undefined' && 'serial' in navigator,
  activeTab: 'flash', // 'flash' | 'channels' | 'monitor'
  busy: false,
  showAllPorts: false,
  manifest: structuredClone(DEFAULT_MANIFEST),
  selectedVariant: 'full', // 'full' | 'novoice' | 'custom'
  customFirmware: null, // { name: string, bytes: Uint8Array } | null
  channelsFile: null, // { name: string, bytes: Uint8Array, hasValidMagic: boolean } | null
  restoreFile: null, // { name: string, bytes: Uint8Array } | null
  restoreSettingsFile: null, // { name: string, bytes: Uint8Array } | null
  lastBackupUrl: null,
  logLines: [],
};

const chState = {
  model: null,
  undoModel: null,
  compiledBytes: null,
  compileError: null,
  saveTimer: null,
  customZones: new Set(),
  selectedChannels: new WeakSet(),
};

const monitor = {
  client: null,
  renderer: null,
  audioPlayer: null,
  audioEnabled: false,
  connected: false,
  filter: 'calls', // 'calls' | 'all'
  feed: [], // { time: string, iso: string, kind: 'call'|'aprs'|'sds'|'raw', text: string, aprsSrc?: string }
  lastStatus: null,
  lastInfo: null,
  lastSettings: null,
  lastAprs: null,
  lastCallSig: '',
  lastSdsKey: '',
  hasFrame: false,
  hasPacket: false,
  watchdogTimer: null,
  sideLatched: false,
  recording: false,
  recChunks: [],
  recSamples: 0,
  settingsTimers: new Map(),
};

const MAX_FEED_ENTRIES = 500;

const MODE_LETTER_NAME = Object.freeze({
  F: 'FM',
  D: 'DMR',
  M: 'M17',
  T: 'TETRA',
  N: 'NXDN',
  A: 'AM',
  U: 'AUTO',
  G: 'POCSAG',
  L: 'TETRAPOL',
  P: 'P25',
  Y: 'YSF',
  S: 'D-STAR',
});

// ---------------------------------------------------------------------------
// DOM References
// ---------------------------------------------------------------------------
const $ = (id) => document.getElementById(id);

const els = {
  // Navigation & Shared
  tabBtnFlash: $('tab-btn-flash'),
  tabBtnChannels: $('tab-btn-channels'),
  tabBtnMonitor: $('tab-btn-monitor'),
  tabMonitorDot: $('tab-monitor-dot'),
  panelFlash: $('panel-flash'),
  panelChannels: $('panel-channels'),
  panelMonitor: $('panel-monitor'),
  browserBanner: $('browser-banner'),

  flashSerialLock: $('flash-serial-lock'),
  btnFlashDisconnectMonitor: $('btn-flash-disconnect-monitor'),
  chSerialLock: $('ch-serial-lock'),
  btnChDisconnectMonitor: $('btn-ch-disconnect-monitor'),

  // Tab 1: Flash Radio
  btnBackup: $('btn-backup'),
  btnBackupCal: $('btn-backup-cal'),
  btnBackupSettings: $('btn-backup-settings'),
  btnRestore: $('btn-restore'),
  btnRestoreSettings: $('btn-restore-settings'),
  btnFlash: $('btn-flash'),

  manifestVersionBadge: $('manifest-version-badge'),
  manifestUpdatedMeta: $('manifest-updated-meta'),

  restoreFileInput: $('restore-file-input'),
  restoreFileMeta: $('restore-file-meta'),
  restoreSettingsInput: $('restore-settings-input'),
  restoreSettingsMeta: $('restore-settings-meta'),
  showAllPortsCheckboxes: Array.from(document.querySelectorAll('[data-show-all-ports]')),

  backupProgressBox: $('backup-progress-box'),
  backupStatusText: $('backup-status-text'),
  backupEtaText: $('backup-eta-text'),
  backupProgressBarWrap: $('backup-progress-bar-wrap'),
  backupProgressFill: $('backup-progress-fill'),
  backupBytesText: $('backup-bytes-text'),
  backupPctText: $('backup-pct-text'),
  backupResult: $('backup-result'),

  variantCards: Array.from(document.querySelectorAll('.variant-card')),
  variantRadios: Array.from(document.querySelectorAll('input[name="fw-variant"]')),
  customFwBox: $('custom-fw-box'),
  customFwInput: $('custom-fw-input'),
  customFwMeta: $('custom-fw-meta'),
  variantCustomMeta: $('variant-custom-meta'),

  chkIncludeDsp: $('chk-include-dsp'),
  dspHelperText: $('dsp-helper-text'),

  channelsDetails: $('channels-details'),
  channelsFileInput: $('channels-file-input'),
  channelsFileMeta: $('channels-file-meta'),
  btnClearChannels: $('btn-clear-channels'),

  flashPlanSummary: $('flash-plan-summary'),
  flashPhases: $('flash-phases'),
  flashProgressBox: $('flash-progress-box'),
  flashStatusText: $('flash-status-text'),
  flashEtaText: $('flash-eta-text'),
  flashProgressBarWrap: $('flash-progress-bar-wrap'),
  flashProgressFill: $('flash-progress-fill'),
  flashBytesText: $('flash-bytes-text'),
  flashPctText: $('flash-pct-text'),
  flashResult: $('flash-result'),

  logDetails: $('log-details'),
  logCount: $('log-count'),
  activityLog: $('activity-log'),
  btnCopyLog: $('btn-copy-log'),
  btnClearLog: $('btn-clear-log'),

  // Tab 2: Channel Editor
  btnChLoadSample: $('btn-ch-load-sample'),
  btnChReadRadio: $('btn-ch-read-radio'),
  chImportInput: $('ch-import-input'),
  btnChAdd: $('btn-ch-add'),
  chSortSelect: $('ch-sort-select'),
  btnChClear: $('btn-ch-clear'),
  chSizeBadge: $('ch-size-badge'),
  chValidationError: $('ch-validation-error'),
  chSoftWarnings: $('ch-soft-warnings'),
  chTable: $('ch-table'),
  chTableBody: $('ch-table-body'),
  chEmptyState: $('ch-empty-state'),

  chContactsDetails: $('ch-contacts-details'),
  chContactsSummary: $('ch-contacts-summary'),
  btnAddP25Tg: $('btn-add-p25-tg'),
  p25TgBody: $('p25-tg-body'),
  btnAddDmrId: $('btn-add-dmr-id'),
  btnAddNxdnId: $('btn-add-nxdn-id'),
  dmrNxdnBody: $('dmr-nxdn-body'),
  btnAddTetraId: $('btn-add-tetra-id'),
  tetraIdBody: $('tetra-id-body'),

  btnChFlash: $('btn-ch-flash'),
  btnChDownloadBin: $('btn-ch-download-bin'),
  btnChDownloadH: $('btn-ch-download-h'),
  btnChExportCsv: $('btn-ch-export-csv'),
  btnChUseInFlash: $('btn-ch-use-in-flash'),

  chProgressBox: $('ch-progress-box'),
  chStatusText: $('ch-status-text'),
  chEtaText: $('ch-eta-text'),
  chProgressBarWrap: $('ch-progress-bar-wrap'),
  chProgressFill: $('ch-progress-fill'),
  chBytesText: $('ch-bytes-text'),
  chPctText: $('ch-pct-text'),
  chResult: $('ch-result'),

  // Tab 3: Live Monitor
  btnMonitorConnect: $('btn-monitor-connect'),
  btnMonitorAudio: $('btn-monitor-audio'),
  btnMonitorRec: $('btn-monitor-rec'),
  monitorVolume: $('monitor-volume'),
  monitorVerPill: $('monitor-ver-pill'),
  monitorBatPill: $('monitor-bat-pill'),
  monitorRtxPill: $('monitor-rtx-pill'),
  monitorUpdateBanner: $('monitor-update-banner'),
  monitorError: $('monitor-error'),

  btnMonitorPng: $('btn-monitor-png'),
  btnMonitorRefresh: $('btn-monitor-refresh'),
  monitorCanvas: $('monitor-canvas'),
  monitorCanvasOverlay: $('monitor-canvas-overlay'),
  monitorModeSwitcher: $('monitor-mode-switcher'),
  monitorKeypad: $('monitor-keypad'),

  monFreq: $('mon-freq'),
  monChannel: $('mon-channel'),
  monModeBadge: $('mon-mode-badge'),
  monRssiFill: $('mon-rssi-fill'),
  monRssiText: $('mon-rssi-text'),
  monCallBox: $('mon-call-box'),
  monMetaRow: $('mon-meta-row'),

  btnFeedCalls: $('btn-feed-calls'),
  btnFeedRaw: $('btn-feed-raw'),
  btnFeedSave: $('btn-feed-save'),
  btnFeedCsv: $('btn-feed-csv'),
  btnFeedClear: $('btn-feed-clear'),
  monitorFeed: $('monitor-feed'),

  monitorSettingsDetails: $('monitor-settings-details'),
  monitorSettingsStatus: $('monitor-settings-status'),
  monitorSettingsBody: $('monitor-settings-body'),
};

// ---------------------------------------------------------------------------
// Formatting Helpers
// ---------------------------------------------------------------------------
function formatBytes(bytes) {
  if (bytes >= 1048576) return `${(bytes / 1048576).toFixed(2)} MB`;
  if (bytes >= 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  return `${bytes} B`;
}

function formatAddr(addr) {
  return `0x${addr.toString(16).toUpperCase().padStart(6, '0')}`;
}

function formatDuration(seconds) {
  if (!Number.isFinite(seconds) || seconds < 0) return '';
  const s = Math.ceil(seconds);
  if (s < 60) return `~${s}s left`;
  const m = Math.floor(s / 60);
  const rem = s % 60;
  return `~${m}m ${String(rem).padStart(2, '0')}s left`;
}

function todayDateStamp() {
  const d = new Date();
  const y = d.getFullYear();
  const m = String(d.getMonth() + 1).padStart(2, '0');
  const day = String(d.getDate()).padStart(2, '0');
  return `${y}-${m}-${day}`;
}

function nowTimeStamp() {
  const now = new Date();
  return [now.getHours(), now.getMinutes(), now.getSeconds()]
    .map((n) => String(n).padStart(2, '0'))
    .join(':');
}

function escapeHtml(str) {
  return String(str)
    .replace(/&/g, '&amp;')
    .replace(/</g, '&lt;')
    .replace(/>/g, '&gt;')
    .replace(/"/g, '&quot;');
}

function hasChannelListMagic(bytes) {
  if (!bytes || bytes.length < 4) return false;
  const isOchl =
    bytes[0] === 0x4f && // O
    bytes[1] === 0x43 && // C
    bytes[2] === 0x48 && // H
    bytes[3] === 0x4c;   // L
  const isChls =
    bytes[0] === 0x43 && // C
    bytes[1] === 0x48 && // H
    bytes[2] === 0x4c && // L
    bytes[3] === 0x53;   // S
  return isOchl || isChls;
}

function formatFreqMhz(hz) {
  if (!Number.isFinite(hz) || hz <= 0) return '';
  const s = (hz / 1e6).toFixed(6).replace(/0+$/, '');
  const [intPart, decPart = ''] = s.split('.');
  return `${intPart}.${decPart.padEnd(4, '0')}`;
}

function parseFreqMhz(text) {
  const clean = String(text ?? '').trim();
  if (!clean) return NaN;
  const val = Number(clean);
  if (!Number.isFinite(val) || val <= 0 || val > 4294) return NaN;
  return Math.round(val * 1e6);
}

function triggerBlobDownload(url, filename) {
  const a = document.createElement('a');
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  a.remove();
}

function downloadBytes(bytes, filename, mime = 'application/octet-stream') {
  const blob = new Blob([bytes], { type: mime });
  const url = URL.createObjectURL(blob);
  triggerBlobDownload(url, filename);
  setTimeout(() => URL.revokeObjectURL(url), 4000);
}

async function requestRadioPort() {
  if (!navigator?.serial) {
    throw new Error('Web Serial API is not supported in this browser.');
  }
  if (state.showAllPorts) {
    return navigator.serial.requestPort();
  }
  return navigator.serial.requestPort({ filters: RADIO_USB_FILTERS });
}

function hasBackupDone() {
  try {
    return Boolean(window.localStorage.getItem(BACKUP_DONE_KEY));
  } catch (_) {
    return false;
  }
}

function markBackupDone() {
  try {
    window.localStorage.setItem(BACKUP_DONE_KEY, todayDateStamp());
  } catch (_) {
    // ignore storage restrictions
  }
}

function extractSemver(text) {
  const m = /(\d+)\.(\d+)\.(\d+)/.exec(String(text ?? ''));
  if (!m) return null;
  return [Number(m[1]), Number(m[2]), Number(m[3])];
}

function compareSemver(a, b) {
  for (let i = 0; i < 3; i++) {
    if (a[i] !== b[i]) return a[i] - b[i];
  }
  return 0;
}

function isInC62Band(hz) {
  return (hz >= 108000000 && hz <= 174000000) || (hz >= 380000000 && hz <= 480000000);
}

// ---------------------------------------------------------------------------
// 3-Tab Navigation (supports #flash, #channels, #monitor)
// ---------------------------------------------------------------------------
const VALID_TABS = new Set(['flash', 'channels', 'monitor']);

function readTabFromHash() {
  const h = (window.location.hash || '').replace(/^#/, '').toLowerCase();
  return VALID_TABS.has(h) ? h : 'flash';
}

function switchTab(tabId, updateHash = true) {
  const next = VALID_TABS.has(tabId) ? tabId : 'flash';
  state.activeTab = next;

  const tabs = [
    { id: 'flash', btn: els.tabBtnFlash, panel: els.panelFlash },
    { id: 'channels', btn: els.tabBtnChannels, panel: els.panelChannels },
    { id: 'monitor', btn: els.tabBtnMonitor, panel: els.panelMonitor },
  ];

  for (const t of tabs) {
    const active = t.id === next;
    t.btn.classList.toggle('active', active);
    t.btn.setAttribute('aria-selected', active ? 'true' : 'false');
    t.panel.classList.toggle('hidden', !active);
  }

  if (updateHash && window.location.hash !== `#${next}`) {
    try {
      window.history.replaceState(null, '', `#${next}`);
    } catch (_) {
      window.location.hash = `#${next}`;
    }
  }
}

// ---------------------------------------------------------------------------
// Activity Log (Tab 1)
// ---------------------------------------------------------------------------
function appendLog(message) {
  state.logLines.push(`[${nowTimeStamp()}] ${message}`);
  els.activityLog.textContent = state.logLines.join('\n');
  els.activityLog.scrollTop = els.activityLog.scrollHeight;
  const count = state.logLines.length;
  els.logCount.textContent = `${count} ${count === 1 ? 'entry' : 'entries'}`;
}

function clearLog() {
  state.logLines = [];
  els.activityLog.textContent = 'Log cleared.';
  els.logCount.textContent = '0 entries';
}

// ---------------------------------------------------------------------------
// Busy State & Serial Mutual Exclusion Lock
// ---------------------------------------------------------------------------
function setBusy(busy) {
  state.busy = busy;
  updateActionButtons();
}

function updateActionButtons() {
  const monitorOn = monitor.connected;
  const flashBlocked = !state.serialSupported || state.busy || monitorOn;

  // Show/hide serial lock banners in Flash & Channel Editor tabs
  els.flashSerialLock.classList.toggle('hidden', !monitorOn);
  els.chSerialLock.classList.toggle('hidden', !monitorOn);
  els.tabMonitorDot.classList.toggle('hidden', !monitorOn);

  // Tab 1 controls
  els.btnBackup.disabled = flashBlocked;
  if (els.btnBackupCal) els.btnBackupCal.disabled = flashBlocked;
  if (els.btnBackupSettings) els.btnBackupSettings.disabled = flashBlocked;
  els.btnFlash.disabled = flashBlocked;
  els.btnRestore.disabled = flashBlocked || !state.restoreFile;
  if (els.btnRestoreSettings) els.btnRestoreSettings.disabled = flashBlocked || !state.restoreSettingsFile;

  for (const radio of els.variantRadios) {
    radio.disabled = state.busy;
  }
  els.chkIncludeDsp.disabled = state.busy;
  els.customFwInput.disabled = state.busy;
  els.channelsFileInput.disabled = state.busy;
  els.restoreFileInput.disabled = state.busy;
  if (els.restoreSettingsInput) els.restoreSettingsInput.disabled = state.busy;

  // Tab 2 controls
  const hasValidBin = Boolean(chState.compiledBytes && !chState.compileError);
  els.btnChFlash.disabled = flashBlocked || !hasValidBin;
  if (els.btnChReadRadio) els.btnChReadRadio.disabled = flashBlocked;
  els.btnChDownloadBin.disabled = !hasValidBin;
  els.btnChDownloadH.disabled = !hasValidBin;
  if (els.btnChExportCsv) els.btnChExportCsv.disabled = !chState.model || chState.model.channels.length === 0;
  els.btnChUseInFlash.disabled = !hasValidBin;
  els.btnChLoadSample.disabled = state.busy;
  els.chImportInput.disabled = state.busy;
  els.btnChAdd.disabled = state.busy;
  if (els.chSortSelect) els.chSortSelect.disabled = state.busy;
  els.btnChClear.disabled = state.busy;

  // Tab 3 controls
  els.btnMonitorConnect.disabled = !state.serialSupported || state.busy;
}

window.addEventListener('beforeunload', (e) => {
  if (!state.busy) return;
  e.preventDefault();
  e.returnValue = '';
});

// ---------------------------------------------------------------------------
// Progress & Phase UI Helpers
// ---------------------------------------------------------------------------
function createProgressController(prefix) {
  const box = els[`${prefix}ProgressBox`];
  const statusEl = els[`${prefix}StatusText`];
  const etaEl = els[`${prefix}EtaText`];
  const barWrap = els[`${prefix}ProgressBarWrap`];
  const fillEl = els[`${prefix}ProgressFill`];
  const bytesEl = els[`${prefix}BytesText`];
  const pctEl = els[`${prefix}PctText`];

  let transferStartMs = 0;

  return {
    show(statusText) {
      box.classList.remove('hidden');
      fillEl.classList.remove('done', 'error');
      fillEl.style.width = '0%';
      barWrap.setAttribute('aria-valuenow', '0');
      statusEl.textContent = statusText;
      etaEl.textContent = '';
      bytesEl.textContent = '';
      pctEl.textContent = '0%';
      transferStartMs = 0;
    },
    startTimer() {
      transferStartMs = performance.now();
    },
    update({ status, current, total, showEta = true }) {
      if (status !== undefined) statusEl.textContent = status;
      const pct = total > 0 ? Math.min(100, Math.max(0, (current / total) * 100)) : 0;
      const pctRounded = Math.round(pct);
      fillEl.style.width = `${pct.toFixed(1)}%`;
      barWrap.setAttribute('aria-valuenow', String(pctRounded));
      pctEl.textContent = `${pctRounded}%`;
      if (total > 0) {
        bytesEl.textContent = `${formatBytes(current)} / ${formatBytes(total)}`;
      }
      if (showEta && transferStartMs > 0 && current > 4096 && current < total) {
        const elapsedSec = (performance.now() - transferStartMs) / 1000;
        const rate = current / elapsedSec;
        if (rate > 0) {
          etaEl.textContent = formatDuration((total - current) / rate);
        }
      } else if (current >= total && total > 0) {
        etaEl.textContent = '';
      }
    },
    complete(statusText) {
      fillEl.classList.add('done');
      fillEl.style.width = '100%';
      barWrap.setAttribute('aria-valuenow', '100');
      statusEl.textContent = statusText;
      etaEl.textContent = '';
      pctEl.textContent = '100%';
    },
    fail(statusText) {
      fillEl.classList.add('error');
      statusEl.textContent = statusText;
      etaEl.textContent = '';
    },
  };
}

const PHASE_ORDER = ['connect', 'burner', 'write', 'verify', 'done'];

function setFlashPhase(activePhase, isError = false) {
  els.flashPhases.classList.remove('hidden');
  const activeIdx = PHASE_ORDER.indexOf(activePhase);
  const items = els.flashPhases.querySelectorAll('li');
  items.forEach((li) => {
    const phase = li.dataset.phase;
    const idx = PHASE_ORDER.indexOf(phase);
    li.classList.remove('active', 'done', 'error');
    if (activePhase === 'done') {
      li.classList.add('done');
    } else if (idx < activeIdx) {
      li.classList.add('done');
    } else if (idx === activeIdx) {
      li.classList.add(isError ? 'error' : 'active');
    }
  });
}

function showResult(container, kind, html) {
  container.classList.remove('hidden', 'success', 'error');
  container.classList.add(kind);
  container.innerHTML = html;
}

function hideResult(container) {
  container.classList.add('hidden');
  container.classList.remove('success', 'error');
  container.innerHTML = '';
}

// ---------------------------------------------------------------------------
// Manifest Loading & Firmware Selection UI (Tab 1)
// ---------------------------------------------------------------------------
function getManifestVariant(id) {
  return state.manifest.variants.find((v) => v.id === id) || null;
}

async function loadManifest() {
  try {
    const res = await fetch('./firmware/manifest.json', { cache: 'no-cache' });
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    const data = await res.json();
    if (data && Array.isArray(data.variants)) {
      state.manifest = {
        ...DEFAULT_MANIFEST,
        ...data,
        burner: { ...DEFAULT_MANIFEST.burner, ...(data.burner || {}) },
        dsp: { ...DEFAULT_MANIFEST.dsp, ...(data.dsp || {}) },
      };
    }
  } catch (_) {
    // Graceful fallback to DEFAULT_MANIFEST
  }
  renderManifestMeta();
  updateFlashPlanSummary();
}

function renderManifestMeta() {
  if (els.manifestVersionBadge && state.manifest.version) {
    els.manifestVersionBadge.textContent = state.manifest.version;
  }
  if (els.manifestUpdatedMeta) {
    els.manifestUpdatedMeta.textContent = state.manifest.updated
      ? `Updated ${state.manifest.updated} \u00b7 `
      : '';
  }

  for (const id of ['full', 'novoice']) {
    const variant = getManifestVariant(id);
    if (!variant) continue;

    const nameEl = $(`variant-${id}-name`);
    const badgeEl = $(`variant-${id}-badge`);
    const taglineEl = $(`variant-${id}-tagline`);
    const descEl = $(`variant-${id}-desc`);
    const metaEl = $(`variant-${id}-meta`);

    if (nameEl && variant.name) nameEl.textContent = variant.name;
    if (badgeEl && variant.badge) badgeEl.textContent = variant.badge;
    if (taglineEl && variant.tagline) taglineEl.textContent = variant.tagline;
    if (descEl && variant.description) descEl.textContent = variant.description;
    if (metaEl) {
      const sizeStr = typeof variant.size === 'number' && variant.size > 0
        ? ` \u00b7 ${formatBytes(variant.size)}`
        : '';
      metaEl.textContent = `${variant.file}${sizeStr}`;
    }
  }

  const dsp = state.manifest.dsp;
  if (dsp && typeof dsp.size === 'number' && dsp.size > 0 && els.dspHelperText) {
    els.dspHelperText.textContent = `Includes ${dsp.file} (${formatBytes(dsp.size)}). Identical regions are automatically skipped via MD5 check — saving ~40 s on updates!`;
  }
  if (monitor.lastInfo) {
    updateMonitorVersionNotice(monitor.lastInfo.ver);
  }
}

function updateVariantSelectionUI() {
  for (const card of els.variantCards) {
    card.classList.toggle('selected', card.dataset.variant === state.selectedVariant);
  }
  els.customFwBox.classList.toggle('hidden', state.selectedVariant !== 'custom');
  updateFlashPlanSummary();
}

function updateFlashPlanSummary() {
  const parts = [];
  if (els.chkIncludeDsp.checked) {
    parts.push(`DSP Firmware (${formatAddr(FLASH_ADDR.DSP)})`);
  }
  if (state.channelsFile) {
    parts.push(`Channel List (${formatAddr(FLASH_ADDR.CHANNELS)})`);
  }

  if (state.selectedVariant === 'custom') {
    const label = state.customFirmware ? state.customFirmware.name : 'Custom .bin (pick a file above)';
    parts.push(`${label} (${formatAddr(FLASH_ADDR.FIRMWARE)})`);
  } else {
    const v = getManifestVariant(state.selectedVariant);
    parts.push(`${v ? v.name : state.selectedVariant} (${formatAddr(FLASH_ADDR.FIRMWARE)})`);
  }

  els.flashPlanSummary.textContent = `Will write: ${parts.join(' \u2192 ')}`;
}

// ---------------------------------------------------------------------------
// Remote Binary Fetcher (with optional manifest MD5 verification)
// ---------------------------------------------------------------------------
async function fetchFirmwareBinary(fileName, expectedMd5, friendlyLabel) {
  const url = `./firmware/${encodeURIComponent(fileName)}`;
  appendLog(`Downloading ${friendlyLabel} (${fileName})...`);
  let res;
  try {
    res = await fetch(url, { cache: 'no-cache' });
  } catch (_) {
    throw new BurnError(
      `Could not download ${friendlyLabel} (${fileName}). Check your internet connection and try again.`,
      'FETCH_FAILED'
    );
  }

  if (!res.ok) {
    throw new BurnError(
      `${friendlyLabel} (${fileName}) is not available on the server yet (HTTP ${res.status}).`,
      'FETCH_HTTP_ERROR'
    );
  }

  const bytes = new Uint8Array(await res.arrayBuffer());
  if (bytes.length === 0) {
    throw new BurnError(`${friendlyLabel} (${fileName}) is empty.`, 'EMPTY_BINARY');
  }

  if (expectedMd5 && typeof expectedMd5 === 'string') {
    const actualMd5 = toHex(md5Bytes(bytes));
    if (actualMd5 !== expectedMd5.toLowerCase()) {
      throw new BurnError(
        `Downloaded ${friendlyLabel} failed integrity check (expected ${expectedMd5.toLowerCase()}, got ${actualMd5}). Please refresh the page and try again.`,
        'DOWNLOAD_MD5_MISMATCH'
      );
    }
  }

  return bytes;
}

// ---------------------------------------------------------------------------
// File Input Handlers (Tab 1)
// ---------------------------------------------------------------------------
async function handleCustomFirmwareChange(e) {
  const file = e.target.files?.[0];
  if (!file) {
    state.customFirmware = null;
    els.customFwMeta.textContent = 'No custom firmware selected';
    els.customFwMeta.className = 'file-meta';
    els.variantCustomMeta.textContent = 'Max 1,048,576 bytes';
    updateFlashPlanSummary();
    return;
  }

  if (file.size === 0 || file.size > FLASH_LIMITS.FIRMWARE_MAX) {
    state.customFirmware = null;
    els.customFwMeta.textContent = `Invalid size (${file.size.toLocaleString()} bytes) \u2014 must be 1 to ${FLASH_LIMITS.FIRMWARE_MAX.toLocaleString()} bytes.`;
    els.customFwMeta.className = 'file-meta invalid';
    updateFlashPlanSummary();
    return;
  }

  const bytes = new Uint8Array(await file.arrayBuffer());
  state.customFirmware = { name: file.name, bytes };
  els.customFwMeta.textContent = `${file.name} (${formatBytes(bytes.length)}) \u2014 Ready`;
  els.customFwMeta.className = 'file-meta valid';
  els.variantCustomMeta.textContent = `${file.name} \u00b7 ${formatBytes(bytes.length)}`;
  updateFlashPlanSummary();
}

function setFlashTabChannelsBinary(name, bytes, sourceNote = '') {
  const validMagic = hasChannelListMagic(bytes);
  state.channelsFile = { name, bytes, hasValidMagic: validMagic };

  if (validMagic) {
    const suffix = sourceNote ? ` (${sourceNote})` : '';
    els.channelsFileMeta.textContent = `${name} (${formatBytes(bytes.length)}) \u2014 Valid channel list${suffix}`;
    els.channelsFileMeta.className = 'file-meta valid';
  } else {
    els.channelsFileMeta.textContent = `${name} (${formatBytes(bytes.length)}) \u2014 Note: no "OCHL" header detected; double-check this file`;
    els.channelsFileMeta.className = 'file-meta warn';
  }
  els.btnClearChannels.classList.remove('hidden');
  updateFlashPlanSummary();
}

async function handleChannelsFileChange(e) {
  const file = e.target.files?.[0];
  if (!file) {
    clearChannelsFile();
    return;
  }

  if (file.size === 0 || file.size > FLASH_LIMITS.CHANNELS_MAX) {
    state.channelsFile = null;
    els.channelsFileMeta.textContent = `Invalid size (${file.size.toLocaleString()} bytes) \u2014 max is ${FLASH_LIMITS.CHANNELS_MAX.toLocaleString()} bytes (64 KB).`;
    els.channelsFileMeta.className = 'file-meta invalid';
    els.btnClearChannels.classList.remove('hidden');
    updateFlashPlanSummary();
    return;
  }

  const bytes = new Uint8Array(await file.arrayBuffer());
  setFlashTabChannelsBinary(file.name, bytes);
}

function clearChannelsFile() {
  state.channelsFile = null;
  els.channelsFileInput.value = '';
  els.channelsFileMeta.textContent = 'None selected (keeps existing channels)';
  els.channelsFileMeta.className = 'file-meta';
  els.btnClearChannels.classList.add('hidden');
  updateFlashPlanSummary();
}

async function handleRestoreFileChange(e) {
  const file = e.target.files?.[0];
  if (!file) {
    state.restoreFile = null;
    els.restoreFileMeta.textContent = 'No file selected';
    els.restoreFileMeta.className = 'file-meta';
    updateActionButtons();
    return;
  }

  if (file.size !== FLASH_LIMITS.FULL_SIZE) {
    state.restoreFile = null;
    els.restoreFileMeta.textContent = `Wrong size (${file.size.toLocaleString()} bytes) \u2014 backup must be exactly ${FLASH_LIMITS.FULL_SIZE.toLocaleString()} bytes (4 MB).`;
    els.restoreFileMeta.className = 'file-meta invalid';
    updateActionButtons();
    return;
  }

  const bytes = new Uint8Array(await file.arrayBuffer());
  state.restoreFile = { name: file.name, bytes };
  els.restoreFileMeta.textContent = `${file.name} (4.00 MB) \u2014 Ready to restore`;
  els.restoreFileMeta.className = 'file-meta valid';
  updateActionButtons();
}

async function handleRestoreSettingsFileChange(e) {
  const file = e.target.files?.[0];
  if (!file) {
    state.restoreSettingsFile = null;
    els.restoreSettingsMeta.textContent = 'No settings file selected';
    els.restoreSettingsMeta.className = 'file-meta';
    updateActionButtons();
    return;
  }

  if (file.size !== FLASH_LIMITS.SETTINGS_SIZE) {
    state.restoreSettingsFile = null;
    els.restoreSettingsMeta.textContent = `Wrong size (${file.size.toLocaleString()} bytes) \u2014 settings backup must be exactly ${FLASH_LIMITS.SETTINGS_SIZE.toLocaleString()} bytes (64 KB).`;
    els.restoreSettingsMeta.className = 'file-meta invalid';
    updateActionButtons();
    return;
  }

  const bytes = new Uint8Array(await file.arrayBuffer());
  state.restoreSettingsFile = { name: file.name, bytes };
  els.restoreSettingsMeta.textContent = `${file.name} (64.0 KB) \u2014 Ready to restore`;
  els.restoreSettingsMeta.className = 'file-meta valid';
  updateActionButtons();
}

// ---------------------------------------------------------------------------
// Backup (4 MB Full / 64 KB Calibration / 64 KB Settings) — Tab 1
// ---------------------------------------------------------------------------
async function runBackupRegion({ addr, size, label, filenamePrefix, markDone = false }) {
  if (!state.serialSupported || state.busy) return;
  if (monitor.connected) await disconnectMonitor();

  hideResult(els.backupResult);
  let port;
  try {
    port = await requestRadioPort();
  } catch (err) {
    if (err && err.name === 'NotFoundError') return;
    showResult(els.backupResult, 'error', `<div class="result-title">Could not select port</div>${escapeHtml(formatSerialError(err))}`);
    return;
  }

  setBusy(true);
  const progress = createProgressController('backup');
  progress.show('Preparing RAM burner...');
  appendLog(`--- Starting ${label} (${formatAddr(addr)}, ${formatBytes(size)}) ---`);

  const burner = new CskBurner({ onLog: appendLog });
  try {
    const burnerBytes = await fetchFirmwareBinary(
      state.manifest.burner.file,
      state.manifest.burner.md5,
      'RAM burner'
    );

    progress.update({ status: 'Connecting to radio in Burn Mode...', current: 0, total: 100, showEta: false });
    await burner.connect(port);

    progress.update({ status: 'Loading RAM burner...', current: 0, total: burnerBytes.length, showEta: false });
    await burner.loadBurner(burnerBytes, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Loading RAM burner...', current: sent, total, showEta: false });
      },
    });

    progress.startTimer();
    const { data, md5 } = await burner.readAndVerify(addr, size, {
      onProgress: (read, total) => {
        progress.update({ status: `Reading ${label}...`, current: read, total, showEta: true });
      },
      onVerifyStart: () => {
        progress.update({
          status: `Verifying ${label} MD5 with radio hardware...`,
          current: size,
          total: size,
          showEta: false,
        });
      },
    });

    const filename = `${filenamePrefix}-${todayDateStamp()}.bin`;
    if (state.lastBackupUrl) URL.revokeObjectURL(state.lastBackupUrl);
    const blob = new Blob([data], { type: 'application/octet-stream' });
    state.lastBackupUrl = URL.createObjectURL(blob);
    triggerBlobDownload(state.lastBackupUrl, filename);
    if (markDone) markBackupDone();

    const endAddr = addr + size - 1;
    progress.complete(`${label} complete & verified!`);
    appendLog(`Saved ${label} as ${filename} (MD5: ${md5}).`);

    showResult(
      els.backupResult,
      'success',
      `
        <div class="result-title">${escapeHtml(label)} Complete &amp; MD5 Verified</div>
        <div>
          Saved as <code>${escapeHtml(filename)}</code> (${formatBytes(size)}). Keep it in a safe place!
          <br><strong>Next:</strong> Turn the radio OFF and re-enter Burn Mode before your next flash action.
        </div>
        <div class="result-hashes">MD5 (${formatAddr(addr)} &ndash; ${formatAddr(endAddr)}): ${escapeHtml(md5)}</div>
        <div class="result-actions">
          <button type="button" id="btn-redownload-backup" class="btn btn-secondary">Download Again</button>
        </div>
      `
    );

    const redownloadBtn = $('btn-redownload-backup');
    if (redownloadBtn) {
      redownloadBtn.addEventListener('click', () => {
        if (state.lastBackupUrl) triggerBlobDownload(state.lastBackupUrl, filename);
      });
    }
  } catch (err) {
    const msg = formatSerialError(err);
    appendLog(`ERROR: ${msg}`);
    progress.fail(`${label} failed`);
    els.logDetails.open = true;
    showResult(
      els.backupResult,
      'error',
      `<div class="result-title">${escapeHtml(label)} Failed</div><div>${escapeHtml(msg)}</div>`
    );
  } finally {
    await burner.disconnect();
    setBusy(false);
  }
}

function runBackup() {
  return runBackupRegion({
    addr: FLASH_ADDR.FULL,
    size: FLASH_LIMITS.FULL_SIZE,
    label: '4 MB Radio Backup',
    filenamePrefix: 'c62-backup',
    markDone: true,
  });
}

function runQuickCalBackup() {
  return runBackupRegion({
    addr: FLASH_ADDR.CALIBRATION,
    size: FLASH_LIMITS.CALIBRATION_SIZE,
    label: 'Calibration Backup (64 KB)',
    filenamePrefix: 'c62-calibration',
    markDone: true,
  });
}

function runSettingsBackup() {
  return runBackupRegion({
    addr: FLASH_ADDR.SETTINGS,
    size: FLASH_LIMITS.SETTINGS_SIZE,
    label: 'Settings & M1-M200 Backup (64 KB)',
    filenamePrefix: 'c62-settings',
    markDone: false,
  });
}

// ---------------------------------------------------------------------------
// Restore (4 MB Full Write with Calibration Guard + 64 KB Settings) — Tab 1
// ---------------------------------------------------------------------------
async function runRestore() {
  if (!state.serialSupported || state.busy || !state.restoreFile) return;
  if (monitor.connected) await disconnectMonitor();

  const confirmed = window.confirm(
    `Restore "${state.restoreFile.name}" (4 MB) to your radio?\n\nThis overwrites flash memory (firmware, DSP, channels, settings). If calibration at 0x3B0000 differs from this radio, you will be prompted to preserve it. Make sure your radio is in Burn Mode.`
  );
  if (!confirmed) return;

  hideResult(els.backupResult);
  let port;
  try {
    port = await requestRadioPort();
  } catch (err) {
    if (err && err.name === 'NotFoundError') return;
    showResult(els.backupResult, 'error', `<div class="result-title">Could not select port</div>${escapeHtml(formatSerialError(err))}`);
    return;
  }

  setBusy(true);
  const progress = createProgressController('backup');
  progress.show('Preparing RAM burner...');
  appendLog(`--- Starting 4 MB restore (${state.restoreFile.name}) ---`);

  const burner = new CskBurner({ onLog: appendLog });
  try {
    const burnerBytes = await fetchFirmwareBinary(
      state.manifest.burner.file,
      state.manifest.burner.md5,
      'RAM burner'
    );

    progress.update({ status: 'Connecting to radio in Burn Mode...', current: 0, total: 100, showEta: false });
    await burner.connect(port);

    progress.update({ status: 'Loading RAM burner...', current: 0, total: burnerBytes.length, showEta: false });
    await burner.loadBurner(burnerBytes, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Loading RAM burner...', current: sent, total, showEta: false });
      },
    });

    // WEB-10: Compare factory calibration MD5 at 0x3B0000..0x3C0000 before overwriting
    progress.update({ status: 'Checking factory calibration (0x3B0000)...', current: 0, total: 100, showEta: false });
    const fileBytes = state.restoreFile.bytes;
    const calAddr = FLASH_ADDR.CALIBRATION;
    const calSize = FLASH_LIMITS.CALIBRATION_SIZE;
    const radioCalMd5 = toHex(await burner.flashMd5(calAddr, calSize));
    const fileCalMd5 = toHex(md5Bytes(fileBytes.subarray(calAddr, calAddr + calSize)));

    let preserveCal = false;
    if (radioCalMd5 !== fileCalMd5) {
      appendLog(`Calibration MD5 differs at 0x3B0000 (radio ${radioCalMd5} vs file ${fileCalMd5}).`);
      preserveCal = window.confirm(
        `Factory Calibration Mismatch (0x3B0000)!\n\nThis backup's calibration differs from the radio currently connected (likely backed up from a different C62 unit).\n\nClick OK to PRESERVE this radio's calibration (writes 0x000000..0x3AFFFF and 0x3C0000..0x3FFFFF — recommended).\nClick Cancel to overwrite the entire 4 MB flash including calibration.`
      );
    }

    progress.startTimer();
    const hashLines = [];
    if (preserveCal) {
      appendLog('Preserving radio calibration at 0x3B0000..0x3BFFFF.');
      const seg1 = fileBytes.subarray(0, calAddr);
      const seg2Addr = calAddr + calSize;
      const seg2 = fileBytes.subarray(seg2Addr);
      const totalBytes = seg1.length + seg2.length;

      const r1 = await burner.writeAndVerify(0, seg1, {
        onProgress: (sent) => {
          progress.update({ status: 'Restoring 0x000000..0x3AFFFF (preserving calibration)...', current: sent, total: totalBytes, showEta: true });
        },
        onVerifyStart: () => {
          progress.update({ status: 'Verifying 0x000000..0x3AFFFF MD5...', current: seg1.length, total: totalBytes, showEta: false });
        },
      });
      hashLines.push(`0x000000 - 0x3AFFFF  MD5: ${r1.md5}`);

      const r2 = await burner.writeAndVerify(seg2Addr, seg2, {
        onProgress: (sent) => {
          progress.update({ status: 'Restoring 0x3C0000..0x3FFFFF...', current: seg1.length + sent, total: totalBytes, showEta: true });
        },
        onVerifyStart: () => {
          progress.update({ status: 'Verifying 0x3C0000..0x3FFFFF MD5...', current: totalBytes, total: totalBytes, showEta: false });
        },
      });
      hashLines.push(`0x3B0000 - 0x3BFFFF  PRESERVED (MD5: ${radioCalMd5})`);
      hashLines.push(`0x3C0000 - 0x3FFFFF  MD5: ${r2.md5}`);
    } else {
      const { md5 } = await burner.writeAndVerify(FLASH_ADDR.FULL, fileBytes, {
        onProgress: (sent, total) => {
          progress.update({ status: 'Restoring 4 MB backup to flash...', current: sent, total, showEta: true });
        },
        onVerifyStart: () => {
          progress.update({
            status: 'Verifying restored 4 MB flash MD5...',
            current: FLASH_LIMITS.FULL_SIZE,
            total: FLASH_LIMITS.FULL_SIZE,
            showEta: false,
          });
        },
      });
      hashLines.push(`MD5 (0x000000 - 0x3FFFFF): ${md5}`);
    }

    progress.complete('Stock backup restored & verified!');
    appendLog('Restore complete.');
    showResult(
      els.backupResult,
      'success',
      `
        <div class="result-title">Backup Restored &amp; MD5 Verified</div>
        <div>Done! Turn your radio <strong>OFF</strong>, unplug the cable, and turn it back <strong>ON</strong>.</div>
        <div class="result-hashes">${escapeHtml(hashLines.join('\n'))}</div>
      `
    );
  } catch (err) {
    const msg = formatSerialError(err);
    appendLog(`ERROR: ${msg}`);
    progress.fail('Restore failed');
    els.logDetails.open = true;
    showResult(
      els.backupResult,
      'error',
      `<div class="result-title">Restore Failed</div><div>${escapeHtml(msg)}</div>`
    );
  } finally {
    await burner.disconnect();
    setBusy(false);
  }
}

async function runSettingsRestore() {
  if (!state.serialSupported || state.busy || !state.restoreSettingsFile) return;
  if (monitor.connected) await disconnectMonitor();

  const confirmed = window.confirm(
    `Restore "${state.restoreSettingsFile.name}" (64 KB) to 0x2B0000?\n\nThis restores your saved settings and on-radio M1-M200 memory channels without touching firmware, channel list, or calibration. Make sure your radio is in Burn Mode.`
  );
  if (!confirmed) return;

  hideResult(els.backupResult);
  let port;
  try {
    port = await requestRadioPort();
  } catch (err) {
    if (err && err.name === 'NotFoundError') return;
    showResult(els.backupResult, 'error', `<div class="result-title">Could not select port</div>${escapeHtml(formatSerialError(err))}`);
    return;
  }

  setBusy(true);
  const progress = createProgressController('backup');
  progress.show('Preparing RAM burner...');
  appendLog(`--- Restoring 64 KB settings (${state.restoreSettingsFile.name}) to 0x2B0000 ---`);

  const burner = new CskBurner({ onLog: appendLog });
  try {
    const burnerBytes = await fetchFirmwareBinary(
      state.manifest.burner.file,
      state.manifest.burner.md5,
      'RAM burner'
    );

    progress.update({ status: 'Connecting to radio in Burn Mode...', current: 0, total: 100, showEta: false });
    await burner.connect(port);

    progress.update({ status: 'Loading RAM burner...', current: 0, total: burnerBytes.length, showEta: false });
    await burner.loadBurner(burnerBytes, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Loading RAM burner...', current: sent, total, showEta: false });
      },
    });

    progress.startTimer();
    const { md5 } = await burner.writeAndVerify(FLASH_ADDR.SETTINGS, state.restoreSettingsFile.bytes, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Restoring Settings & M1-M200 (0x2B0000)...', current: sent, total, showEta: true });
      },
      onVerifyStart: () => {
        progress.update({
          status: 'Verifying Settings MD5...',
          current: FLASH_LIMITS.SETTINGS_SIZE,
          total: FLASH_LIMITS.SETTINGS_SIZE,
          showEta: false,
        });
      },
    });

    progress.complete('Settings restored & verified!');
    appendLog(`Settings restore complete (MD5: ${md5}).`);
    showResult(
      els.backupResult,
      'success',
      `
        <div class="result-title">Settings &amp; M1&ndash;M200 Restored &amp; Verified</div>
        <div>Turn your radio <strong>OFF</strong>, unplug the cable, and turn it back <strong>ON</strong>.</div>
        <div class="result-hashes">0x2B0000  settings (64.0 KB)  MD5: ${escapeHtml(md5)}</div>
      `
    );
  } catch (err) {
    const msg = formatSerialError(err);
    appendLog(`ERROR: ${msg}`);
    progress.fail('Settings restore failed');
    els.logDetails.open = true;
    showResult(
      els.backupResult,
      'error',
      `<div class="result-title">Settings Restore Failed</div><div>${escapeHtml(msg)}</div>`
    );
  } finally {
    await burner.disconnect();
    setBusy(false);
  }
}

// ---------------------------------------------------------------------------
// Flash Ultra 62 Firmware (DSP -> Optional Channels -> Firmware last) — Tab 1
// ---------------------------------------------------------------------------
async function runFlash() {
  if (!state.serialSupported || state.busy) return;
  if (monitor.connected) await disconnectMonitor();

  hideResult(els.flashResult);

  if (state.selectedVariant === 'custom' && !state.customFirmware) {
    showResult(
      els.flashResult,
      'error',
      `<div class="result-title">No custom firmware selected</div><div>Please choose a local <code>.bin</code> firmware file (up to 1&nbsp;MB) first.</div>`
    );
    return;
  }

  // WEB-10: One-time backup reminder before flashing
  if (!hasBackupDone()) {
    const ok = window.confirm(
      `No radio backup has been saved in this browser yet.\n\nWe strongly recommend clicking "Back Up Radio (4 MB)" or "Quick Calibration Backup (64 KB)" in Step 2 first so your radio's unique factory calibration (0x3B0000) is safe.\n\nContinue flashing anyway?`
    );
    if (!ok) return;
  }

  let port;
  try {
    port = await requestRadioPort();
  } catch (err) {
    if (err && err.name === 'NotFoundError') return;
    showResult(els.flashResult, 'error', `<div class="result-title">Could not select port</div>${escapeHtml(formatSerialError(err))}`);
    return;
  }

  setBusy(true);
  const progress = createProgressController('flash');
  let currentPhase = 'connect';
  setFlashPhase('connect');
  progress.show('Downloading firmware files...');
  appendLog('--- Starting Ultra 62 flash ---');

  const burner = new CskBurner({ onLog: appendLog });
  try {
    const burnerBytes = await fetchFirmwareBinary(
      state.manifest.burner.file,
      state.manifest.burner.md5,
      'RAM burner'
    );

    /** @type {Array<{ label: string, addr: number, bytes: Uint8Array }>} */
    const writeQueue = [];

    if (els.chkIncludeDsp.checked) {
      const dspBytes = await fetchFirmwareBinary(
        state.manifest.dsp.file,
        state.manifest.dsp.md5,
        'DSP Firmware'
      );
      if (dspBytes.length > FLASH_LIMITS.DSP_MAX) {
        throw new BurnError(
          `DSP firmware is too large (${dspBytes.length.toLocaleString()} bytes, max ${FLASH_LIMITS.DSP_MAX.toLocaleString()}).`,
          'TOO_LARGE'
        );
      }
      writeQueue.push({
        label: 'DSP Firmware',
        addr: FLASH_ADDR.DSP,
        bytes: dspBytes,
      });
    }

    if (state.channelsFile) {
      writeQueue.push({
        label: `Channel List (${state.channelsFile.name})`,
        addr: FLASH_ADDR.CHANNELS,
        bytes: state.channelsFile.bytes,
      });
    }

    if (state.selectedVariant === 'custom') {
      writeQueue.push({
        label: `Custom Firmware (${state.customFirmware.name})`,
        addr: FLASH_ADDR.FIRMWARE,
        bytes: state.customFirmware.bytes,
      });
    } else {
      const variant = getManifestVariant(state.selectedVariant);
      if (!variant) {
        throw new BurnError('Selected firmware variant was not found in manifest.', 'BAD_VARIANT');
      }
      const fwBytes = await fetchFirmwareBinary(variant.file, variant.md5, variant.name);
      if (fwBytes.length > FLASH_LIMITS.FIRMWARE_MAX) {
        throw new BurnError(
          `${variant.name} is ${fwBytes.length.toLocaleString()} bytes, exceeding the 1 MB firmware slot.`,
          'FW_TOO_LARGE'
        );
      }
      writeQueue.push({
        label: variant.name,
        addr: FLASH_ADDR.FIRMWARE,
        bytes: fwBytes,
      });
    }

    currentPhase = 'connect';
    setFlashPhase('connect');
    progress.update({ status: 'Connecting to radio in Burn Mode...', current: 0, total: 100, showEta: false });
    await burner.connect(port);

    currentPhase = 'burner';
    setFlashPhase('burner');
    progress.update({ status: 'Loading RAM burner...', current: 0, total: burnerBytes.length, showEta: false });
    await burner.loadBurner(burnerBytes, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Loading RAM burner...', current: sent, total, showEta: false });
      },
    });

    const totalWriteBytes = writeQueue.reduce((sum, item) => sum + item.bytes.length, 0);
    let completedBytes = 0;
    const verifiedResults = [];

    progress.startTimer();
    for (const item of writeQueue) {
      // WEB-04: Pre-write MD5 check — skip regions already identical on flash
      const localMd5 = toHex(md5Bytes(item.bytes));
      let sameOnFlash = false;
      try {
        progress.update({
          status: `Checking ${item.label} (${formatAddr(item.addr)})...`,
          current: completedBytes,
          total: totalWriteBytes,
          showEta: false,
        });
        const radioMd5 = toHex(await burner.flashMd5(item.addr, item.bytes.length));
        if (radioMd5 === localMd5) {
          sameOnFlash = true;
        }
      } catch (_) {
        sameOnFlash = false;
      }

      if (sameOnFlash) {
        appendLog(`${item.label} (${formatAddr(item.addr)}) already up to date — skipped (MD5: ${localMd5}).`);
        completedBytes += item.bytes.length;
        progress.update({
          status: `${item.label}: Already up to date \u2014 skipped`,
          current: completedBytes,
          total: totalWriteBytes,
          showEta: false,
        });
        verifiedResults.push({ label: item.label, addr: item.addr, md5: localMd5, size: item.bytes.length, skipped: true });
        continue;
      }

      currentPhase = 'write';
      setFlashPhase('write');
      const { md5 } = await burner.writeAndVerify(item.addr, item.bytes, {
        onProgress: (sent) => {
          progress.update({
            status: `Writing ${item.label} (${formatAddr(item.addr)})...`,
            current: completedBytes + sent,
            total: totalWriteBytes,
            showEta: true,
          });
        },
        onVerifyStart: () => {
          currentPhase = 'verify';
          setFlashPhase('verify');
          progress.update({
            status: `Verifying ${item.label} MD5...`,
            current: completedBytes + item.bytes.length,
            total: totalWriteBytes,
            showEta: false,
          });
        },
      });
      completedBytes += item.bytes.length;
      verifiedResults.push({ label: item.label, addr: item.addr, md5, size: item.bytes.length, skipped: false });
    }

    currentPhase = 'done';
    setFlashPhase('done');
    progress.complete('All regions written & MD5 verified!');
    appendLog('Flash finished successfully!');

    const hashLines = verifiedResults
      .map((r) => `${formatAddr(r.addr)}  ${r.label} (${formatBytes(r.size)})  ${r.skipped ? 'Already up to date — skipped  ' : ''}MD5: ${r.md5}`)
      .join('\n');

    showResult(
      els.flashResult,
      'success',
      `
        <div class="result-title">Ultra 62 Flash Complete!</div>
        <div>
          <strong>Next step:</strong> Turn the radio <strong>OFF</strong>, unplug the cable, and turn it back <strong>ON</strong> &mdash;
          you should see the <strong>ULTRA 62</strong> splash screen!
        </div>
        <div class="result-hashes">${escapeHtml(hashLines)}</div>
      `
    );
  } catch (err) {
    const msg = formatSerialError(err);
    appendLog(`ERROR: ${msg}`);
    setFlashPhase(currentPhase, true);
    progress.fail('Flashing stopped');
    els.logDetails.open = true;
    showResult(
      els.flashResult,
      'error',
      `<div class="result-title">Flashing Failed</div><div>${escapeHtml(msg)}</div>`
    );
  } finally {
    await burner.disconnect();
    setBusy(false);
  }
}

// ===========================================================================
// TAB 2: SIMPLE VISUAL CHANNEL EDITOR
// ===========================================================================

// Cached HTML options for FM RX/TX Tone selectors (Off + 50 CTCSS + 104 DCS N + 104 DCS I)
const TONE_OPTIONS_HTML = (() => {
  const parts = ['<option value="">Off</option>'];
  parts.push('<optgroup label="CTCSS (Hz)">');
  for (const tenths of CTCSS_TONES) {
    const label = `${Math.floor(tenths / 10)}.${tenths % 10}`;
    parts.push(`<option value="${label}">${label} Hz</option>`);
  }
  parts.push('</optgroup><optgroup label="DCS Normal">');
  for (const code of DCS_CODES) {
    parts.push(`<option value="D${code}N">D${code}N</option>`);
  }
  parts.push('</optgroup><optgroup label="DCS Inverted">');
  for (const code of DCS_CODES) {
    parts.push(`<option value="D${code}I">D${code}I</option>`);
  }
  parts.push('</optgroup>');
  return parts.join('');
})();

const CHANNEL_MODES = [
  { value: 'FM', label: 'FM / NFM / NFM+' },
  { value: 'AM', label: 'AM Avia' },
  { value: 'AUTO', label: 'AUTO (Détect.)' },
  { value: 'DMR', label: 'DMR' },
  { value: 'P25', label: 'P25' },
  { value: 'P25_SITE', label: 'P25 Site' },
  { value: 'YSF', label: 'YSF' },
  { value: 'DSTAR', label: 'D-STAR' },
  { value: 'TETRA', label: 'TETRA' },
  { value: 'NXDN', label: 'NXDN' },
  { value: 'M17', label: 'M17' },
  { value: 'POCSAG', label: 'POCSAG' },
  { value: 'TETRAPOL', label: 'TETRAPOL (380-400)' },
];

function createEmptyModel() {
  return {
    channels: [],
    dmrContacts: [],
    nxdnContacts: [],
    p25Tgs: [],
    p25Rids: [],
    p25Sites: [],
    tetraFilters: [],
    tetraIds: [],
    tetraLas: [],
    tetraRanges: [],
  };
}

function cloneChannelModel(src) {
  const base = createEmptyModel();
  if (!src) return base;
  const copy = {
    channels: (src.channels || []).map((ch) => ({
      name: String(ch.name ?? ''),
      mode: ch.mode ?? OPMODE.FM,
      rxHz: Number(ch.rxHz ?? 146520000),
      txHz: Number(ch.txHz ?? ch.rxHz ?? 146520000),
      bw: ch.bw ?? 25000,
      rxOnly: Boolean(ch.rxOnly),
      scanSkip: Boolean(ch.scanSkip),
      rxTone: String(ch.rxTone ?? ''),
      txTone: String(ch.txTone ?? ''),
      dmrKey: String(ch.dmrKey ?? ''),
      dmrKeyId: ch.dmrKeyId ?? 1,
      dmrBpKey: Number(ch.dmrBpKey ?? 0),
      dmrTg: Number(ch.dmrTg ?? 0),
      dmrCc: ch.dmrCc !== undefined && ch.dmrCc !== null && ch.dmrCc !== '' ? Number(ch.dmrCc) : null,
      dmrTs: Number(ch.dmrTs ?? 0),
      dmrPrivate: Boolean(ch.dmrPrivate),
      nxdnRan: ch.nxdnRan !== undefined && ch.nxdnRan !== null && ch.nxdnRan !== '' ? Number(ch.nxdnRan) : null,
      nxdnTg: Number(ch.nxdnTg ?? 0),
      nxdnLcn: Number(ch.nxdnLcn ?? 0),
      nac: ch.nac !== undefined && ch.nac !== null ? Number(ch.nac) : null,
      p25Site: Boolean(ch.p25Site),
      siteIndex: ch.siteIndex ?? null,
      siteCcs: Array.isArray(ch.siteCcs)
        ? [...ch.siteCcs]
        : (ch.p25Site && src.p25Sites?.[ch.siteIndex]?.ccs
            ? [...src.p25Sites[ch.siteIndex].ccs]
            : []),
      dgId: Number(ch.dgId ?? 0),
      txDgId: Number(ch.txDgId ?? 0),
    })),
    dmrContacts: (src.dmrContacts || []).map((c) => ({
      id: Number(c.id),
      name: String(c.name ?? ''),
      private: Boolean(c.private),
      block: Boolean(c.block),
      priority: Number(c.priority ?? 0),
    })),
    nxdnContacts: (src.nxdnContacts || []).map((c) => ({ id: Number(c.id), name: String(c.name ?? '') })),
    p25Tgs: (src.p25Tgs || []).map((t) => ({
      tgid: Number(t.tgid),
      alias: String(t.alias ?? ''),
      allow: Boolean(t.allow),
      block: Boolean(t.block),
      save: Boolean(t.save),
      priority: Number(t.priority ?? 0),
      nac: Number(t.nac ?? 0),
      sysId: Number(t.sysId ?? 0),
    })),
    p25Rids: (src.p25Rids || []).map((r) => ({ rid: Number(r.rid), name: String(r.name ?? '') })),
    p25Sites: (src.p25Sites || []).map((s) => ({ name: String(s.name ?? ''), ccs: [...(s.ccs || [])] })),
    tetraFilters: (src.tetraFilters || []).map((f) => ({ id: f.id, name: String(f.name ?? '') })),
    tetraIds: (src.tetraIds || []).map((t) => ({
      ssi: Number(t.ssi),
      name: String(t.name ?? ''),
      mask: Number(t.mask ?? 0),
      priority: Number(t.priority ?? 0),
    })),
    tetraLas: (src.tetraLas || []).map((l) => ({ la: Number(l.la), name: String(l.name ?? '') })),
    tetraRanges: (src.tetraRanges || []).map((r) => ({ ...r })),
  };
  return copy;
}

function modelIsNonEmpty(m) {
  if (!m) return false;
  return (
    (m.channels?.length || 0) > 0 ||
    (m.dmrContacts?.length || 0) > 0 ||
    (m.nxdnContacts?.length || 0) > 0 ||
    (m.p25Tgs?.length || 0) > 0 ||
    (m.p25Rids?.length || 0) > 0 ||
    (m.tetraIds?.length || 0) > 0 ||
    (m.tetraFilters?.length || 0) > 0 ||
    (m.tetraLas?.length || 0) > 0 ||
    (m.tetraRanges?.length || 0) > 0
  );
}

function scheduleChannelModelSave() {
  if (chState.saveTimer) clearTimeout(chState.saveTimer);
  chState.saveTimer = setTimeout(() => {
    chState.saveTimer = null;
    try {
      window.localStorage.setItem(CHLIST_STORAGE_KEY, JSON.stringify(chState.model));
    } catch (_) {
      // Ignore quota / private browsing errors
    }
  }, 300);
}

function loadSavedChannelModel() {
  try {
    const raw = window.localStorage.getItem(CHLIST_STORAGE_KEY);
    if (!raw) return createEmptyModel();
    const parsed = JSON.parse(raw);
    if (parsed && Array.isArray(parsed.channels)) {
      return cloneChannelModel(parsed);
    }
  } catch (_) {
    // Corrupted or unavailable storage
  }
  return createEmptyModel();
}

function saveUndoSnapshot() {
  chState.undoModel = cloneChannelModel(chState.model);
}

function showChResultWithUndo(kind, html) {
  const undoBtn = chState.undoModel
    ? '<div class="result-actions"><button type="button" id="btn-ch-undo" class="btn btn-secondary btn-sm">Undo</button></div>'
    : '';
  showResult(els.chResult, kind, `${html}${undoBtn}`);
  const btn = $('btn-ch-undo');
  if (btn) {
    btn.addEventListener('click', () => {
      if (!chState.undoModel) return;
      chState.model = chState.undoModel;
      chState.undoModel = null;
      hideResult(els.chResult);
      renderAllChannelEditor();
    });
  }
}

const TX_CAPABLE_MODES = new Set(['FM', 'DMR', 'P25', 'YSF', 'NXDN', 'DSTAR']);

function getChannelModeKey(ch) {
  if (ch.mode === OPMODE.P25 && ch.p25Site) return 'P25_SITE';
  switch (ch.mode) {
    case OPMODE.FM: return 'FM';
    case OPMODE.DMR: return 'DMR';
    case OPMODE.P25: return 'P25';
    case OPMODE.YSF: return 'YSF';
    case OPMODE.DSTAR: return 'DSTAR';
    case OPMODE.TETRA: return 'TETRA';
    case OPMODE.NXDN: return 'NXDN';
    case OPMODE.M17: return 'M17';
    case OPMODE.POCSAG: return 'POCSAG';
    case OPMODE.AM: return 'AM';
    case OPMODE.AUTO: return 'AUTO';
    case OPMODE.TETRAPOL: return 'TETRAPOL';
    default: return 'FM';
  }
}

function applyModeToChannel(ch, modeKey) {
  const prevKey = getChannelModeKey(ch);
  const preserveRxOnly = TX_CAPABLE_MODES.has(prevKey) && TX_CAPABLE_MODES.has(modeKey);
  const prevRxOnly = Boolean(ch.rxOnly);

  delete ch._nacInvalid;
  delete ch._ccsInvalid;
  delete ch._dgIdInvalid;
  ch.p25Site = false;
  ch.siteIndex = null;

  switch (modeKey) {
    case 'FM':
      ch.mode = OPMODE.FM;
      ch.bw = 25000;
      ch.rxOnly = preserveRxOnly ? prevRxOnly : false;
      if (!ch.txHz) ch.txHz = ch.rxHz;
      break;
    case 'DMR':
      ch.mode = OPMODE.DMR;
      ch.bw = 12500;
      ch.rxOnly = preserveRxOnly ? prevRxOnly : false;
      if (!ch.txHz) ch.txHz = ch.rxHz;
      break;
    case 'P25':
      ch.mode = OPMODE.P25;
      ch.bw = 12500;
      ch.rxOnly = preserveRxOnly ? prevRxOnly : true;
      if (!ch.txHz) ch.txHz = ch.rxHz;
      break;
    case 'P25_SITE':
      ch.mode = OPMODE.P25;
      ch.p25Site = true;
      ch.bw = 12500;
      ch.rxOnly = true;
      if (!Array.isArray(ch.siteCcs) || ch.siteCcs.length === 0) {
        const baseHz = Number.isInteger(ch.rxHz) && ch.rxHz > 0 ? ch.rxHz : 439125000;
        ch.siteCcs = [baseHz];
      }
      ch.rxHz = ch.siteCcs[0];
      ch.txHz = ch.siteCcs[0];
      break;
    case 'YSF':
      ch.mode = OPMODE.YSF;
      ch.bw = 12500;
      ch.rxOnly = preserveRxOnly ? prevRxOnly : true;
      if (!ch.txHz) ch.txHz = ch.rxHz;
      ch.dgId = Number.isInteger(ch.dgId) ? ch.dgId : 0;
      ch.txDgId = Number.isInteger(ch.txDgId) ? ch.txDgId : 0;
      break;
    case 'DSTAR':
      ch.mode = OPMODE.DSTAR;
      ch.bw = 12500;
      ch.rxOnly = preserveRxOnly ? prevRxOnly : false;
      if (!ch.txHz) ch.txHz = ch.rxHz;
      break;
    case 'TETRA':
      ch.mode = OPMODE.TETRA;
      ch.bw = 25000;
      ch.rxOnly = true;
      ch.txHz = ch.rxHz;
      break;
    case 'POCSAG':
      ch.mode = OPMODE.POCSAG;
      ch.bw = 25000;
      ch.rxOnly = true;
      ch.txHz = ch.rxHz;
      break;
    case 'AM':
      ch.mode = OPMODE.AM;
      ch.bw = 12500;
      ch.rxOnly = true;
      if (ch.rxHz < 108000000 || ch.rxHz > 137000000) ch.rxHz = 118000000;
      ch.txHz = ch.rxHz;
      break;
    case 'AUTO':
      ch.mode = OPMODE.AUTO;
      ch.bw = 12500;
      ch.rxOnly = true;
      ch.txHz = ch.rxHz;
      break;
    case 'TETRAPOL':
      ch.mode = OPMODE.TETRAPOL;
      ch.bw = 12500;
      ch.rxOnly = true;
      if (ch.rxHz < 380000000 || ch.rxHz > 400000000) ch.rxHz = 392005000;
      ch.txHz = ch.rxHz;
      break;
    case 'NXDN':
      ch.mode = OPMODE.NXDN;
      ch.bw = 12500;
      ch.rxOnly = preserveRxOnly ? prevRxOnly : true;
      if (!ch.txHz) ch.txHz = ch.rxHz;
      break;
    case 'M17':
      ch.mode = OPMODE.M17;
      ch.bw = 25000;
      ch.rxOnly = true;
      ch.txHz = ch.rxHz;
      break;
    default:
      ch.mode = OPMODE.FM;
  }
}

function buildNormalizedChannelModel() {
  const m = chState.model;
  const p25Sites = [];
  const channels = [];

  for (let i = 0; i < m.channels.length; i++) {
    const ch = m.channels[i];
    const rowNum = i + 1;
    if (ch._nacInvalid) {
      throw new Error(`Channel ${rowNum} (${ch.name || 'unnamed'}): P25 NAC "${ch._nacInvalid}" must be hex 000 to FFF`);
    }
    if (ch._ccsInvalid) {
      throw new Error(`Channel ${rowNum} (${ch.name || 'unnamed'}): ${ch._ccsInvalid}`);
    }
    if (ch.mode === OPMODE.YSF && ch._dgIdInvalid) {
      throw new Error(`Channel ${rowNum} (${ch.name || 'unnamed'}): YSF DG-ID must be 0 to 99`);
    }

    const out = { ...ch };
    if (out.mode === OPMODE.P25 && out.p25Site) {
      const ccs = Array.isArray(out.siteCcs) && out.siteCcs.length > 0 ? out.siteCcs : [];
      if (ccs.length === 0) {
        throw new Error(`Channel ${rowNum} (${out.name || 'unnamed'}): P25 Site needs at least 1 control channel frequency`);
      }
      const siteIdx = p25Sites.length;
      p25Sites.push({ name: out.name || `Site ${siteIdx + 1}`, ccs: [...ccs] });
      out.siteIndex = siteIdx;
      out.rxHz = ccs[0];
      out.txHz = ccs[0];
    } else {
      out.siteIndex = null;
    }
    channels.push(out);
  }

  return {
    channels,
    dmrContacts: m.dmrContacts,
    nxdnContacts: m.nxdnContacts,
    p25Tgs: m.p25Tgs,
    p25Rids: m.p25Rids,
    p25Sites,
    tetraFilters: m.tetraFilters,
    tetraIds: m.tetraIds,
    tetraLas: m.tetraLas,
    tetraRanges: m.tetraRanges,
  };
}

function computeChannelWarnings(model) {
  const warnings = [];
  const nameSeen = new Map();
  const freqSeen = new Map();
  let oobCount = 0;
  let longNameCount = 0;

  (model.channels || []).forEach((ch, idx) => {
    const num = idx + 1;
    const label = ch.name ? `"${ch.name}"` : `#${num}`;
    if (ch.name && ch.name.length > 12) {
      longNameCount++;
      if (longNameCount <= 3) {
        warnings.push(`Channel #${num} (${label}) is ${ch.name.length} chars — main screen shows 12 chars.`);
      }
    }
    if (Number.isInteger(ch.rxHz) && ch.rxHz > 0 && !isInC62Band(ch.rxHz)) {
      oobCount++;
      if (oobCount <= 3) {
        warnings.push(`Channel #${num} (${label}) RX ${formatFreqMhz(ch.rxHz)} MHz is outside C62 bands (137–174 / 400–480 MHz).`);
      }
    }
    if (!ch.rxOnly && Number.isInteger(ch.txHz) && ch.txHz > 0 && ch.txHz !== ch.rxHz && !isInC62Band(ch.txHz)) {
      oobCount++;
      if (oobCount <= 3) {
        warnings.push(`Channel #${num} (${label}) TX ${formatFreqMhz(ch.txHz)} MHz is outside C62 bands (137–174 / 400–480 MHz).`);
      }
    }
    const normName = (ch.name || '').trim().toLowerCase();
    if (normName) {
      if (nameSeen.has(normName)) {
        warnings.push(`Duplicate channel name ${label} (rows #${nameSeen.get(normName)} and #${num}).`);
      } else {
        nameSeen.set(normName, num);
      }
    }
    if (Number.isInteger(ch.rxHz) && ch.rxHz > 0) {
      const fkey = `${ch.mode}:${ch.rxHz}`;
      if (freqSeen.has(fkey)) {
        warnings.push(`Duplicate ${OPMODE_NAME[ch.mode] || 'channel'} frequency ${formatFreqMhz(ch.rxHz)} MHz (rows #${freqSeen.get(fkey)} and #${num}).`);
      } else {
        freqSeen.set(fkey, num);
      }
    }
  });

  if (longNameCount > 3) warnings.push(`…plus ${longNameCount - 3} more channel names over 12 chars.`);
  if (oobCount > 3) warnings.push(`…plus ${oobCount - 3} more out-of-band frequencies.`);
  return warnings.slice(0, 8);
}

function updateChannelCompileStatus() {
  const count = chState.model.channels.length;
  const contactsCount =
    chState.model.p25Tgs.length +
    chState.model.dmrContacts.length +
    chState.model.nxdnContacts.length +
    chState.model.tetraIds.length;
  els.chContactsSummary.textContent = `${contactsCount} ${contactsCount === 1 ? 'entry' : 'entries'}`;

  scheduleChannelModelSave();

  try {
    const normalized = buildNormalizedChannelModel();
    const bytes = compileChannelList(normalized);
    chState.compiledBytes = bytes;
    chState.compileError = null;

    els.chSizeBadge.classList.remove('invalid');
    els.chSizeBadge.textContent = `${count} ${count === 1 ? 'channel' : 'channels'} \u00b7 ${formatBytes(bytes.length)} / ${Math.round(MAX_IMAGE_SIZE / 1024)} KB`;
    els.chValidationError.classList.add('hidden');
    els.chValidationError.textContent = '';
  } catch (err) {
    chState.compiledBytes = null;
    chState.compileError = err.message || String(err);

    els.chSizeBadge.classList.add('invalid');
    els.chSizeBadge.textContent = `${count} ${count === 1 ? 'channel' : 'channels'} \u00b7 Error`;
    els.chValidationError.textContent = chState.compileError;
    els.chValidationError.classList.remove('hidden');
  }

  // WEB-13: Soft non-blocking amber warnings
  if (els.chSoftWarnings) {
    const warns = computeChannelWarnings(chState.model);
    if (warns.length === 0) {
      els.chSoftWarnings.classList.add('hidden');
      els.chSoftWarnings.innerHTML = '';
    } else {
      els.chSoftWarnings.innerHTML = `<strong>Heads up (non-blocking):</strong><ul>${warns.map((w) => `<li>${escapeHtml(w)}</li>`).join('')}</ul>`;
      els.chSoftWarnings.classList.remove('hidden');
    }
  }

  updateActionButtons();
}

function renderChannelTxCell(ch) {
  const modeKey = getChannelModeKey(ch);
  if (modeKey === 'FM') {
    const txVal = ch.rxOnly ? '' : formatFreqMhz(ch.txHz);
    return `<input type="text" class="ch-input mono" data-field="txMhz" value="${escapeHtml(txVal)}" placeholder="${ch.rxOnly ? 'RX Only' : 'Same as RX'}" ${ch.rxOnly ? 'disabled' : ''}>`;
  }
  if (modeKey === 'P25_SITE') {
    const n = Array.isArray(ch.siteCcs) ? ch.siteCcs.length : 0;
    return `<span class="tx-badge">Trunked (${n} CC${n === 1 ? '' : 's'})</span>`;
  }
  if (modeKey === 'DMR' || modeKey === 'P25' || modeKey === 'YSF' || modeKey === 'NXDN' || modeKey === 'DSTAR') {
    const txVal = ch.rxOnly ? '' : (ch.txHz && ch.txHz !== ch.rxHz ? formatFreqMhz(ch.txHz) : '');
    const badge = ch.rxOnly
      ? '<span class="tx-badge" data-tx-badge>RX Only</span>'
      : '<span class="tx-badge tx-on" data-tx-badge>TX</span>';
    return `<div class="details-inline">${badge}<input type="text" class="ch-input mono num-md" data-field="digitalTxMhz" value="${escapeHtml(txVal)}" placeholder="${ch.rxOnly ? 'RX Only' : 'Simplex'}" ${ch.rxOnly ? 'disabled' : ''} title="Fréquence TX Relais/Split en MHz (vide = Simplex)"></div>`;
  }
  return '<span class="tx-badge">RX Only</span>';
}

function renderChannelDetailsCell(ch) {
  const modeKey = getChannelModeKey(ch);

  const skipHtml = `<label class="inline-check" title="Exclure ce canal du scan"><input type="checkbox" data-field="scanSkip"${ch.scanSkip ? ' checked' : ''}><span>Skip</span></label>`;

  if (modeKey === 'FM') {
    return `
      <div class="details-inline">
        <label class="details-field">
          <span>BW</span>
          <select class="ch-select" data-field="bw">
            <option value="6250"${ch.bw === 6250 ? ' selected' : ''}>6.25k (NFM+)</option>
            <option value="12500"${ch.bw === 12500 ? ' selected' : ''}>12.5k (NFM)</option>
            <option value="25000"${ch.bw !== 12500 && ch.bw !== 6250 ? ' selected' : ''}>25k (FM)</option>
          </select>
        </label>
        <label class="details-field">
          <span>RX</span>
          <select class="ch-select tone-select" data-field="rxTone">${TONE_OPTIONS_HTML}</select>
        </label>
        <label class="details-field">
          <span>TX</span>
          <select class="ch-select tone-select" data-field="txTone">${TONE_OPTIONS_HTML}</select>
        </label>
        <label class="inline-check">
          <input type="checkbox" data-field="fmRxOnly"${ch.rxOnly ? ' checked' : ''}>
          <span>RX</span>
        </label>
        ${skipHtml}
      </div>
    `;
  }

  if (modeKey === 'P25') {
    const nacStr = ch._nacInvalid ?? (ch.nac !== null && ch.nac !== undefined ? ch.nac.toString(16).toUpperCase().padStart(3, '0') : '');
    return `
      <div class="details-inline">
        <label class="details-field">
          <select class="ch-select" data-field="digitalTx">
            <option value="tx"${!ch.rxOnly ? ' selected' : ''}>TX</option>
            <option value="rx"${ch.rxOnly ? ' selected' : ''}>RX-Only</option>
          </select>
        </label>
        <label class="details-field">
          <span>NAC 0x</span>
          <input type="text" class="ch-input mono nac-input" data-field="nac" maxlength="5" value="${escapeHtml(nacStr)}" placeholder="Any">
        </label>
      </div>
    `;
  }

  if (modeKey === 'P25_SITE') {
    const ccsStr = (ch.siteCcs || []).map(formatFreqMhz).join(', ');
    return `
      <div class="details-inline">
        <label class="details-field" style="flex:1">
          <span>CCs</span>
          <input type="text" class="ch-input mono ccs-input" data-field="siteCcs" value="${escapeHtml(ccsStr)}" placeholder="439.1250, 439.1375">
        </label>
      </div>
    `;
  }

  if (modeKey === 'YSF') {
    const dgStr = Number.isInteger(ch.dgId) ? String(ch.dgId) : '0';
    const txDgStr = Number.isInteger(ch.txDgId) && ch.txDgId >= 1 && ch.txDgId <= 100 ? String(ch.txDgId - 1) : '';
    return `
      <div class="details-inline">
        <label class="details-field">
          <select class="ch-select" data-field="digitalTx">
            <option value="tx"${!ch.rxOnly ? ' selected' : ''}>TX</option>
            <option value="rx"${ch.rxOnly ? ' selected' : ''}>RX-Only</option>
          </select>
        </label>
        <label class="details-field" title="RX DG-ID filter (0 = Any)">
          <span>RX DG</span>
          <input type="number" class="ch-input mono num-sm" data-field="dgId" min="0" max="99" value="${escapeHtml(dgStr)}">
        </label>
        <label class="details-field" title="Per-channel TX DG-ID (0-99, blank = Settings)">
          <span>TX DG</span>
          <input type="number" class="ch-input mono num-sm" data-field="txDgId" min="0" max="99" value="${escapeHtml(txDgStr)}" placeholder="Auto">
        </label>
      </div>
    `;
  }

  if (modeKey === 'DMR') {
    const ccStr = ch.dmrCc !== null && ch.dmrCc !== undefined ? String(ch.dmrCc) : '';
    const tgStr = ch.dmrTg > 0 ? String(ch.dmrTg) : '';
    return `
      <div class="details-inline">
        <label class="details-field">
          <select class="ch-select" data-field="digitalTx">
            <option value="tx"${!ch.rxOnly ? ' selected' : ''}>TX</option>
            <option value="rx"${ch.rxOnly ? ' selected' : ''}>RX-Only</option>
          </select>
        </label>
        <label class="details-field" title="Per-channel TX Talkgroup (blank/0 = Settings)">
          <span>TG</span>
          <input type="number" class="ch-input mono num-md" data-field="dmrTg" min="0" max="16777215" value="${escapeHtml(tgStr)}" placeholder="Auto">
        </label>
        <label class="details-field" title="Color Code 0-15 (blank = Settings)">
          <span>CC</span>
          <input type="number" class="ch-input mono num-sm" data-field="dmrCc" min="0" max="15" value="${escapeHtml(ccStr)}" placeholder="Auto">
        </label>
        <label class="details-field" title="Timeslot (Auto/TS1/TS2)">
          <span>TS</span>
          <select class="ch-select" data-field="dmrTs">
            <option value="0"${!ch.dmrTs ? ' selected' : ''}>Auto</option>
            <option value="1"${ch.dmrTs === 1 ? ' selected' : ''}>TS1</option>
            <option value="2"${ch.dmrTs === 2 ? ' selected' : ''}>TS2</option>
          </select>
        </label>
        <label class="inline-check" title="Private call instead of group TG">
          <input type="checkbox" data-field="dmrPrivate"${ch.dmrPrivate ? ' checked' : ''}>
          <span>Priv</span>
        </label>
        <label class="details-field" title="Clé Motorola Basic Privacy (1-255, 0/vide = Réglage radio)">
          <span>BP</span>
          <input type="number" class="ch-input mono num-sm" data-field="dmrBpKey" min="0" max="255" value="${ch.dmrBpKey > 0 ? String(ch.dmrBpKey) : ''}" placeholder="Off">
        </label>
        <label class="details-field" title="Clé Enhanced Privacy RC4 (10 hex)">
          <span>EP</span>
          <input type="text" class="ch-input mono key-input" data-field="dmrKey" maxlength="10" value="${escapeHtml(ch.dmrKey || '')}" placeholder="Opt hex">
        </label>
        ${skipHtml}
      </div>
    `;
  }

  if (modeKey === 'NXDN') {
    const ranStr = ch.nxdnRan !== null && ch.nxdnRan !== undefined ? String(ch.nxdnRan) : '';
    const tgStr = ch.nxdnTg > 0 ? String(ch.nxdnTg) : '';
    const lcnStr = ch.nxdnLcn > 0 ? String(ch.nxdnLcn) : '';
    return `
      <div class="details-inline">
        <label class="details-field">
          <select class="ch-select" data-field="digitalTx">
            <option value="tx"${!ch.rxOnly ? ' selected' : ''}>TX</option>
            <option value="rx"${ch.rxOnly ? ' selected' : ''}>RX-Only</option>
          </select>
        </label>
        <label class="details-field" title="Per-channel RAN 0-63 (blank = Settings)">
          <span>RAN</span>
          <input type="number" class="ch-input mono num-sm" data-field="nxdnRan" min="0" max="63" value="${escapeHtml(ranStr)}" placeholder="Auto">
        </label>
        <label class="details-field" title="Per-channel TX TG 1-65535 (blank/0 = Settings)">
          <span>TG</span>
          <input type="number" class="ch-input mono num-md" data-field="nxdnTg" min="0" max="65535" value="${escapeHtml(tgStr)}" placeholder="Auto">
        </label>
        <label class="details-field" title="Optional trunked LCN (1-65535)">
          <span>LCN</span>
          <input type="number" class="ch-input mono num-sm" data-field="nxdnLcn" min="0" max="65535" value="${escapeHtml(lcnStr)}" placeholder="0">
        </label>
      </div>
    `;
  }

  if (modeKey === 'DSTAR') {
    return `
      <div class="details-inline">
        <label class="details-field">
          <select class="ch-select" data-field="digitalTx">
            <option value="tx"${!ch.rxOnly ? ' selected' : ''}>TX</option>
            <option value="rx"${ch.rxOnly ? ' selected' : ''}>RX-Only</option>
          </select>
        </label>
      </div>
    `;
  }

  if (modeKey === 'AM') {
    return `<div class="details-inline"><span class="mono-muted">AM Aviation (RX)</span>${skipHtml}</div>`;
  }

  if (modeKey === 'AUTO') {
    return `<div class="details-inline"><span class="mono-muted">Détection auto + verrou</span>${skipHtml}</div>`;
  }

  if (modeKey === 'TETRAPOL') {
    return `<div class="details-inline"><span class="mono-muted">TETRAPOL GMSK 8k + RP-CELP (RX)</span>${skipHtml}</div>`;
  }

  return `<div class="details-inline"><span class="mono-muted">25 kHz</span>${skipHtml}</div>`;
}

function renderChannelsTable() {
  const channels = chState.model.channels;
  els.chEmptyState.classList.toggle('hidden', channels.length > 0);
  els.chTable.classList.toggle('hidden', channels.length === 0);

  els.chTableBody.innerHTML = '';

  const modeOptsHtml = (selectedKey) =>
    CHANNEL_MODES.map((m) => `<option value="${m.value}"${m.value === selectedKey ? ' selected' : ''}>${m.label}</option>`).join('');

  const zoneSet = new Set(chState.customZones);
  const zoneCounts = new Map();
  channels.forEach((c) => {
    const z = String(c.zone ?? '').trim();
    if (z) {
      zoneSet.add(z);
      zoneCounts.set(z, (zoneCounts.get(z) || 0) + 1);
    }
  });
  const sortedZones = Array.from(zoneSet);
  const dl = document.getElementById('zone-suggestions');
  if (dl) {
    dl.innerHTML = sortedZones.map((z) => `<option value="${escapeHtml(z)}">`).join('');
  }
  const pillsEl = document.getElementById('zone-pills-list');
  if (pillsEl) {
    if (sortedZones.length === 0) {
      pillsEl.innerHTML = '<span>Aucune zone créée — saisis un nom ci-dessus puis clique sur <strong>Créer la zone</strong>.</span>';
    } else {
      pillsEl.innerHTML = sortedZones.map((z) => {
        const cnt = zoneCounts.get(z) || 0;
        return `<span style="padding:2px 8px; border-radius:999px; background:rgba(99,140,255,0.16); border:1px solid rgba(99,140,255,0.35); color:#dbe7ff;">${escapeHtml(z)} <strong>(${cnt})</strong></span>`;
      }).join('');
    }
  }
  const zFilterEl = document.getElementById('zone-filter-select');
  const activeFilter = zFilterEl ? zFilterEl.value : '__ALL__';
  if (zFilterEl) {
    const prev = zFilterEl.value;
    zFilterEl.innerHTML = '<option value="__ALL__">Toutes les zones</option><option value="__NONE__">Sans zone</option>'
      + sortedZones.map((z) => `<option value="${escapeHtml(z)}">${escapeHtml(z)}</option>`).join('');
    if (prev && Array.from(zFilterEl.options).some((o) => o.value === prev))
      zFilterEl.value = prev;
  }

  const zoneOptsHtml = (selectedZone) =>
    '<option value="">--</option>'
    + sortedZones.map((z) => `<option value="${escapeHtml(z)}"${z === selectedZone ? ' selected' : ''}>${escapeHtml(z)}</option>`).join('');

  const bulkZoneSel = document.getElementById('ch-bulk-zone-select');
  if (bulkZoneSel) {
    const prevBulk = bulkZoneSel.value;
    bulkZoneSel.innerHTML = '<option value="__PICK__">Affecter à une zone&hellip;</option><option value="">Sans zone</option>'
      + sortedZones.map((z) => `<option value="${escapeHtml(z)}">${escapeHtml(z)}</option>`).join('');
    if (prevBulk && Array.from(bulkZoneSel.options).some((o) => o.value === prevBulk))
      bulkZoneSel.value = prevBulk;
  }

  let visibleCount = 0;
  let visibleSelected = 0;

  channels.forEach((ch, idx) => {
    const chZone = String(ch.zone ?? '').trim();
    if (activeFilter === '__NONE__' && chZone !== '') return;
    if (activeFilter !== '__ALL__' && activeFilter !== '__NONE__' && chZone !== activeFilter) return;
    visibleCount++;
    const isSel = chState.selectedChannels.has(ch);
    if (isSel) visibleSelected++;
    const modeKey = getChannelModeKey(ch);
    const tr = document.createElement('tr');
    tr.dataset.chIndex = String(idx);
    if (isSel) tr.classList.add('ch-row-selected');
    tr.innerHTML = `
      <td class="col-sel">
        <input type="checkbox" data-field="rowSelect"${isSel ? ' checked' : ''} aria-label="Sélectionner canal ${idx + 1}">
      </td>
      <td class="col-idx">${idx + 1}</td>
      <td class="col-name">
        <input type="text" class="ch-input" data-field="name" maxlength="16" value="${escapeHtml(ch.name)}" placeholder="Channel name">
      </td>
      <td class="col-mode">
        <select class="ch-select" data-field="mode">${modeOptsHtml(modeKey)}</select>
      </td>
      <td class="col-freq">
        <input type="text" class="ch-input mono" data-field="rxMhz" value="${escapeHtml(formatFreqMhz(ch.rxHz))}" placeholder="146.5200">
      </td>
      <td class="col-tx">${renderChannelTxCell(ch)}</td>
      <td class="col-details">${renderChannelDetailsCell(ch)}</td>
      <td class="col-zone">
        <select class="ch-select" data-field="zone" aria-label="Zone du canal ${idx + 1}">${zoneOptsHtml(chZone)}</select>
      </td>
      <td class="col-actions">
        <div class="row-actions">
          <button type="button" class="btn-row-act" data-action="move-up" title="Move up" aria-label="Move channel ${idx + 1} up"${idx === 0 ? ' disabled' : ''}>&uarr;</button>
          <button type="button" class="btn-row-act" data-action="move-down" title="Move down" aria-label="Move channel ${idx + 1} down"${idx === channels.length - 1 ? ' disabled' : ''}>&darr;</button>
          <button type="button" class="btn-row-act" data-action="dup-ch" title="Duplicate channel" aria-label="Duplicate channel ${idx + 1}">&#x2398;</button>
          <button type="button" class="btn-row-del" data-action="delete-ch" title="Delete channel" aria-label="Delete channel ${idx + 1}">&times;</button>
        </div>
      </td>
    `;

    // Apply selected tone values for FM channels after DOM insertion
    if (modeKey === 'FM') {
      const rxToneSel = tr.querySelector('[data-field="rxTone"]');
      const txToneSel = tr.querySelector('[data-field="txTone"]');
      if (rxToneSel) rxToneSel.value = ch.rxTone || '';
      if (txToneSel) txToneSel.value = ch.txTone || '';
    }

    els.chTableBody.appendChild(tr);
  });

  updateChannelSelectionBar(visibleCount, visibleSelected);
  updateChannelCompileStatus();
}

function updateChannelSelectionBar(visibleCount, visibleSelected) {
  const channels = chState.model ? chState.model.channels : [];
  let totalSelected = 0;
  channels.forEach((c) => {
    if (chState.selectedChannels.has(c)) totalSelected++;
  });
  const bar = document.getElementById('ch-selection-bar');
  const cntEl = document.getElementById('ch-selection-count');
  const delBtn = document.getElementById('btn-ch-delete-selected');
  if (bar) bar.classList.toggle('hidden', totalSelected === 0);
  if (cntEl) cntEl.textContent = `${totalSelected} canal${totalSelected > 1 ? 'aux' : ''} coché${totalSelected > 1 ? 's' : ''}`;
  if (delBtn) delBtn.textContent = `Supprimer sélection (${totalSelected})`;
  const selAll = document.getElementById('ch-select-all');
  if (selAll) {
    selAll.checked = visibleCount > 0 && visibleSelected === visibleCount;
    selAll.indeterminate = visibleSelected > 0 && visibleSelected < visibleCount;
  }
}

function handleChannelTableEvent(e) {
  const tr = e.target.closest('tr[data-ch-index]');
  if (!tr) return;
  const idx = Number(tr.dataset.chIndex);
  const ch = chState.model.channels[idx];
  if (!ch) return;

  const field = e.target.dataset.field;
  if (!field) return;

  if (field === 'rowSelect') {
    if (e.target.checked) {
      chState.selectedChannels.add(ch);
      tr.classList.add('ch-row-selected');
    } else {
      chState.selectedChannels.delete(ch);
      tr.classList.remove('ch-row-selected');
    }
    const rows = els.chTableBody.querySelectorAll('tr[data-ch-index]');
    let visSel = 0;
    rows.forEach((r) => {
      const c = chState.model.channels[Number(r.dataset.chIndex)];
      if (c && chState.selectedChannels.has(c)) visSel++;
    });
    updateChannelSelectionBar(rows.length, visSel);
    return;
  }

  if (field === 'zone') {
    ch.zone = e.target.value;
    if (ch.zone) chState.customZones.add(ch.zone);
    renderChannelsTable();
    return;
  }

  if (field === 'name') {
    ch.name = e.target.value;
    updateChannelCompileStatus();
    return;
  }

  if (field === 'mode') {
    applyModeToChannel(ch, e.target.value);
    renderChannelsTable();
    return;
  }

  if (field === 'rxMhz') {
    const prevRx = ch.rxHz;
    const hz = parseFreqMhz(e.target.value);
    ch.rxHz = hz;

    if (Number.isInteger(hz)) {
      if (ch.mode === OPMODE.FM) {
        if (!ch.rxOnly && ch.txHz === prevRx) {
          ch.txHz = hz;
          const txInput = tr.querySelector('[data-field="txMhz"]');
          if (txInput) txInput.value = formatFreqMhz(hz);
        }
      } else if (ch.mode === OPMODE.P25 && ch.p25Site) {
        if (!Array.isArray(ch.siteCcs) || ch.siteCcs.length === 0) ch.siteCcs = [hz];
        else ch.siteCcs[0] = hz;
        delete ch._ccsInvalid;
        const ccsInput = tr.querySelector('[data-field="siteCcs"]');
        if (ccsInput) ccsInput.value = ch.siteCcs.map(formatFreqMhz).join(', ');
      } else {
        ch.txHz = hz;
      }
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'txMhz') {
    const raw = e.target.value.trim();
    if (raw === '' || raw === '0') {
      ch.txHz = ch.rxHz;
      ch.rxOnly = true;
      const rxOnlyChk = tr.querySelector('[data-field="fmRxOnly"]');
      if (rxOnlyChk) rxOnlyChk.checked = true;
    } else {
      ch.txHz = parseFreqMhz(raw);
      ch.rxOnly = false;
      const rxOnlyChk = tr.querySelector('[data-field="fmRxOnly"]');
      if (rxOnlyChk) rxOnlyChk.checked = false;
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'fmRxOnly') {
    ch.rxOnly = Boolean(e.target.checked);
    const txInput = tr.querySelector('[data-field="txMhz"]');
    if (txInput) {
      txInput.disabled = ch.rxOnly;
      txInput.placeholder = ch.rxOnly ? 'RX Only' : 'Same as RX';
      if (ch.rxOnly) {
        txInput.value = '';
      } else {
        if (!Number.isInteger(ch.txHz) || ch.txHz <= 0) ch.txHz = ch.rxHz;
        txInput.value = formatFreqMhz(ch.txHz);
      }
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'bw') {
    ch.bw = Number(e.target.value);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'rxTone') {
    ch.rxTone = e.target.value;
    updateChannelCompileStatus();
    return;
  }

  if (field === 'txTone') {
    ch.txTone = e.target.value;
    updateChannelCompileStatus();
    return;
  }

  if (field === 'nac') {
    const raw = e.target.value.trim().replace(/^0x/i, '');
    if (!raw) {
      ch.nac = null;
      delete ch._nacInvalid;
    } else if (/^[0-9a-fA-F]{1,3}$/.test(raw)) {
      ch.nac = parseInt(raw, 16);
      delete ch._nacInvalid;
    } else {
      ch._nacInvalid = e.target.value.trim();
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'siteCcs') {
    const tokens = e.target.value
      .split(/[,\s]+/)
      .map((s) => s.trim())
      .filter(Boolean);
    if (tokens.length === 0) {
      ch.siteCcs = [];
      ch._ccsInvalid = 'enter 1 to 16 control channel frequencies (MHz)';
    } else if (tokens.length > 16) {
      ch._ccsInvalid = 'at most 16 control channel frequencies per P25 site';
    } else {
      const parsed = [];
      let bad = null;
      for (const tok of tokens) {
        const hz = parseFreqMhz(tok);
        if (!Number.isInteger(hz)) {
          bad = tok;
          break;
        }
        parsed.push(hz);
      }
      if (bad !== null) {
        ch._ccsInvalid = `invalid control channel frequency "${bad}"`;
      } else {
        delete ch._ccsInvalid;
        ch.siteCcs = parsed;
        ch.rxHz = parsed[0];
        ch.txHz = parsed[0];
        const rxInput = tr.querySelector('[data-field="rxMhz"]');
        if (rxInput) rxInput.value = formatFreqMhz(parsed[0]);
        const badge = tr.querySelector('.col-tx .tx-badge');
        if (badge) badge.textContent = `Trunked (${parsed.length} CC${parsed.length === 1 ? '' : 's'})`;
      }
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'dgId') {
    const raw = e.target.value.trim();
    if (raw === '') {
      ch.dgId = 0;
      delete ch._dgIdInvalid;
    } else {
      const n = Number(raw);
      if (Number.isInteger(n) && n >= 0 && n <= 99) {
        ch.dgId = n;
        delete ch._dgIdInvalid;
      } else {
        ch._dgIdInvalid = true;
      }
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'digitalTxMhz') {
    const raw = e.target.value.trim();
    if (raw === '' || raw === '0') {
      ch.txHz = ch.rxHz;
    } else {
      ch.txHz = parseFreqMhz(raw);
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'txDgId') {
    const raw = e.target.value.trim();
    if (raw === '') {
      ch.txDgId = 0;
    } else {
      const n = Number(raw);
      ch.txDgId = Number.isInteger(n) && n >= 0 && n <= 99 ? n + 1 : 999;
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'dmrTg') {
    const raw = e.target.value.trim();
    ch.dmrTg = raw === '' ? 0 : Number(raw);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'dmrCc') {
    const raw = e.target.value.trim();
    ch.dmrCc = raw === '' ? null : Number(raw);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'dmrTs') {
    ch.dmrTs = Number(e.target.value) || 0;
    updateChannelCompileStatus();
    return;
  }

  if (field === 'dmrPrivate') {
    ch.dmrPrivate = Boolean(e.target.checked);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'nxdnRan') {
    const raw = e.target.value.trim();
    ch.nxdnRan = raw === '' ? null : Number(raw);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'nxdnTg') {
    const raw = e.target.value.trim();
    ch.nxdnTg = raw === '' ? 0 : Number(raw);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'nxdnLcn') {
    const raw = e.target.value.trim();
    ch.nxdnLcn = raw === '' ? 0 : Number(raw);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'digitalTx') {
    ch.rxOnly = e.target.value === 'rx';
    const badge = tr.querySelector('[data-tx-badge]');
    const modeKey = getChannelModeKey(ch);
    if (badge) {
      if (modeKey === 'DMR') {
        badge.textContent = ch.rxOnly ? 'RX Only' : 'TX Simplex';
      } else {
        badge.textContent = ch.rxOnly ? 'RX Only' : 'TX';
      }
      badge.classList.toggle('tx-on', !ch.rxOnly);
    }
    const splitInput = tr.querySelector('[data-field="digitalTxMhz"]');
    if (splitInput) {
      splitInput.disabled = ch.rxOnly;
      splitInput.placeholder = ch.rxOnly ? 'RX Only' : 'Simplex';
      if (ch.rxOnly) splitInput.value = '';
      else splitInput.value = ch.txHz && ch.txHz !== ch.rxHz ? formatFreqMhz(ch.txHz) : '';
    }
    updateChannelCompileStatus();
    return;
  }

  if (field === 'scanSkip') {
    ch.scanSkip = Boolean(e.target.checked);
    updateChannelCompileStatus();
    return;
  }

  if (field === 'dmrBpKey') {
    const raw = e.target.value.trim();
    const v = raw === '' ? 0 : Math.max(0, Math.min(255, parseInt(raw, 10) || 0));
    ch.dmrBpKey = v;
    updateChannelCompileStatus();
    return;
  }

  if (field === 'dmrKey') {
    ch.dmrKey = e.target.value.trim();
    updateChannelCompileStatus();
  }
}

function handleChannelTableClick(e) {
  const btn = e.target.closest('[data-action]');
  if (!btn) return;
  const tr = btn.closest('tr[data-ch-index]');
  if (!tr) return;
  const idx = Number(tr.dataset.chIndex);
  const channels = chState.model.channels;
  const action = btn.dataset.action;

  if (action === 'delete-ch') {
    saveUndoSnapshot();
    channels.splice(idx, 1);
    renderChannelsTable();
    showChResultWithUndo('success', '<div class="result-title">Channel deleted</div>');
  } else if (action === 'move-up' && idx > 0) {
    const tmp = channels[idx - 1];
    channels[idx - 1] = channels[idx];
    channels[idx] = tmp;
    renderChannelsTable();
  } else if (action === 'move-down' && idx < channels.length - 1) {
    const tmp = channels[idx + 1];
    channels[idx + 1] = channels[idx];
    channels[idx] = tmp;
    renderChannelsTable();
  } else if (action === 'dup-ch') {
    const copy = structuredClone(channels[idx]);
    if (copy.name && copy.name.length <= 14) copy.name = `${copy.name} 2`;
    channels.splice(idx + 1, 0, copy);
    renderChannelsTable();
  }
}

// --- Optional Contacts / Talkgroups Mini-Tables ---
function renderContactTables() {
  // 1. P25 Talkgroups
  els.p25TgBody.innerHTML = '';
  if (chState.model.p25Tgs.length === 0) {
    els.p25TgBody.innerHTML = '<tr><td colspan="6" class="mono-muted" style="text-align:center;padding:12px">No P25 talkgroups yet</td></tr>';
  } else {
    chState.model.p25Tgs.forEach((tg, i) => {
      const sysHex = tg.sysId ? tg.sysId.toString(16).toUpperCase().padStart(3, '0') : '';
      const tr = document.createElement('tr');
      tr.dataset.idx = String(i);
      tr.innerHTML = `
        <td><input type="number" class="ch-input mono" data-cfield="tgid" min="1" max="65535" value="${tg.tgid}"></td>
        <td><input type="text" class="ch-input" data-cfield="alias" maxlength="24" value="${escapeHtml(tg.alias)}" placeholder="Talkgroup name"></td>
        <td><input type="text" class="ch-input mono num-sm" data-cfield="sysId" maxlength="6" value="${escapeHtml(sysHex)}" placeholder="Any"></td>
        <td><input type="number" class="ch-input mono" data-cfield="priority" min="0" max="15" value="${tg.priority}" style="width:68px"></td>
        <td>
          <div class="flag-checks">
            <label class="inline-check"><input type="checkbox" data-cfield="allow"${tg.allow ? ' checked' : ''}>Allow</label>
            <label class="inline-check"><input type="checkbox" data-cfield="block"${tg.block ? ' checked' : ''}>Block</label>
            <label class="inline-check"><input type="checkbox" data-cfield="save"${tg.save ? ' checked' : ''}>Save</label>
          </div>
        </td>
        <td class="col-del"><button type="button" class="btn-row-del" data-cdel="p25tg" aria-label="Delete P25 talkgroup">&times;</button></td>
      `;
      els.p25TgBody.appendChild(tr);
    });
  }

  // 2. DMR + NXDN Contacts
  els.dmrNxdnBody.innerHTML = '';
  const combined = [
    ...chState.model.dmrContacts.map((c, idx) => ({ kind: 'dmr', idx, ...c })),
    ...chState.model.nxdnContacts.map((c, idx) => ({ kind: 'nxdn', idx, ...c })),
  ];
  if (combined.length === 0) {
    els.dmrNxdnBody.innerHTML = '<tr><td colspan="5" class="mono-muted" style="text-align:center;padding:12px">No DMR or NXDN contacts yet</td></tr>';
  } else {
    combined.forEach((row) => {
      const tr = document.createElement('tr');
      tr.dataset.kind = row.kind;
      tr.dataset.idx = String(row.idx);
      const flagsHtml = row.kind === 'dmr'
        ? `<div class="flag-checks">
            <label class="inline-check"><input type="checkbox" data-cfield="private"${row.private ? ' checked' : ''}>Priv</label>
            <label class="inline-check"><input type="checkbox" data-cfield="block"${row.block ? ' checked' : ''}>Block</label>
            <label class="details-field"><span>P</span><input type="number" class="ch-input mono num-sm" data-cfield="priority" min="0" max="15" value="${row.priority ?? 0}"></label>
          </div>`
        : '<span class="mono-muted">&mdash;</span>';
      tr.innerHTML = `
        <td><span class="tag ${row.kind === 'dmr' ? 'tag-accent' : 'tag-muted'}">${row.kind.toUpperCase()}</span></td>
        <td><input type="number" class="ch-input mono" data-cfield="id" min="1" max="${row.kind === 'dmr' ? 16777215 : 65535}" value="${row.id}"></td>
        <td><input type="text" class="ch-input" data-cfield="name" maxlength="24" value="${escapeHtml(row.name)}" placeholder="Contact name"></td>
        <td>${flagsHtml}</td>
        <td class="col-del"><button type="button" class="btn-row-del" data-cdel="dmrnxdn" aria-label="Delete contact">&times;</button></td>
      `;
      els.dmrNxdnBody.appendChild(tr);
    });
  }

  // 3. TETRA Talkgroups
  els.tetraIdBody.innerHTML = '';
  if (chState.model.tetraIds.length === 0) {
    els.tetraIdBody.innerHTML = '<tr><td colspan="5" class="mono-muted" style="text-align:center;padding:12px">No TETRA talkgroups yet</td></tr>';
  } else {
    chState.model.tetraIds.forEach((item, i) => {
      const isAlarm = Boolean((item.mask >>> 0) & TF_ALARM);
      const tr = document.createElement('tr');
      tr.dataset.idx = String(i);
      tr.innerHTML = `
        <td><input type="number" class="ch-input mono" data-cfield="ssi" min="0" max="16777215" value="${item.ssi}"></td>
        <td><input type="text" class="ch-input" data-cfield="name" maxlength="24" value="${escapeHtml(item.name)}" placeholder="Talkgroup name"></td>
        <td><input type="number" class="ch-input mono" data-cfield="priority" min="0" max="15" value="${item.priority}" style="width:68px"></td>
        <td><label class="inline-check"><input type="checkbox" data-cfield="alarm"${isAlarm ? ' checked' : ''}>Alarm</label></td>
        <td class="col-del"><button type="button" class="btn-row-del" data-cdel="tetraid" aria-label="Delete TETRA talkgroup">&times;</button></td>
      `;
      els.tetraIdBody.appendChild(tr);
    });
  }

  updateChannelSelectionBar(visibleCount, visibleSelected);
  updateChannelCompileStatus();
}

function updateChannelSelectionBar(visibleCount, visibleSelected) {
  const channels = chState.model ? chState.model.channels : [];
  let totalSelected = 0;
  channels.forEach((c) => {
    if (chState.selectedChannels.has(c)) totalSelected++;
  });
  const bar = document.getElementById('ch-selection-bar');
  const cntEl = document.getElementById('ch-selection-count');
  const delBtn = document.getElementById('btn-ch-delete-selected');
  if (bar) bar.classList.toggle('hidden', totalSelected === 0);
  if (cntEl) cntEl.textContent = `${totalSelected} canal${totalSelected > 1 ? 'aux' : ''} coché${totalSelected > 1 ? 's' : ''}`;
  if (delBtn) delBtn.textContent = `Supprimer sélection (${totalSelected})`;
  const selAll = document.getElementById('ch-select-all');
  if (selAll) {
    selAll.checked = visibleCount > 0 && visibleSelected === visibleCount;
    selAll.indeterminate = visibleSelected > 0 && visibleSelected < visibleCount;
  }
}

function renderAllChannelEditor() {
  renderChannelsTable();
  renderContactTables();
}

// --- RFC-4180 CSV Import & CHIRP CSV Export (WEB-12) ---
function parseCsvRfc4180(text) {
  const rows = [];
  let row = [];
  let field = '';
  let inQuotes = false;
  let i = 0;
  const src = String(text ?? '').replace(/^\uFEFF/, '');
  while (i < src.length) {
    const ch = src[i];
    if (inQuotes) {
      if (ch === '"') {
        if (src[i + 1] === '"') {
          field += '"';
          i += 2;
        } else {
          inQuotes = false;
          i++;
        }
      } else {
        field += ch;
        i++;
      }
    } else if (ch === '"') {
      inQuotes = true;
      i++;
    } else if (ch === ',') {
      row.push(field);
      field = '';
      i++;
    } else if (ch === '\r') {
      if (src[i + 1] === '\n') i++;
      row.push(field);
      rows.push(row);
      row = [];
      field = '';
      i++;
    } else if (ch === '\n') {
      row.push(field);
      rows.push(row);
      row = [];
      field = '';
      i++;
    } else {
      field += ch;
      i++;
    }
  }
  if (field.length > 0 || row.length > 0) {
    row.push(field);
    rows.push(row);
  }
  return rows.filter((r) => r.some((cell) => cell.trim() !== ''));
}

function csvCell(val) {
  const s = String(val ?? '');
  if (/[",\r\n]/.test(s)) return `"${s.replace(/"/g, '""')}"`;
  return s;
}

function sanitizeAscii(str, maxLen = 16) {
  return String(str ?? '')
    .replace(/[^\x20-\x7e]/g, '')
    .trim()
    .slice(0, maxLen);
}

function mapNearestCtcss(val) {
  const f = parseFloat(val);
  if (!Number.isFinite(f) || f <= 0) return '';
  const tenths = Math.round(f * 10);
  if (CTCSS_TONES.includes(tenths)) return `${Math.floor(tenths / 10)}.${tenths % 10}`;
  return '';
}

function mapDcsCode(codeStr, polChar) {
  const clean = String(codeStr ?? '').trim().padStart(3, '0');
  if (!DCS_CODES.includes(clean)) return '';
  return `D${clean}${String(polChar ?? 'N').toUpperCase() === 'R' ? 'I' : 'N'}`;
}

function importCsvText(text, filename) {
  const rows = parseCsvRfc4180(text);
  if (rows.length < 2) {
    throw new Error('CSV file has no data rows.');
  }
  const headers = rows[0].map((h) => h.trim().toLowerCase());
  const col = (...names) => {
    for (const n of names) {
      const idx = headers.indexOf(n);
      if (idx >= 0) return idx;
    }
    return -1;
  };

  // Detect CHIRP channel CSV vs RadioID/OpenGD77 DMR contacts CSV
  const freqIdx = col('frequency', 'rx frequency', 'rx_freq');
  const radioIdIdx = col('radio id', 'radio_id', 'dmr id', 'id');

  if (freqIdx >= 0) {
    const nameIdx = col('name', 'channel name', 'title');
    const duplexIdx = col('duplex');
    const offsetIdx = col('offset');
    const toneIdx = col('tone');
    const rToneIdx = col('rtonefreq', 'tx tone', 'ctcss');
    const cToneIdx = col('ctonefreq', 'rx tone');
    const dtcsIdx = col('dtcscode', 'dcs');
    const dtcsPolIdx = col('dtcspolarity');
    const modeIdx = col('mode');

    const imported = [];
    let skipped = 0;

    for (let r = 1; r < rows.length; r++) {
      const rec = rows[r];
      const rxHz = parseFreqMhz(rec[freqIdx]);
      if (!Number.isInteger(rxHz) || rxHz <= 0) {
        skipped++;
        continue;
      }
      const rawName = nameIdx >= 0 ? rec[nameIdx] : `CH ${r}`;
      const name = sanitizeAscii(rawName, 16) || `CH ${r}`;
      const rawMode = (modeIdx >= 0 ? rec[modeIdx] : 'FM').trim().toUpperCase();

      let mode = OPMODE.FM;
      let bw = 25000;
      if (rawMode === 'NFM' || rawMode === 'FMN') {
        mode = OPMODE.FM;
        bw = 12500;
      } else if (rawMode === 'FM' || rawMode === 'WFM' || rawMode === '' || rawMode === 'AUTO') {
        mode = OPMODE.FM;
        bw = 25000;
      } else if (rawMode === 'DMR') {
        mode = OPMODE.DMR;
        bw = 12500;
      } else if (rawMode === 'P25') {
        mode = OPMODE.P25;
        bw = 12500;
      } else if (rawMode === 'YSF' || rawMode === 'DN' || rawMode === 'C4FM') {
        mode = OPMODE.YSF;
        bw = 12500;
      } else if (rawMode === 'DSTAR' || rawMode === 'D-STAR' || rawMode === 'DV') {
        mode = OPMODE.DSTAR;
        bw = 12500;
      } else if (rawMode === 'NXDN') {
        mode = OPMODE.NXDN;
        bw = 12500;
      } else if (rawMode === 'M17') {
        mode = OPMODE.M17;
        bw = 25000;
      } else if (rawMode === 'TETRA') {
        mode = OPMODE.TETRA;
        bw = 25000;
      } else {
        skipped++;
        continue;
      }

      const dup = (duplexIdx >= 0 ? rec[duplexIdx] : '').trim().toLowerCase();
      const offMhz = offsetIdx >= 0 ? parseFloat(rec[offsetIdx]) : 0;
      let txHz = rxHz;
      let rxOnly = mode === OPMODE.TETRA || mode === OPMODE.M17;

      if (dup === 'off') {
        rxOnly = true;
      } else if (dup === '+' && Number.isFinite(offMhz)) {
        txHz = rxHz + Math.round(offMhz * 1e6);
      } else if (dup === '-' && Number.isFinite(offMhz)) {
        txHz = rxHz - Math.round(offMhz * 1e6);
      } else if (dup === 'split' && Number.isFinite(offMhz) && offMhz > 0) {
        txHz = Math.round(offMhz * 1e6);
      }
      if (txHz <= 0 || txHz >= 0x100000000) txHz = rxHz;

      let rxTone = '';
      let txTone = '';
      if (mode === OPMODE.FM && toneIdx >= 0) {
        const tm = (rec[toneIdx] || '').trim().toLowerCase();
        const rT = rToneIdx >= 0 ? mapNearestCtcss(rec[rToneIdx]) : '';
        const cT = cToneIdx >= 0 ? mapNearestCtcss(rec[cToneIdx]) : '';
        const pol = (dtcsPolIdx >= 0 ? rec[dtcsPolIdx] : 'NN').trim().toUpperCase().padEnd(2, 'N');
        const dTx = dtcsIdx >= 0 ? mapDcsCode(rec[dtcsIdx], pol[0]) : '';
        const dRx = dtcsIdx >= 0 ? mapDcsCode(rec[dtcsIdx], pol[1]) : '';
        if (tm === 'tone') {
          txTone = rT;
        } else if (tm === 'tsql') {
          rxTone = cT || rT;
          txTone = cT || rT;
        } else if (tm === 'dtcs') {
          rxTone = dRx;
          txTone = dTx;
        } else if (tm === 'cross') {
          txTone = rT || dTx;
          rxTone = cT || dRx;
        }
      }

      imported.push({
        name,
        mode,
        rxHz,
        txHz,
        bw,
        rxOnly,
        rxTone,
        txTone,
        dmrKey: '',
        dmrKeyId: 1,
        dmrTg: 0,
        dmrCc: null,
        dmrTs: 0,
        dmrPrivate: false,
        nxdnRan: null,
        nxdnTg: 0,
        nxdnLcn: 0,
        nac: null,
        p25Site: false,
        siteIndex: null,
        siteCcs: [],
        dgId: 0,
        txDgId: 0,
      });
    }

    if (imported.length === 0) {
      throw new Error(`No valid channels found in ${filename} (${skipped} rows skipped).`);
    }

    // 64 KB compiled image guard
    const candidate = createEmptyModel();
    candidate.channels = imported;
    let truncated = 0;
    while (candidate.channels.length > 0) {
      try {
        compileChannelList(candidate);
        break;
      } catch (err) {
        if (/at most 65536/i.test(err.message)) {
          candidate.channels.pop();
          truncated++;
        } else {
          throw err;
        }
      }
    }

    saveUndoSnapshot();
    chState.model = cloneChannelModel(candidate);
    renderAllChannelEditor();
    const notes = [];
    if (skipped > 0) notes.push(`${skipped} unsupported/invalid rows skipped`);
    if (truncated > 0) notes.push(`${truncated} rows trimmed to fit 64 KB limit`);
    showChResultWithUndo(
      'success',
      `<div class="result-title">Imported CHIRP CSV (${escapeHtml(filename)})</div><div>Loaded <strong>${chState.model.channels.length}</strong> channels.${notes.length ? ` (${escapeHtml(notes.join('; '))})` : ''}</div>`
    );
    return;
  }

  if (radioIdIdx >= 0) {
    const callIdx = col('callsign', 'call');
    const nameIdx = col('first name', 'name', 'fname', 'nickname');
    const existingIds = new Set(chState.model.dmrContacts.map((c) => c.id));
    const added = [];
    let skipped = 0;
    let truncated = 0;

    for (let r = 1; r < rows.length; r++) {
      const rec = rows[r];
      const id = Number(String(rec[radioIdIdx] ?? '').trim());
      if (!Number.isInteger(id) || id < 1 || id >= 0x1000000 || existingIds.has(id)) {
        skipped++;
        continue;
      }
      const call = callIdx >= 0 ? sanitizeAscii(rec[callIdx], 12) : '';
      const fname = nameIdx >= 0 ? sanitizeAscii(rec[nameIdx], 14) : '';
      const label = sanitizeAscii(call && fname && !fname.toUpperCase().startsWith(call.toUpperCase()) ? `${call} ${fname}` : (call || fname), 20);
      if (!label) {
        skipped++;
        continue;
      }
      existingIds.add(id);
      added.push({ id, name: label, private: false, block: false, priority: 0 });
    }

    if (added.length === 0) {
      throw new Error(`No new DMR contacts found in ${filename} (${skipped} rows skipped/duplicate).`);
    }

    // 64 KB compiled image guard via binary search if full list exceeds limit
    const baseModel = cloneChannelModel(chState.model);
    let keep = added.length;
    const testWith = (n) => {
      const testM = cloneChannelModel(baseModel);
      testM.dmrContacts.push(...added.slice(0, n));
      compileChannelList(testM);
    };
    try {
      testWith(keep);
    } catch (err) {
      if (!/at most 65536/i.test(err.message)) throw err;
      let lo = 0;
      let hi = keep;
      while (lo < hi) {
        const mid = Math.ceil((lo + hi) / 2);
        try {
          testWith(mid);
          lo = mid;
        } catch (_) {
          hi = mid - 1;
        }
      }
      truncated = keep - lo;
      keep = lo;
    }

    saveUndoSnapshot();
    chState.model.dmrContacts.push(...added.slice(0, keep));
    els.chContactsDetails.open = true;
    renderAllChannelEditor();
    const notes = [];
    if (skipped > 0) notes.push(`${skipped} skipped/duplicate`);
    if (truncated > 0) notes.push(`${truncated} trimmed to fit 64 KB flash limit`);
    showChResultWithUndo(
      'success',
      `<div class="result-title">Imported DMR Contacts CSV (${escapeHtml(filename)})</div><div>Added <strong>${keep}</strong> DMR contacts.${notes.length ? ` (${escapeHtml(notes.join('; '))})` : ''}</div>`
    );
    return;
  }

  throw new Error('Unrecognized CSV format. Expected CHIRP channel CSV (Frequency column) or RadioID/OpenGD77 CSV (Radio ID column).');
}

function exportChirpCsv(model) {
  const header = 'Location,Name,Frequency,Duplex,Offset,Tone,rToneFreq,cToneFreq,DtcsCode,DtcsPolarity,Mode,TStep,Skip,Comment,URCALL,RPT1CALL,RPT2CALL,DVCODE';
  const lines = [header];
  (model.channels || []).forEach((ch, idx) => {
    const rxMhz = (ch.rxHz / 1e6).toFixed(6);
    let duplex = '';
    let offset = '0.000000';
    if (ch.rxOnly) {
      duplex = 'off';
    } else if (ch.txHz && ch.txHz !== ch.rxHz) {
      const diff = ch.txHz - ch.rxHz;
      if (Math.abs(diff) <= 50000000) {
        duplex = diff > 0 ? '+' : '-';
        offset = (Math.abs(diff) / 1e6).toFixed(6);
      } else {
        duplex = 'split';
        offset = (ch.txHz / 1e6).toFixed(6);
      }
    }

    let toneMode = '';
    let rTone = '88.5';
    let cTone = '88.5';
    let dtcsCode = '023';
    let dtcsPol = 'NN';
    if (ch.mode === OPMODE.FM) {
      const rxDcs = /^D(\d{3})([NI])$/.exec(ch.rxTone || '');
      const txDcs = /^D(\d{3})([NI])$/.exec(ch.txTone || '');
      if (rxDcs || txDcs) {
        toneMode = 'DTCS';
        dtcsCode = (txDcs || rxDcs)[1];
        dtcsPol = `${txDcs?.[2] === 'I' ? 'R' : 'N'}${rxDcs?.[2] === 'I' ? 'R' : 'N'}`;
      } else if (ch.rxTone && ch.txTone) {
        toneMode = ch.rxTone === ch.txTone ? 'TSQL' : 'Cross';
        rTone = ch.txTone;
        cTone = ch.rxTone;
      } else if (ch.txTone) {
        toneMode = 'Tone';
        rTone = ch.txTone;
      } else if (ch.rxTone) {
        toneMode = 'TSQL';
        cTone = ch.rxTone;
        rTone = ch.rxTone;
      }
    }

    let modeStr = 'FM';
    if (ch.mode === OPMODE.FM) modeStr = ch.bw === 6250 ? 'NFM+' : (ch.bw === 12500 ? 'NFM' : 'FM');
    else modeStr = OPMODE_NAME[ch.mode] || 'FM';

    const row = [
      idx + 1,
      ch.name || '',
      rxMhz,
      duplex,
      offset,
      toneMode,
      rTone,
      cTone,
      dtcsCode,
      dtcsPol,
      modeStr,
      '12.50',
      '',
      '',
      '',
      '',
      '',
      '',
    ];
    lines.push(row.map(csvCell).join(','));
  });
  return `${lines.join('\r\n')}\r\n`;
}

async function handleChannelImport(e) {
  const file = e.target.files?.[0];
  e.target.value = '';
  if (!file) return;

  hideResult(els.chResult);
  try {
    const bytes = new Uint8Array(await file.arrayBuffer());
    const lowerName = file.name.toLowerCase();

    // CSV import (CHIRP channels or RadioID/OpenGD77 contacts)
    if (lowerName.endsWith('.csv')) {
      const text = new TextDecoder().decode(bytes);
      const firstLine = (text.split(/\r?\n/, 1)[0] || '').toLowerCase();
      const isChirpChannels = firstLine.includes('frequency');
      if (isChirpChannels && modelIsNonEmpty(chState.model)) {
        if (!window.confirm(`Importing "${file.name}" will replace the current channel list in the editor. Continue?`)) {
          return;
        }
      }
      importCsvText(text, file.name);
      return;
    }

    if (modelIsNonEmpty(chState.model)) {
      if (!window.confirm(`Importing "${file.name}" will replace the current channel list in the editor. Continue?`)) {
        return;
      }
    }

    let binSlice = bytes;
    let sourceLabel = file.name;

    // WEB-02: Support importing full 4 MB backup files by slicing 0x2C0000..0x2D0000
    if (bytes.length === FLASH_LIMITS.FULL_SIZE) {
      binSlice = bytes.subarray(FLASH_ADDR.CHANNELS, FLASH_ADDR.CHANNELS + FLASH_LIMITS.CHANNELS_MAX);
      if (!hasChannelListMagic(binSlice)) {
        throw new Error('This 4 MB backup does not contain a channel list at 0x2C0000 (slot is empty/erased).');
      }
      sourceLabel = `${file.name} (0x2C0000 slice)`;
    }

    const isOchlBin =
      (binSlice.length >= 4 &&
        binSlice[0] === 0x4f &&
        binSlice[1] === 0x43 &&
        binSlice[2] === 0x48 &&
        binSlice[3] === 0x4c) ||
      lowerName.endsWith('.bin');

    const parsed = isOchlBin
      ? parseChannelListBin(binSlice)
      : parseChannelListHeader(new TextDecoder().decode(binSlice));

    saveUndoSnapshot();
    chState.model = cloneChannelModel(parsed);
    renderAllChannelEditor();
    showChResultWithUndo(
      'success',
      `<div class="result-title">Imported ${escapeHtml(sourceLabel)}</div><div>Loaded <strong>${chState.model.channels.length}</strong> channels into the editor.</div>`
    );
  } catch (err) {
    showResult(
      els.chResult,
      'error',
      `<div class="result-title">Import Failed</div><div>${escapeHtml(err.message || String(err))}</div>`
    );
  }
}

// WEB-02: Read channel list directly from radio flash (0x2C0000)
async function runChannelListRead() {
  if (!state.serialSupported || state.busy) return;
  if (monitor.connected) await disconnectMonitor();

  if (modelIsNonEmpty(chState.model)) {
    if (!window.confirm('Reading from your radio will replace the current channel list in the editor. Continue?')) {
      return;
    }
  }

  hideResult(els.chResult);
  let port;
  try {
    port = await requestRadioPort();
  } catch (err) {
    if (err && err.name === 'NotFoundError') return;
    showResult(els.chResult, 'error', `<div class="result-title">Could not select port</div>${escapeHtml(formatSerialError(err))}`);
    return;
  }

  setBusy(true);
  const progress = createProgressController('ch');
  progress.show('Preparing RAM burner...');
  appendLog('--- Reading Channel List (0x2C0000, 64 KB) from radio ---');

  const burner = new CskBurner({ onLog: appendLog });
  try {
    const burnerBytes = await fetchFirmwareBinary(
      state.manifest.burner.file,
      state.manifest.burner.md5,
      'RAM burner'
    );

    progress.update({ status: 'Connecting to radio in Burn Mode...', current: 0, total: 100, showEta: false });
    await burner.connect(port);

    progress.update({ status: 'Loading RAM burner...', current: 0, total: burnerBytes.length, showEta: false });
    await burner.loadBurner(burnerBytes, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Loading RAM burner...', current: sent, total, showEta: false });
      },
    });

    progress.startTimer();
    const { data, md5 } = await burner.readAndVerify(FLASH_ADDR.CHANNELS, FLASH_LIMITS.CHANNELS_MAX, {
      onProgress: (read, total) => {
        progress.update({ status: 'Reading Channel List (0x2C0000)...', current: read, total, showEta: true });
      },
      onVerifyStart: () => {
        progress.update({
          status: 'Verifying Channel List MD5...',
          current: FLASH_LIMITS.CHANNELS_MAX,
          total: FLASH_LIMITS.CHANNELS_MAX,
          showEta: false,
        });
      },
    });

    const isErased = data.every((b) => b === 0xff);
    if (isErased || !hasChannelListMagic(data)) {
      progress.fail('Channel list slot is empty');
      showResult(
        els.chResult,
        'error',
        `<div class="result-title">No Channel List Found on Radio</div><div>Flash slot <code>0x2C0000</code> is empty (no <code>OCHL</code> channel list flashed yet). Build your channels in this editor and click <strong>Flash Channel List to Radio</strong>.</div>`
      );
      return;
    }

    const parsed = parseChannelListBin(data);
    saveUndoSnapshot();
    chState.model = cloneChannelModel(parsed);
    renderAllChannelEditor();
    progress.complete('Channel list loaded from radio!');
    appendLog(`Loaded ${chState.model.channels.length} channels from 0x2C0000 (MD5: ${md5}).`);
    showChResultWithUndo(
      'success',
      `
        <div class="result-title">Loaded Channel List from Radio!</div>
        <div>Imported <strong>${chState.model.channels.length} channels</strong> from <code>0x2C0000</code>. Remember to re-enter Burn Mode before flashing your edits back.</div>
      `
    );
  } catch (err) {
    const msg = formatSerialError(err);
    appendLog(`ERROR: ${msg}`);
    progress.fail('Read from radio failed');
    showResult(
      els.chResult,
      'error',
      `<div class="result-title">Read from Radio Failed</div><div>${escapeHtml(msg)}</div>`
    );
  } finally {
    await burner.disconnect();
    setBusy(false);
  }
}

async function runChannelListFlash() {
  if (!state.serialSupported || state.busy || !chState.compiledBytes) return;
  if (monitor.connected) await disconnectMonitor();

  hideResult(els.chResult);
  const bytesToFlash = new Uint8Array(chState.compiledBytes);

  let port;
  try {
    port = await requestRadioPort();
  } catch (err) {
    if (err && err.name === 'NotFoundError') return;
    showResult(els.chResult, 'error', `<div class="result-title">Could not select port</div>${escapeHtml(formatSerialError(err))}`);
    return;
  }

  setBusy(true);
  const progress = createProgressController('ch');
  progress.show('Preparing RAM burner...');
  appendLog(`--- Flashing Channel List (${bytesToFlash.length} bytes) to 0x2C0000 ---`);

  const burner = new CskBurner({ onLog: appendLog });
  try {
    const burnerBytes = await fetchFirmwareBinary(
      state.manifest.burner.file,
      state.manifest.burner.md5,
      'RAM burner'
    );

    progress.update({ status: 'Connecting to radio in Burn Mode...', current: 0, total: 100, showEta: false });
    await burner.connect(port);

    progress.update({ status: 'Loading RAM burner...', current: 0, total: burnerBytes.length, showEta: false });
    await burner.loadBurner(burnerBytes, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Loading RAM burner...', current: sent, total, showEta: false });
      },
    });

    progress.startTimer();
    const { md5 } = await burner.writeAndVerify(FLASH_ADDR.CHANNELS, bytesToFlash, {
      onProgress: (sent, total) => {
        progress.update({ status: 'Writing Channel List (0x2C0000)...', current: sent, total, showEta: true });
      },
      onVerifyStart: () => {
        progress.update({
          status: 'Verifying Channel List MD5...',
          current: bytesToFlash.length,
          total: bytesToFlash.length,
          showEta: false,
        });
      },
    });

    progress.complete('Channel list flashed & verified!');
    appendLog(`Channel list flash complete (MD5: ${md5}).`);
    showResult(
      els.chResult,
      'success',
      `
        <div class="result-title">Channel List Flashed &amp; MD5 Verified!</div>
        <div>
          Wrote <strong>${chState.model.channels.length} channels</strong> (${formatBytes(bytesToFlash.length)}) to <code>0x2C0000</code>.
          Your firmware and settings were left untouched!
          <br>Turn the radio <strong>OFF</strong>, unplug the cable, and turn it back <strong>ON</strong>.
        </div>
        <div class="result-hashes">0x2C0000  channels.bin (${formatBytes(bytesToFlash.length)})  MD5: ${escapeHtml(md5)}</div>
      `
    );
  } catch (err) {
    const msg = formatSerialError(err);
    appendLog(`ERROR: ${msg}`);
    progress.fail('Channel list flash failed');
    showResult(
      els.chResult,
      'error',
      `<div class="result-title">Channel List Flash Failed</div><div>${escapeHtml(msg)}</div>`
    );
  } finally {
    await burner.disconnect();
    setBusy(false);
  }
}

// ===========================================================================
// TAB 3: SIMPLE LIVE MONITOR
// ===========================================================================

function decodeAx25Callsign(bytes, offset) {
  let call = '';
  for (let i = 0; i < 6; i++) {
    const ch = bytes[offset + i] >>> 1;
    if (ch >= 0x20 && ch <= 0x7e) call += String.fromCharCode(ch);
  }
  call = call.trim();
  const ssidByte = bytes[offset + 6];
  const ssid = (ssidByte >>> 1) & 0x0f;
  const repeated = Boolean(ssidByte & 0x80);
  const last = Boolean(ssidByte & 0x01);
  const full = ssid > 0 ? `${call}-${ssid}` : call;
  return { full, repeated, last };
}

function decodeAx25Frame(frame) {
  if (!frame || frame.length < 16) {
    return { formatted: `[raw ${frame ? frame.length : 0} B]`, src: '', dst: '', path: '', info: '' };
  }
  const dst = decodeAx25Callsign(frame, 0);
  const src = decodeAx25Callsign(frame, 7);
  const digis = [];
  let pos = 14;
  let last = src.last;

  while (!last && pos + 7 <= frame.length && digis.length < 8) {
    const d = decodeAx25Callsign(frame, pos);
    digis.push(d.repeated ? `${d.full}*` : d.full);
    last = d.last;
    pos += 7;
  }

  // Skip AX.25 control (0x03) and PID (0xF0) bytes if present
  if (pos + 2 <= frame.length) pos += 2;

  let info = '';
  for (let i = pos; i < frame.length; i++) {
    const b = frame[i];
    if (b >= 0x20 && b <= 0x7e) info += String.fromCharCode(b);
    else if (b === 0x0a || b === 0x0d) info += ' ';
  }
  info = info.trim();
  const pathStr = digis.length ? `,${digis.join(',')}` : '';
  return {
    src: src.full,
    dst: dst.full,
    path: digis.join(','),
    info,
    formatted: `${src.full}>${dst.full}${pathStr}:${info}`,
  };
}

function setMonitorError(msg) {
  if (!msg) {
    els.monitorError.classList.add('hidden');
    els.monitorError.textContent = '';
  } else {
    els.monitorError.textContent = msg;
    els.monitorError.classList.remove('hidden');
  }
}

function updateMonitorControlsEnabled() {
  const on = monitor.connected;
  els.btnMonitorRefresh.disabled = !on;
  if (els.btnMonitorPng) els.btnMonitorPng.disabled = !on || !monitor.hasFrame;
  if (els.btnMonitorRec) els.btnMonitorRec.disabled = !on && !monitor.recording;
  for (const btn of els.monitorModeSwitcher.querySelectorAll('.mode-btn')) {
    btn.disabled = !on;
    if (!on) btn.classList.remove('active');
  }
  for (const btn of els.monitorKeypad.querySelectorAll('.kp-btn')) {
    btn.disabled = !on;
    if (!on) btn.classList.remove('latched');
  }
  if (!on) {
    monitor.sideLatched = false;
  }

  if (on) {
    els.btnMonitorConnect.textContent = 'Disconnect';
    els.btnMonitorConnect.classList.remove('btn-primary');
    els.btnMonitorConnect.classList.add('btn-danger-outline');
  } else {
    els.btnMonitorConnect.textContent = 'Connect Radio (Live Monitor)';
    els.btnMonitorConnect.classList.add('btn-primary');
    els.btnMonitorConnect.classList.remove('btn-danger-outline');
  }

  updateActionButtons();
}

const FEED_TAG_MAP = Object.freeze({
  call: { cls: 'feed-tag-call', label: 'CALL' },
  aprs: { cls: 'feed-tag-aprs', label: 'APRS' },
  sds: { cls: 'feed-tag-sds', label: 'SDS' },
  raw: { cls: 'feed-tag-raw', label: 'LOG' },
});

function createFeedItemElement(item) {
  const t = FEED_TAG_MAP[item.kind] || FEED_TAG_MAP.raw;
  const div = document.createElement('div');
  div.className = item.kind === 'raw' ? 'feed-item feed-item-raw' : 'feed-item';

  let textHtml = escapeHtml(item.text);
  // WEB-17: Clickable aprs.fi callsign links in APRS feed entries
  if (item.kind === 'aprs' && item.aprsSrc) {
    const srcEsc = escapeHtml(item.aprsSrc);
    const url = `https://aprs.fi/info/a/${encodeURIComponent(item.aprsSrc)}`;
    if (textHtml.startsWith(srcEsc)) {
      textHtml = `<a class="aprs-link" href="${url}" target="_blank" rel="noopener noreferrer" title="View ${srcEsc} on aprs.fi">${srcEsc}</a>${textHtml.slice(srcEsc.length)}`;
    }
  }

  div.innerHTML = `<span class="feed-time" title="${escapeHtml(item.iso || item.time)}">${escapeHtml(item.time)}</span><span class="feed-tag ${t.cls}">${t.label}</span><span class="feed-text">${textHtml}</span>`;
  return div;
}

function isFeedNearBottom() {
  const el = els.monitorFeed;
  return el.scrollHeight - el.scrollTop - el.clientHeight < 36;
}

function pushFeedEntry(kind, text, extra = null) {
  const now = new Date();
  const entry = {
    time: nowTimeStamp(),
    iso: now.toISOString(),
    kind,
    text,
    ...(extra || {}),
  };
  monitor.feed.push(entry);
  if (monitor.feed.length > MAX_FEED_ENTRIES) {
    monitor.feed.shift();
  }
  const shouldShow = monitor.filter === 'all' || kind !== 'raw';
  if (!shouldShow) return;

  // WEB-16: Incremental DOM append + sticky auto-scroll
  const stick = isFeedNearBottom();
  const emptyEl = els.monitorFeed.querySelector('.feed-empty');
  if (emptyEl) emptyEl.remove();

  els.monitorFeed.appendChild(createFeedItemElement(entry));
  while (els.monitorFeed.children.length > MAX_FEED_ENTRIES) {
    els.monitorFeed.removeChild(els.monitorFeed.firstChild);
  }
  if (stick) {
    els.monitorFeed.scrollTop = els.monitorFeed.scrollHeight;
  }
}

function renderMonitorFeed() {
  els.monitorFeed.setAttribute('aria-live', monitor.filter === 'all' ? 'off' : 'polite');
  const items = monitor.filter === 'all'
    ? monitor.feed
    : monitor.feed.filter((item) => item.kind !== 'raw');

  els.monitorFeed.innerHTML = '';
  if (items.length === 0) {
    const emptyMsg = monitor.connected
      ? (monitor.filter === 'all' ? 'Waiting for radio logs...' : 'Listening for calls and APRS packets...')
      : 'Connect your radio to see live calls, decoded APRS packets, and radio logs.';
    els.monitorFeed.innerHTML = `<div class="feed-empty">${escapeHtml(emptyMsg)}</div>`;
    return;
  }

  const frag = document.createDocumentFragment();
  for (const item of items) {
    frag.appendChild(createFeedItemElement(item));
  }
  els.monitorFeed.appendChild(frag);
  els.monitorFeed.scrollTop = els.monitorFeed.scrollHeight;
}

function renderMonitorCallDetails() {
  const st = monitor.lastStatus;
  const info = monitor.lastInfo;
  if (!st) {
    els.monCallBox.innerHTML = '<div class="call-idle-msg">Waiting for radio telemetry&hellip;</div>';
    els.monMetaRow.textContent = '';
    return;
  }

  const m = st.m || '';
  const kvs = [];
  const badges = [];

  if (st.tx === '1') badges.push({ cls: 'call-badge-emg', text: 'Transmitting' });
  else if (st.call === '1' || st.rx === '1') badges.push({ cls: 'call-badge-rx', text: 'Active RX' });
  if (st.enc === '1') badges.push({ cls: 'call-badge-enc', text: st.alg ? `Encrypted (${st.alg})` : 'Encrypted' });
  if (st.emg === '1' || st.alarm === '1') badges.push({ cls: 'call-badge-emg', text: 'Emergency' });
  if (st.g === '1') badges.push({ cls: 'call-badge-info', text: 'Group Call' });
  else if (st.g === '0' && (st.src || st.dst)) badges.push({ cls: 'call-badge-info', text: 'Private Call' });

  const fmtParty = (id, name) => {
    if (name && id) return `${name} (${id})`;
    return name || id || '';
  };

  if (m === 'S') {
    // D-STAR
    if (st.src || st.dst) kvs.push({ label: 'D-STAR MY \u2192 UR', val: `${st.src || '?'} \u2192 ${st.dst || '?'}` });
    if (st.rpt1 || st.rpt2) kvs.push({ label: 'Repeaters', val: [st.rpt1, st.rpt2].filter(Boolean).join(' / ') });
    if (st.txt) kvs.push({ label: 'Slow Data Text', val: st.txt, wide: true });
  } else if (m === 'P') {
    // P25
    const dst = fmtParty(st.dst, st.dstn);
    const src = fmtParty(st.src, st.srcn);
    if (dst) kvs.push({ label: st.g === '0' ? 'Target RID' : 'Talkgroup', val: dst });
    if (src) kvs.push({ label: 'Caller', val: src });
    const net = [
      st.nac ? `NAC 0x${st.nac}` : '',
      st.sys ? `SYS 0x${st.sys}` : '',
      st.site ? `Site ${st.site}` : '',
      st.cch === '1' ? 'Control Ch' : '',
    ].filter(Boolean).join(' \u00b7 ');
    if (net) kvs.push({ label: 'P25 Network', val: net, wide: true });
  } else if (m === 'D') {
    // DMR
    const dst = fmtParty(st.dst, st.dstn);
    const src = fmtParty(st.src, st.srcn);
    if (dst) kvs.push({ label: 'Talkgroup / Dst', val: dst });
    if (src) kvs.push({ label: 'Caller', val: src });
    const dmrNet = [
      st.cc !== undefined ? `CC ${st.cc}` : '',
      st.slot ? `Slot ${st.slot}` : '',
      st.lock === '1' ? 'Locked' : '',
    ].filter(Boolean).join(' \u00b7 ');
    if (dmrNet) kvs.push({ label: 'DMR Sync', val: dmrNet, wide: true });
  } else if (m === 'Y') {
    // YSF
    if (st.src || st.dst) kvs.push({ label: 'Caller \u2192 Dest', val: `${st.src || '?'} \u2192 ${st.dst || '?'}` });
    if (st.dgid !== undefined) kvs.push({ label: 'DG-ID', val: st.dgid });
    if (st.up || st.dn) kvs.push({ label: 'Uplink / Downlink', val: [st.up, st.dn].filter(Boolean).join(' / '), wide: true });
  } else if (m === 'N') {
    // NXDN
    const dst = fmtParty(st.dst, st.dstn);
    const src = fmtParty(st.src, st.srcn);
    if (dst) kvs.push({ label: 'Talkgroup / Dst', val: dst });
    if (src) kvs.push({ label: 'Caller', val: src });
    const nxdnNet = [
      st.ran !== undefined ? `RAN ${st.ran}` : '',
      st.cch === '1' ? 'Control Ch' : '',
      st.lock === '1' ? 'Locked' : '',
    ].filter(Boolean).join(' \u00b7 ');
    if (nxdnNet) kvs.push({ label: 'NXDN Sync', val: nxdnNet, wide: true });
  } else if (m === 'T') {
    // TETRA
    const dst = fmtParty(st.dst, st.dstn);
    const src = fmtParty(st.src, st.srcn);
    if (dst) kvs.push({ label: 'Talkgroup', val: dst });
    if (src) kvs.push({ label: 'Talker', val: src });
    const cellParts = [
      st.mcc && st.mnc ? `MCC ${st.mcc} MNC ${st.mnc}` : '',
      st.la ? `LA ${st.la}${st.lan ? ` (${st.lan})` : ''}` : '',
      st.sync === '1' ? 'Synced' : '',
    ].filter(Boolean).join(' \u00b7 ');
    if (cellParts) kvs.push({ label: 'TETRA Cell', val: cellParts, wide: true });
  } else if (m === 'M') {
    // M17
    if (st.src || st.dst) kvs.push({ label: 'M17 Call', val: `${st.src || '?'} \u2192 ${st.dst || st.m17d || '?'}` });
    if (st.mt) kvs.push({ label: 'Meta Text', val: st.mt, wide: true });
  } else if (m === 'F') {
    // FM
    const fmBw = st.bw === '125' ? '12.5 kHz' : st.bw === '250' ? '25 kHz' : '';
    const tones = [
      st.rte === '1' && st.rt ? `RX ${st.rt}` : '',
      st.tte === '1' && st.tt ? `TX ${st.tt}` : '',
    ].filter(Boolean).join(' \u00b7 ');
    if (fmBw) kvs.push({ label: 'Bandwidth', val: fmBw });
    if (tones) kvs.push({ label: 'Tones', val: tones });
    if (st.txf && st.txf !== st.f) kvs.push({ label: 'TX Freq', val: `${formatFreqMhz(Number(st.txf))} MHz` });
  }

  if (monitor.lastAprs) {
    kvs.push({ label: 'Last APRS Packet', val: monitor.lastAprs.formatted, wide: true });
  }

  if (kvs.length === 0 && badges.length === 0) {
    els.monCallBox.innerHTML = '<div class="call-idle-msg">Standing by &mdash; no active call.</div>';
  } else {
    const gridHtml = kvs.length
      ? `<div class="call-kv-grid">${kvs
          .map(
            (kv) =>
              `<div class="call-kv${kv.wide ? ' call-kv-wide' : ''}"><span class="call-kv-label">${escapeHtml(kv.label)}</span><span class="call-kv-val">${escapeHtml(kv.val)}</span></div>`
          )
          .join('')}</div>`
      : '';
    const badgesHtml = badges.length
      ? `<div class="call-flags-row">${badges
          .map((b) => `<span class="call-badge ${b.cls}">${escapeHtml(b.text)}</span>`)
          .join('')}</div>`
      : '';
    els.monCallBox.innerHTML = gridHtml + badgesHtml;
  }

  // Secondary telemetry row from PCLINK_INFO
  const meta = [];
  if (info) {
    if (info.se !== undefined) meta.push(`SE: ${info.se}%`);
    if (info.good !== undefined || info.bad !== undefined) {
      meta.push(`Frames: ${info.good ?? 0} ok / ${info.bad ?? 0} bad`);
    }
    if (info.aprs === '1') {
      meta.push(`APRS ON (RX ${info.arx ?? 0} / TX ${info.atx ?? 0})`);
    } else if (Number(info.arx) > 0 || Number(info.atx) > 0) {
      meta.push(`APRS RX ${info.arx ?? 0} / TX ${info.atx ?? 0}`);
    }
  }
  els.monMetaRow.textContent = meta.join('  \u00b7  ');
}

function markMonitorPacketSeen() {
  if (!monitor.hasPacket) {
    monitor.hasPacket = true;
    clearMonitorWatchdog();
  }
}

function clearMonitorWatchdog() {
  if (monitor.watchdogTimer) {
    clearTimeout(monitor.watchdogTimer);
    monitor.watchdogTimer = null;
  }
}

function startMonitorWatchdog() {
  clearMonitorWatchdog();
  monitor.watchdogTimer = setTimeout(() => {
    monitor.watchdogTimer = null;
    if (monitor.connected && !monitor.hasPacket) {
      setMonitorError(
        'Connected to serial port, but no radio telemetry arrived after 5 seconds. Make sure your C62 is powered ON normally (NOT in Burn Mode), the 2-pin cable is pushed all the way in, and the correct COM port was selected.'
      );
    }
  }, 5000);
}

function updateMonitorVersionNotice(radioVer) {
  if (!els.monitorVerPill || !els.monitorUpdateBanner) return;
  if (!radioVer) {
    els.monitorVerPill.classList.add('hidden');
    els.monitorUpdateBanner.classList.add('hidden');
    return;
  }
  els.monitorVerPill.textContent = `FW ${radioVer}`;
  els.monitorVerPill.classList.remove('hidden');

  const radioSem = extractSemver(radioVer);
  const manSem = extractSemver(state.manifest.version);
  if (radioSem && manSem && compareSemver(manSem, radioSem) > 0) {
    els.monitorUpdateBanner.innerHTML = `<strong>Firmware update available:</strong> Radio is running <code>${escapeHtml(radioVer)}</code>; <strong>${escapeHtml(state.manifest.version)}</strong> is ready on the <a href="#flash" id="link-goto-flash-update">Flash Radio tab</a>.`;
    els.monitorUpdateBanner.classList.remove('hidden');
    const link = $('link-goto-flash-update');
    if (link) {
      link.addEventListener('click', (e) => {
        e.preventDefault();
        switchTab('flash', true);
      });
    }
  } else {
    els.monitorUpdateBanner.classList.add('hidden');
  }
}

// --- WEB-06: Live Radio Settings Schema & Panel (no @p PTT or @x APRS TX) ---
const TIMER_OPTIONS = [
  ['0', 'Off'], ['1', '5 s'], ['2', '10 s'], ['3', '15 s'], ['4', '20 s'],
  ['5', '25 s'], ['6', '30 s'], ['7', '1 min'], ['8', '2 min'], ['9', '3 min'],
  ['10', '4 min'], ['11', '5 min'], ['12', '15 min'], ['13', '30 min'],
  ['14', '45 min'], ['15', '1 hr'],
];

const SETTINGS_GROUPS = [
  {
    title: 'Display',
    items: [
      { key: 'bri', label: 'Brightness (%)', type: 'number', min: 5, max: 100 },
      { key: 'tmr', label: 'Backlight Timer', type: 'select', options: TIMER_OPTIONS },
      { key: 'dimt', label: 'Dim Timer', type: 'select', options: TIMER_OPTIONS },
      { key: 'diml', label: 'Dim Level (0=Default, 5-90%)', type: 'number', min: 0, max: 90 },
      { key: 'bat', label: 'Battery Display', type: 'select', options: [['0', 'Icon + %'], ['1', 'Icon'], ['2', 'Percent'], ['3', '% in Icon']] },
    ],
  },
  {
    title: 'Radio & FM',
    items: [
      { key: 'sql', label: 'Squelch (0-15)', type: 'number', min: 0, max: 15 },
      { key: 'tot', label: 'TX Timeout (TOT)', type: 'select', options: [['0', '180 s'], ['1', '60 s'], ['2', '120 s'], ['3', 'Off']] },
      { key: 'bcl', label: 'FM Busy Channel Lockout', type: 'select', options: [['0', 'Off'], ['1', 'Carrier'], ['2', 'Diff Tone']] },
      { key: 'kbeep', label: 'Key Beep', type: 'check' },
      { key: 'ssnd', label: 'Mute Startup Sound', type: 'check' },
      { key: 'tp', label: 'Talk Permit Tone (style)', type: 'number', min: 0, max: 5 },
      { key: 'rog', label: 'Roger Beep (style)', type: 'number', min: 0, max: 5 },
      { key: 'vox', label: 'VOX Level (0=Off)', type: 'number', min: 0, max: 10 },
      { key: 'voxd', label: 'VOX Delay (index)', type: 'number', min: 0, max: 5 },
      { key: 'scanr', label: 'Scan Resume', type: 'select', options: [['0', 'Carrier'], ['1', 'Time'], ['2', 'Stop']] },
      { key: 'scanall', label: 'Scan All Modes', type: 'check' },
      { key: 'hash', label: '# Key in TX', type: 'select', options: [['0', 'DTMF #'], ['1', '1750 Hz Tone']] },
      { key: 'fmsave', label: 'Save FM Calls', type: 'check' },
    ],
  },
  {
    title: 'APRS',
    items: [
      { key: 'call', label: 'Callsign (shared M17/APRS)', type: 'text', maxLen: 9 },
      { key: 'assid', label: 'APRS SSID (0=Default 7, 1-16)', type: 'number', min: 0, max: 16 },
      { key: 'amsg', label: 'Beacon Message Preset', type: 'select', options: [['0', 'Preset 0'], ['1', 'Preset 1'], ['2', 'Preset 2'], ['3', 'Preset 3'], ['4', 'Preset 4'], ['5', 'Preset 5']] },
      { key: 'aint', label: 'Auto Beacon Interval', type: 'select', options: [['0', 'Off'], ['1', '1 min'], ['2', '5 min'], ['3', '10 min'], ['4', '15 min']] },
      { key: 'asym', label: 'APRS Symbol Preset', type: 'select', options: [['0', '/[ Jogger'], ['1', '/> Car'], ['2', '/- House'], ['3', '/b Bike'], ['4', '/k Truck'], ['5', '/s Boat'], ['6', '/Y Yacht'], ['7', '/# Digi']] },
      { key: 'apath', label: 'APRS Path Preset', type: 'select', options: [['0', 'WIDE1-1'], ['1', 'WIDE1-1,WIDE2-1'], ['2', 'WIDE2-1'], ['3', 'ARISS'], ['4', 'Direct (none)']] },
      { key: 'alat', label: 'Latitude (deg, e.g. -34.9285)', type: 'coord', min: -90, max: 90 },
      { key: 'alon', label: 'Longitude (deg, e.g. 138.6007)', type: 'coord', min: -180, max: 180 },
      { key: 'acmt', label: 'Custom APRS Comment', type: 'text', maxLen: 15 },
    ],
  },
  {
    title: 'M17',
    items: [
      { key: 'can', label: 'M17 CAN (0-15)', type: 'number', min: 0, max: 15 },
      { key: 'canrx', label: 'Check M17 CAN on RX', type: 'check' },
      { key: 'meta', label: 'M17 Meta Text', type: 'text', maxLen: 52 },
      { key: 'm17save', label: 'Save M17 Calls', type: 'check' },
    ],
  },
  {
    title: 'DMR',
    items: [
      { key: 'slot', label: 'RX Timeslot Filter', type: 'select', options: [['0', 'Both'], ['1', 'TS1'], ['2', 'TS2']] },
      { key: 'cc', label: 'RX Colour Code (0=Any, 1-16=CC0-15)', type: 'number', min: 0, max: 16 },
      { key: 'dtxcc', label: 'TX Colour Code (0=CC1, 1-16=CC0-15)', type: 'number', min: 0, max: 16 },
      { key: 'dtxtg', label: 'TX Talkgroup (0=Default)', type: 'number', min: 0, max: 16777215 },
      { key: 'dtxid', label: 'TX Radio ID (0=Default)', type: 'number', min: 0, max: 16777215 },
      { key: 'dsave', label: 'Save DMR Calls', type: 'check' },
    ],
  },
  {
    title: 'NXDN',
    items: [
      { key: 'nran', label: 'RX RAN (0=Any, 1-64=RAN0-63)', type: 'number', min: 0, max: 64 },
      { key: 'nfol', label: 'Follow Trunked Grants', type: 'check' },
      { key: 'nhide', label: 'Hide Encrypted Calls', type: 'check' },
      { key: 'ntxran', label: 'TX RAN (0=RAN1, 1-64=RAN0-63)', type: 'number', min: 0, max: 64 },
      { key: 'ntxtg', label: 'TX Talkgroup (0=1)', type: 'number', min: 0, max: 65535 },
      { key: 'ntxid', label: 'TX Unit ID (0=1)', type: 'number', min: 0, max: 65535 },
      { key: 'nsave', label: 'Save NXDN Calls', type: 'check' },
    ],
  },
  {
    title: 'P25 & YSF',
    items: [
      { key: 'pnac', label: 'P25 RX NAC (0=Any, 1-4096=NAC+1)', type: 'number', min: 0, max: 4096 },
      { key: 'pfol', label: 'P25 Follow Trunk Grants', type: 'check' },
      { key: 'penc', label: 'P25 Show Encrypted', type: 'check' },
      { key: 'ydgid', label: 'YSF RX DG-ID (0=Any, 1-99)', type: 'number', min: 0, max: 99 },
    ],
  },
  {
    title: 'TETRA',
    items: [
      { key: 'tfol', label: 'Follow Calls', type: 'check' },
      { key: 'tjoin', label: 'Late Entry Join', type: 'check' },
      { key: 'troam', label: 'Cell Roaming', type: 'check' },
      { key: 'talarm', label: 'Alarm Beep', type: 'check' },
      { key: 'tkeep', label: 'Keep TG Filter', type: 'check' },
      { key: 'tlast', label: 'Show Last Call', type: 'check' },
      { key: 'tafc', label: 'TETRA AFC', type: 'check' },
      { key: 'tsave', label: 'Save TETRA Calls', type: 'select', options: [['0', 'Off'], ['1', 'All'], ['2', 'Marked'], ['3', 'In Filter']] },
    ],
  },
  {
    title: 'Accessibility',
    items: [
      { key: 'latch', label: 'Auto-Latch Side Shortcuts', type: 'check' },
      { key: 'vp', label: 'Voice Prompts', type: 'select', options: [['0', 'Off'], ['1', 'Beep'], ['2', 'Low'], ['3', 'Medium'], ['4', 'High']] },
      { key: 'phon', label: 'Phonetic Spelling', type: 'check' },
    ],
  },
];

function sendSettingDebounced(key, value, immediate = false) {
  if (!monitor.connected || !monitor.client) return;
  const prev = monitor.settingsTimers.get(key);
  if (prev) clearTimeout(prev);
  const fire = () => {
    monitor.settingsTimers.delete(key);
    if (!monitor.connected || !monitor.client) return;
    monitor.client.setSetting(key, value).catch((err) => setMonitorError(formatSerialError(err)));
  };
  if (immediate) {
    fire();
  } else {
    monitor.settingsTimers.set(key, setTimeout(fire, 350));
  }
}

function renderRadioSettingsPanel(settings) {
  if (!els.monitorSettingsBody) return;
  if (!settings || Object.keys(settings).length === 0) {
    els.monitorSettingsBody.innerHTML = '<p class="helper-text">Connect your radio in normal power-on mode to view and change live radio settings.</p>';
    if (els.monitorSettingsStatus) els.monitorSettingsStatus.textContent = 'Connect radio to view & edit';
    return;
  }

  const existing = els.monitorSettingsBody.querySelector('.settings-groups');
  if (!existing) {
    const groupsWrap = document.createElement('div');
    groupsWrap.className = 'settings-groups';

    for (const grp of SETTINGS_GROUPS) {
      const present = grp.items.filter((it) => Object.prototype.hasOwnProperty.call(settings, it.key));
      if (present.length === 0) continue;

      const sec = document.createElement('div');
      sec.className = 'settings-group';
      sec.innerHTML = `<h4 class="settings-group-title">${escapeHtml(grp.title)}</h4>`;
      const grid = document.createElement('div');
      grid.className = 'settings-grid';

      for (const it of present) {
        const row = document.createElement('label');
        row.className = it.type === 'check' ? 'setting-row setting-row-check' : 'setting-row';
        if (it.type === 'check') {
          row.innerHTML = `<input type="checkbox" data-skey="${it.key}" data-stype="check"><span>${escapeHtml(it.label)}</span>`;
        } else if (it.type === 'select') {
          const opts = it.options.map(([v, lbl]) => `<option value="${v}">${escapeHtml(lbl)}</option>`).join('');
          row.innerHTML = `<span>${escapeHtml(it.label)}</span><select class="ch-select" data-skey="${it.key}" data-stype="select">${opts}</select>`;
        } else if (it.type === 'coord') {
          row.innerHTML = `<span>${escapeHtml(it.label)}</span><input type="number" step="0.0001" min="${it.min}" max="${it.max}" class="ch-input mono" data-skey="${it.key}" data-stype="coord">`;
        } else if (it.type === 'number') {
          row.innerHTML = `<span>${escapeHtml(it.label)}</span><input type="number" min="${it.min}" max="${it.max}" class="ch-input mono" data-skey="${it.key}" data-stype="number">`;
        } else {
          row.innerHTML = `<span>${escapeHtml(it.label)}</span><input type="text" maxlength="${it.maxLen || 32}" class="ch-input mono" data-skey="${it.key}" data-stype="text">`;
        }
        grid.appendChild(row);
      }

      sec.appendChild(grid);
      groupsWrap.appendChild(sec);
    }

    els.monitorSettingsBody.innerHTML = '';
    els.monitorSettingsBody.appendChild(groupsWrap);
  }

  // Update field values without clobbering the currently focused input!
  const active = document.activeElement;
  for (const input of els.monitorSettingsBody.querySelectorAll('[data-skey]')) {
    if (input === active) continue;
    const key = input.dataset.skey;
    if (!Object.prototype.hasOwnProperty.call(settings, key)) continue;
    const raw = settings[key];
    const stype = input.dataset.stype;
    if (stype === 'check') {
      input.checked = raw === '1';
    } else if (stype === 'coord') {
      const n = Number(raw);
      input.value = Number.isFinite(n) ? (n / 10000).toFixed(4) : '0.0000';
    } else {
      input.value = raw;
    }
  }

  if (els.monitorSettingsStatus) {
    els.monitorSettingsStatus.textContent = `${Object.keys(settings).length} live settings synced`;
  }
}

function handleMonitorSettings(settings) {
  markMonitorPacketSeen();
  monitor.lastSettings = settings;
  renderRadioSettingsPanel(settings);
}

// --- WEB-17: 4x Nearest-Neighbor PNG Screenshot & 8 kHz 16-bit WAV Recorder ---
function saveMonitorPng() {
  if (!monitor.renderer || !monitor.hasFrame) return;
  const w = monitor.renderer.width;
  const h = monitor.renderer.height;
  const scale = 4;

  const srcCanvas = document.createElement('canvas');
  srcCanvas.width = w;
  srcCanvas.height = h;
  const srcCtx = srcCanvas.getContext('2d');
  const imgData = srcCtx.createImageData(w, h);
  imgData.data.set(monitor.renderer.fb);
  srcCtx.putImageData(imgData, 0, 0);

  const outCanvas = document.createElement('canvas');
  outCanvas.width = w * scale;
  outCanvas.height = h * scale;
  const outCtx = outCanvas.getContext('2d');
  outCtx.imageSmoothingEnabled = false;
  outCtx.drawImage(srcCanvas, 0, 0, outCanvas.width, outCanvas.height);

  const stamp = `${todayDateStamp()}-${nowTimeStamp().replace(/:/g, '')}`;
  outCanvas.toBlob((blob) => {
    if (!blob) return;
    const url = URL.createObjectURL(blob);
    triggerBlobDownload(url, `ultra62-screen-${stamp}.png`);
    setTimeout(() => URL.revokeObjectURL(url), 4000);
  }, 'image/png');
}

function buildWavBytes(chunks, totalSamples, sampleRate = 8000) {
  const dataLen = totalSamples * 2;
  const buf = new ArrayBuffer(44 + dataLen);
  const view = new DataView(buf);
  const writeStr = (off, s) => {
    for (let i = 0; i < s.length; i++) view.setUint8(off + i, s.charCodeAt(i));
  };
  writeStr(0, 'RIFF');
  view.setUint32(4, 36 + dataLen, true);
  writeStr(8, 'WAVE');
  writeStr(12, 'fmt ');
  view.setUint32(16, 16, true); // PCM chunk size
  view.setUint16(20, 1, true); // PCM format
  view.setUint16(22, 1, true); // mono
  view.setUint32(24, sampleRate, true);
  view.setUint32(28, sampleRate * 2, true); // byte rate
  view.setUint16(32, 2, true); // block align
  view.setUint16(34, 16, true); // bits per sample
  writeStr(36, 'data');
  view.setUint32(40, dataLen, true);

  const pcmOut = new Int16Array(buf, 44, totalSamples);
  let pos = 0;
  for (const chunk of chunks) {
    pcmOut.set(chunk, pos);
    pos += chunk.length;
  }
  return new Uint8Array(buf);
}

function toggleWavRecording() {
  if (!monitor.recording) {
    if (!monitor.connected) return;
    monitor.recording = true;
    monitor.recChunks = [];
    monitor.recSamples = 0;
    els.btnMonitorRec.textContent = 'Stop WAV (0s)';
    els.btnMonitorRec.setAttribute('aria-pressed', 'true');
    els.btnMonitorRec.classList.add('btn-rec-on');
  } else {
    monitor.recording = false;
    els.btnMonitorRec.textContent = 'Record WAV';
    els.btnMonitorRec.setAttribute('aria-pressed', 'false');
    els.btnMonitorRec.classList.remove('btn-rec-on');
    els.btnMonitorRec.disabled = !monitor.connected;
    if (monitor.recSamples > 0) {
      const wav = buildWavBytes(monitor.recChunks, monitor.recSamples, 8000);
      const stamp = `${todayDateStamp()}-${nowTimeStamp().replace(/:/g, '')}`;
      downloadBytes(wav, `ultra62-audio-${stamp}.wav`, 'audio/wav');
    }
    monitor.recChunks = [];
    monitor.recSamples = 0;
  }
}

function handleMonitorAudio(decoded) {
  if (!monitor.recording || !decoded?.pcmFloat32?.length) return;
  const src = decoded.pcmFloat32;
  const i16 = new Int16Array(src.length);
  for (let i = 0; i < src.length; i++) {
    const clamped = Math.max(-1, Math.min(1, src[i]));
    i16[i] = Math.round(clamped * 32767);
  }
  monitor.recChunks.push(i16);
  monitor.recSamples += i16.length;
  const secs = Math.floor(monitor.recSamples / 8000);
  if (els.btnMonitorRec) {
    els.btnMonitorRec.textContent = `Stop WAV (${secs}s)`;
  }
}

function handleMonitorStatus(st) {
  markMonitorPacketSeen();
  monitor.lastStatus = st;

  const freqHz = Number(st.f);
  els.monFreq.textContent = Number.isFinite(freqHz) && freqHz > 0
    ? `${formatFreqMhz(freqHz)} MHz`
    : '---.---- MHz';

  const chName = st.ch ? st.ch : (st.vm === '0' ? 'VFO Mode' : 'Memory Channel');
  const cn = Number(st.cn);
  els.monChannel.textContent = st.vm !== '0' && cn > 0 && st.ch ? `#${cn} \u00b7 ${chName}` : chName;

  const modeLetter = st.m || '';
  const modeName = MODE_LETTER_NAME[modeLetter] || modeLetter || '--';
  els.monModeBadge.textContent = modeName;

  // Highlight active mode button
  for (const btn of els.monitorModeSwitcher.querySelectorAll('.mode-btn')) {
    btn.classList.toggle('active', btn.dataset.modeChar === modeLetter);
  }

  // RSSI meter (-130 dBm .. -50 dBm)
  const rssi = Number(st.r);
  if (Number.isFinite(rssi)) {
    const pct = Math.max(0, Math.min(100, ((rssi + 130) / 80) * 100));
    els.monRssiFill.style.width = `${pct.toFixed(0)}%`;
    els.monRssiText.textContent = `${rssi} dBm`;
  }

  // RX / TX / IDLE pill
  els.monitorRtxPill.classList.remove('pill-offline', 'pill-idle', 'pill-rx', 'pill-tx');
  if (st.tx === '1') {
    els.monitorRtxPill.textContent = 'TX';
    els.monitorRtxPill.classList.add('pill-tx');
  } else if (st.call === '1' || st.rx === '1') {
    els.monitorRtxPill.textContent = 'RX';
    els.monitorRtxPill.classList.add('pill-rx');
  } else {
    els.monitorRtxPill.textContent = 'IDLE';
    els.monitorRtxPill.classList.add('pill-idle');
  }

  renderMonitorCallDetails();

  // Log unique call transitions into the Live Call & APRS feed
  const activeCall = st.call === '1' || ((modeLetter === 'F' || modeLetter === 'M') && st.rx === '1');
  if (activeCall) {
    const sig = [modeLetter, st.f, st.src, st.dst, st.nac, st.dgid, st.slot, st.txt].join('|');
    if (sig !== monitor.lastCallSig) {
      monitor.lastCallSig = sig;
      const freqLabel = Number.isFinite(freqHz) && freqHz > 0 ? `${formatFreqMhz(freqHz)} MHz` : '';
      const parts = [modeName, freqLabel];
      if (st.ch) parts.push(st.ch);
      if (st.src || st.srcn) parts.push(`From: ${st.srcn ? `${st.srcn} (${st.src})` : st.src}`);
      if (st.dst || st.dstn) parts.push(`To: ${st.dstn ? `${st.dstn} (${st.dst})` : st.dst}`);
      if (st.nac) parts.push(`NAC 0x${st.nac}`);
      if (st.dgid !== undefined && modeLetter === 'Y') parts.push(`DG-ID ${st.dgid}`);
      if (st.slot) parts.push(`TS${st.slot}`);
      if (st.txt) parts.push(`"${st.txt}"`);
      if (st.enc === '1') parts.push('[ENC]');
      pushFeedEntry('call', parts.filter(Boolean).join(' \u00b7 '));
    }
  } else {
    monitor.lastCallSig = '';
  }
}

function handleMonitorInfo(info) {
  markMonitorPacketSeen();
  monitor.lastInfo = info;

  if (info.ver !== undefined) {
    updateMonitorVersionNotice(info.ver);
  }

  if (info.bat !== undefined) {
    const bat = Number(info.bat);
    els.monitorBatPill.textContent = Number.isFinite(bat) ? `BAT ${bat}%` : 'BAT --%';
    els.monitorBatPill.classList.remove('pill-muted', 'pill-bat-ok', 'pill-bat-warn', 'pill-bat-low');
    if (!Number.isFinite(bat)) els.monitorBatPill.classList.add('pill-muted');
    else if (bat >= 40) els.monitorBatPill.classList.add('pill-bat-ok');
    else if (bat >= 20) els.monitorBatPill.classList.add('pill-bat-warn');
    else els.monitorBatPill.classList.add('pill-bat-low');
  }

  if (info.sds) {
    const sdsKey = `${info.sdss || ''}|${info.sds}`;
    if (sdsKey !== monitor.lastSdsKey) {
      monitor.lastSdsKey = sdsKey;
      const from = info.sdsn ? `${info.sdsn} (${info.sdss})` : (info.sdss || 'Unknown');
      pushFeedEntry('sds', `From ${from}: ${info.sds}`);
    }
  }

  renderMonitorCallDetails();
}

function handleMonitorAprs({ frame }) {
  markMonitorPacketSeen();
  const decoded = decodeAx25Frame(frame);
  monitor.lastAprs = decoded;
  pushFeedEntry('aprs', decoded.formatted, { aprsSrc: decoded.src });
  renderMonitorCallDetails();
}

function handleMonitorFrame() {
  markMonitorPacketSeen();
  if (!monitor.hasFrame) {
    monitor.hasFrame = true;
    els.monitorCanvasOverlay.classList.add('hidden');
    if (els.btnMonitorPng) els.btnMonitorPng.disabled = false;
  }
}

function initMonitorObjects() {
  monitor.renderer = new RadioScreenRenderer(els.monitorCanvas);
  monitor.audioPlayer = new WebAudioPlayer({ muted: true, volume: 0.8 });

  monitor.client = new PclinkClient({
    baudRate: 115200,
    screenRenderer: monitor.renderer,
    audioPlayer: monitor.audioPlayer,
    onAudio: handleMonitorAudio,
    onStatus: handleMonitorStatus,
    onInfo: handleMonitorInfo,
    onSettings: handleMonitorSettings,
    onAprs: handleMonitorAprs,
    onDraw: handleMonitorFrame,
    onScreen: handleMonitorFrame,
    onLogLine: (line) => {
      const trimmed = line.trim();
      if (trimmed) pushFeedEntry('raw', trimmed);
    },
    onConnect: () => {
      monitor.connected = true;
      monitor.hasFrame = false;
      monitor.hasPacket = false;
      monitor.lastSettings = null;
      setMonitorError('');
      els.monitorCanvasOverlay.textContent = 'Connected \u2014 waiting for radio screen...';
      els.monitorCanvasOverlay.classList.remove('hidden');
      els.monitorRtxPill.textContent = 'IDLE';
      els.monitorRtxPill.className = 'status-pill pill-idle';
      updateMonitorControlsEnabled();
      renderMonitorFeed();
      startMonitorWatchdog();
      // Request immediate full screen + settings snapshot
      monitor.client.requestScreen().catch(() => {});
      monitor.client.requestSettings().catch(() => {});
    },
    onDisconnect: (err) => {
      clearMonitorWatchdog();
      if (monitor.recording) toggleWavRecording();
      monitor.connected = false;
      monitor.hasFrame = false;
      monitor.hasPacket = false;
      monitor.lastCallSig = '';
      monitor.lastInfo = null;
      monitor.lastSettings = null;
      for (const t of monitor.settingsTimers.values()) clearTimeout(t);
      monitor.settingsTimers.clear();
      els.monitorCanvasOverlay.textContent = 'Connect your powered-on radio to mirror its screen live';
      els.monitorCanvasOverlay.classList.remove('hidden');
      els.monitorRtxPill.textContent = 'OFFLINE';
      els.monitorRtxPill.className = 'status-pill pill-offline';
      els.monitorBatPill.textContent = 'BAT --%';
      els.monitorBatPill.className = 'status-pill pill-muted';
      updateMonitorVersionNotice(null);
      renderRadioSettingsPanel(null);
      if (err) {
        setMonitorError(`Disconnected: ${formatSerialError(err)}`);
      }
      updateMonitorControlsEnabled();
    },
    onError: () => {
      // Transient UART framing/CRC noise is handled silently by demux resync
    },
  });
}

async function connectMonitor() {
  if (!state.serialSupported || state.busy || monitor.connected) return;
  setMonitorError('');
  try {
    const port = await requestRadioPort();
    await monitor.client.connect(port);
  } catch (err) {
    if (err && err.name === 'NotFoundError') return; // User cancelled port picker
    setMonitorError(formatSerialError(err));
  }
}

async function disconnectMonitor() {
  if (!monitor.client || !monitor.connected) return;
  try {
    await monitor.client.disconnect();
  } catch (_) {
    // Ignore close errors
  }
}

async function toggleMonitorAudio() {
  monitor.audioEnabled = !monitor.audioEnabled;
  if (monitor.audioEnabled) {
    try {
      await monitor.audioPlayer.resume();
    } catch (_) {
      // Ignore if AudioContext cannot start
    }
    monitor.audioPlayer.setMuted(false);
    els.btnMonitorAudio.textContent = 'Audio: ON';
    els.btnMonitorAudio.setAttribute('aria-pressed', 'true');
    els.btnMonitorAudio.classList.add('btn-audio-on');
  } else {
    monitor.audioPlayer.setMuted(true);
    els.btnMonitorAudio.textContent = 'Audio: OFF';
    els.btnMonitorAudio.setAttribute('aria-pressed', 'false');
    els.btnMonitorAudio.classList.remove('btn-audio-on');
  }
}

// ---------------------------------------------------------------------------
// Initialization & Event Wiring
// ---------------------------------------------------------------------------
function init() {
  // Web Serial banner
  if (!state.serialSupported) {
    els.browserBanner.classList.remove('hidden');
    for (const btn of document.querySelectorAll('[data-serial-action]')) {
      btn.title = 'Requires desktop Chrome, Edge, or Opera with Web Serial support';
    }
    appendLog('Web Serial API not detected in this browser. Open in desktop Chrome, Edge, or Opera.');
  } else {
    appendLog('Ready. Put your Retevis C62 in Burn Mode to begin.');
  }

  // Tab navigation + URL hash routing
  for (const btn of [els.tabBtnFlash, els.tabBtnChannels, els.tabBtnMonitor]) {
    btn.addEventListener('click', () => switchTab(btn.dataset.tab, true));
  }
  window.addEventListener('hashchange', () => switchTab(readTabFromHash(), false));
  switchTab(readTabFromHash(), false);

  // Quick disconnect monitor buttons in Flash & Channel Editor serial-lock bars
  els.btnFlashDisconnectMonitor.addEventListener('click', disconnectMonitor);
  els.btnChDisconnectMonitor.addEventListener('click', disconnectMonitor);

  // Sync "Show all ports" checkboxes (WEB-09)
  for (const chk of els.showAllPortsCheckboxes) {
    chk.addEventListener('change', () => {
      state.showAllPorts = Boolean(chk.checked);
      for (const other of els.showAllPortsCheckboxes) {
        other.checked = state.showAllPorts;
      }
    });
  }

  // --- Tab 1 Events ---
  for (const radio of els.variantRadios) {
    radio.addEventListener('change', () => {
      if (radio.checked) {
        state.selectedVariant = radio.value;
        updateVariantSelectionUI();
      }
    });
  }

  els.chkIncludeDsp.addEventListener('change', updateFlashPlanSummary);
  els.customFwInput.addEventListener('change', handleCustomFirmwareChange);
  els.channelsFileInput.addEventListener('change', handleChannelsFileChange);
  els.btnClearChannels.addEventListener('click', clearChannelsFile);
  els.restoreFileInput.addEventListener('change', handleRestoreFileChange);
  if (els.restoreSettingsInput) {
    els.restoreSettingsInput.addEventListener('change', handleRestoreSettingsFileChange);
  }

  els.btnBackup.addEventListener('click', runBackup);
  if (els.btnBackupCal) els.btnBackupCal.addEventListener('click', runQuickCalBackup);
  if (els.btnBackupSettings) els.btnBackupSettings.addEventListener('click', runSettingsBackup);
  els.btnRestore.addEventListener('click', runRestore);
  if (els.btnRestoreSettings) els.btnRestoreSettings.addEventListener('click', runSettingsRestore);
  els.btnFlash.addEventListener('click', runFlash);

  els.btnCopyLog.addEventListener('click', async () => {
    try {
      await navigator.clipboard.writeText(els.activityLog.textContent || '');
      els.btnCopyLog.textContent = 'Copied!';
      setTimeout(() => { els.btnCopyLog.textContent = 'Copy Log'; }, 1500);
    } catch (_) {
      els.btnCopyLog.textContent = 'Copy failed';
      setTimeout(() => { els.btnCopyLog.textContent = 'Copy Log'; }, 1500);
    }
  });
  els.btnClearLog.addEventListener('click', clearLog);

  // --- Tab 2 Events (Channel Editor) ---
  // WEB-01: Restore from localStorage if present, else start empty (never silently load example)
  chState.model = loadSavedChannelModel();

  els.chTableBody.addEventListener('input', handleChannelTableEvent);
  els.chTableBody.addEventListener('change', handleChannelTableEvent);
  els.chTableBody.addEventListener('click', handleChannelTableClick);

  els.btnChLoadSample.addEventListener('click', () => {
    if (modelIsNonEmpty(chState.model)) {
      if (!window.confirm('Loading the example list will replace your current channels and contacts. Continue?')) {
        return;
      }
    }
    saveUndoSnapshot();
    chState.model = cloneChannelModel(SAMPLE_CHANNEL_LIST);
    renderAllChannelEditor();
    showChResultWithUndo(
      'success',
      '<div class="result-title">Example Channel List Loaded</div><div>Edit frequencies and tones for your region and licence before transmitting.</div>'
    );
  });

  if (els.btnChReadRadio) {
    els.btnChReadRadio.addEventListener('click', runChannelListRead);
  }

  els.chImportInput.addEventListener('change', handleChannelImport);

  els.btnChAdd.addEventListener('click', () => {
    hideResult(els.chResult);
    const n = chState.model.channels.length + 1;
    chState.model.channels.push({
      name: `Channel ${n}`,
      mode: OPMODE.FM,
      rxHz: 146520000,
      txHz: 146520000,
      bw: 25000,
      rxOnly: false,
      rxTone: '',
      txTone: '',
      dmrKey: '',
      dmrKeyId: 1,
      dmrTg: 0,
      dmrCc: null,
      dmrTs: 0,
      dmrPrivate: false,
      nxdnRan: null,
      nxdnTg: 0,
      nxdnLcn: 0,
      nac: null,
      p25Site: false,
      siteIndex: null,
      siteCcs: [],
      dgId: 0,
      txDgId: 0,
    });
    renderChannelsTable();
  });

  // WEB-11: Sort channels by Name / Freq / Mode
  if (els.chSortSelect) {
    els.chSortSelect.addEventListener('change', () => {
      const by = els.chSortSelect.value;
      els.chSortSelect.value = '';
      if (!by || chState.model.channels.length < 2) return;
      saveUndoSnapshot();
      chState.model.channels.sort((a, b) => {
        if (by === 'name') return String(a.name || '').localeCompare(String(b.name || ''), undefined, { numeric: true, sensitivity: 'base' });
        if (by === 'freq') return (a.rxHz - b.rxHz) || String(a.name || '').localeCompare(String(b.name || ''));
        if (by === 'mode') return (a.mode - b.mode) || (a.rxHz - b.rxHz);
        return 0;
      });
      renderChannelsTable();
      showChResultWithUndo('success', `<div class="result-title">Sorted channels by ${escapeHtml(by)}</div>`);
    });
  }

  const zFilter = $('zone-filter-select');
  if (zFilter) {
    zFilter.addEventListener('change', () => {
      renderChannelsTable();
    });
  }
  const btnZoneTab = $('btn-zone-tab');
  const zonePanel = $('zone-manager-panel');
  if (btnZoneTab && zonePanel) {
    btnZoneTab.addEventListener('click', () => {
      zonePanel.classList.toggle('hidden');
      if (!zonePanel.classList.contains('hidden')) {
        const inp = $('zone-assign-input');
        if (inp) inp.focus();
      }
    });
  }
  const createZoneFromInput = () => {
    const inp = $('zone-assign-input');
    const zName = String(inp?.value ?? '').trim();
    if (!zName) {
      if (inp) inp.focus();
      return;
    }
    chState.customZones.add(zName);
    if (inp) inp.value = '';
    renderChannelsTable();
    showChResultWithUndo('success', `<div class="result-title">Zone "${escapeHtml(zName)}" ajoutée — sélectionne-la dans le menu Zone après Détails.</div>`);
  };
  const btnZoneCreate = $('btn-zone-create');
  if (btnZoneCreate) {
    btnZoneCreate.addEventListener('click', createZoneFromInput);
  }
  const zoneInput = $('zone-assign-input');
  if (zoneInput) {
    zoneInput.addEventListener('keydown', (e) => {
      if (e.key === 'Enter') {
        e.preventDefault();
        createZoneFromInput();
      }
    });
  }
  const btnZoneRename = $('btn-zone-rename');
  if (btnZoneRename) {
    btnZoneRename.addEventListener('click', () => {
      const oldZ = zFilter ? zFilter.value : '__ALL__';
      const newZ = String($('zone-assign-input')?.value ?? '').trim();
      if (oldZ === '__ALL__' || oldZ === '__NONE__' || !newZ) return;
      saveUndoSnapshot();
      let n = 0;
      chState.model.channels.forEach((ch) => {
        if (String(ch.zone ?? '').trim() === oldZ) {
          ch.zone = newZ;
          n++;
        }
      });
      chState.customZones.delete(oldZ);
      chState.customZones.add(newZ);
      if (zFilter) zFilter.value = newZ;
      if ($('zone-assign-input')) $('zone-assign-input').value = '';
      renderChannelsTable();
      updateChannelCompileStatus();
      showChResultWithUndo('success', `<div class="result-title">Zone "${escapeHtml(oldZ)}" renommée en "${escapeHtml(newZ)}" (${n} canaux)</div>`);
    });
  }
  const btnZoneDelete = $('btn-zone-delete');
  if (btnZoneDelete) {
    btnZoneDelete.addEventListener('click', () => {
      const oldZ = zFilter ? zFilter.value : '__ALL__';
      if (oldZ === '__ALL__' || oldZ === '__NONE__') return;
      saveUndoSnapshot();
      let n = 0;
      chState.model.channels.forEach((ch) => {
        if (String(ch.zone ?? '').trim() === oldZ) {
          ch.zone = '';
          n++;
        }
      });
      chState.customZones.delete(oldZ);
      if (zFilter) zFilter.value = '__ALL__';
      renderChannelsTable();
      updateChannelCompileStatus();
      showChResultWithUndo('success', `<div class="result-title">Zone "${escapeHtml(oldZ)}" supprimée (${n} canaux libérés)</div>`);
    });
  }

  const selAllChk = $('ch-select-all');
  if (selAllChk) {
    selAllChk.addEventListener('change', () => {
      const checked = selAllChk.checked;
      const rows = els.chTableBody.querySelectorAll('tr[data-ch-index]');
      rows.forEach((r) => {
        const c = chState.model.channels[Number(r.dataset.chIndex)];
        if (!c) return;
        if (checked) chState.selectedChannels.add(c);
        else chState.selectedChannels.delete(c);
      });
      renderChannelsTable();
    });
  }
  const btnDelSel = $('btn-ch-delete-selected');
  if (btnDelSel) {
    btnDelSel.addEventListener('click', () => {
      const toDelete = chState.model.channels.filter((c) => chState.selectedChannels.has(c));
      if (toDelete.length === 0) return;
      saveUndoSnapshot();
      chState.model.channels = chState.model.channels.filter((c) => !chState.selectedChannels.has(c));
      chState.selectedChannels = new WeakSet();
      renderChannelsTable();
      showChResultWithUndo('success', `<div class="result-title">${toDelete.length} canal(aux) supprimé(s)</div>`);
    });
  }
  const btnBulkZone = $('btn-ch-bulk-zone');
  if (btnBulkZone) {
    btnBulkZone.addEventListener('click', () => {
      const sel = $('ch-bulk-zone-select');
      if (!sel || sel.value === '__PICK__') return;
      const targetZone = sel.value;
      const picked = chState.model.channels.filter((c) => chState.selectedChannels.has(c));
      if (picked.length === 0) return;
      saveUndoSnapshot();
      picked.forEach((c) => { c.zone = targetZone; });
      if (targetZone) chState.customZones.add(targetZone);
      chState.selectedChannels = new WeakSet();
      renderChannelsTable();
      showChResultWithUndo('success', `<div class="result-title">${picked.length} canal(aux) placé(s) dans "${escapeHtml(targetZone || 'Sans zone')}"</div>`);
    });
  }
  const btnClearSel = $('btn-ch-clear-selection');
  if (btnClearSel) {
    btnClearSel.addEventListener('click', () => {
      chState.selectedChannels = new WeakSet();
      renderChannelsTable();
    });
  }

  els.btnChClear.addEventListener('click', () => {
    if (modelIsNonEmpty(chState.model) && !window.confirm('Clear all channels and contact names from the editor?')) {
      return;
    }
    saveUndoSnapshot();
    chState.model = createEmptyModel();
    renderAllChannelEditor();
    showChResultWithUndo('success', '<div class="result-title">Channel list cleared</div>');
  });

  // Contact table add/edit/delete handlers
  els.btnAddP25Tg.addEventListener('click', () => {
    const used = new Set(chState.model.p25Tgs.map((t) => `${t.tgid}:${t.sysId || 0}`));
    let nextId = 100;
    while (used.has(`${nextId}:0`)) nextId++;
    chState.model.p25Tgs.push({
      tgid: nextId,
      alias: `TG ${nextId}`,
      allow: true,
      block: false,
      save: false,
      priority: 0,
      nac: 0,
      sysId: 0,
    });
    renderContactTables();
  });

  els.btnAddDmrId.addEventListener('click', () => {
    const used = new Set(chState.model.dmrContacts.map((c) => c.id));
    let nextId = 91;
    while (used.has(nextId)) nextId++;
    chState.model.dmrContacts.push({ id: nextId, name: `DMR ${nextId}`, private: false, block: false, priority: 0 });
    renderContactTables();
  });

  els.btnAddNxdnId.addEventListener('click', () => {
    const used = new Set(chState.model.nxdnContacts.map((c) => c.id));
    let nextId = 100;
    while (used.has(nextId)) nextId++;
    chState.model.nxdnContacts.push({ id: nextId, name: `NXDN ${nextId}` });
    renderContactTables();
  });

  els.btnAddTetraId.addEventListener('click', () => {
    const used = new Set(chState.model.tetraIds.map((t) => t.ssi));
    let nextSsi = 1001;
    while (used.has(nextSsi)) nextSsi++;
    chState.model.tetraIds.push({ ssi: nextSsi, name: `Group ${nextSsi}`, mask: 0, priority: 0 });
    renderContactTables();
  });

  // P25 TG edits & delete
  const onP25TgChange = (e) => {
    const tr = e.target.closest('tr[data-idx]');
    if (!tr) return;
    const item = chState.model.p25Tgs[Number(tr.dataset.idx)];
    if (!item) return;
    const f = e.target.dataset.cfield;
    if (f === 'tgid') item.tgid = Number(e.target.value);
    else if (f === 'alias') item.alias = e.target.value;
    else if (f === 'sysId') {
      const raw = e.target.value.trim().replace(/^0x/i, '');
      item.sysId = raw === '' ? 0 : (/^[0-9a-fA-F]{1,4}$/.test(raw) ? parseInt(raw, 16) : NaN);
    }
    else if (f === 'priority') item.priority = Number(e.target.value);
    else if (f === 'allow') item.allow = e.target.checked;
    else if (f === 'block') item.block = e.target.checked;
    else if (f === 'save') item.save = e.target.checked;
    updateChannelCompileStatus();
  };
  els.p25TgBody.addEventListener('input', onP25TgChange);
  els.p25TgBody.addEventListener('change', onP25TgChange);
  els.p25TgBody.addEventListener('click', (e) => {
    if (!e.target.closest('[data-cdel="p25tg"]')) return;
    const tr = e.target.closest('tr[data-idx]');
    if (!tr) return;
    chState.model.p25Tgs.splice(Number(tr.dataset.idx), 1);
    renderContactTables();
  });

  // DMR / NXDN contact edits & delete
  const onDmrNxdnChange = (e) => {
    const tr = e.target.closest('tr[data-idx]');
    if (!tr) return;
    const list = tr.dataset.kind === 'dmr' ? chState.model.dmrContacts : chState.model.nxdnContacts;
    const item = list[Number(tr.dataset.idx)];
    if (!item) return;
    const f = e.target.dataset.cfield;
    if (f === 'id') item.id = Number(e.target.value);
    else if (f === 'name') item.name = e.target.value;
    else if (f === 'private') item.private = e.target.checked;
    else if (f === 'block') item.block = e.target.checked;
    else if (f === 'priority') item.priority = Number(e.target.value);
    updateChannelCompileStatus();
  };
  els.dmrNxdnBody.addEventListener('input', onDmrNxdnChange);
  els.dmrNxdnBody.addEventListener('change', onDmrNxdnChange);
  els.dmrNxdnBody.addEventListener('click', (e) => {
    if (!e.target.closest('[data-cdel="dmrnxdn"]')) return;
    const tr = e.target.closest('tr[data-idx]');
    if (!tr) return;
    const list = tr.dataset.kind === 'dmr' ? chState.model.dmrContacts : chState.model.nxdnContacts;
    list.splice(Number(tr.dataset.idx), 1);
    renderContactTables();
  });

  // TETRA ID edits & delete
  const onTetraChange = (e) => {
    const tr = e.target.closest('tr[data-idx]');
    if (!tr) return;
    const item = chState.model.tetraIds[Number(tr.dataset.idx)];
    if (!item) return;
    const f = e.target.dataset.cfield;
    if (f === 'ssi') item.ssi = Number(e.target.value);
    else if (f === 'name') item.name = e.target.value;
    else if (f === 'priority') item.priority = Number(e.target.value);
    else if (f === 'alarm') {
      item.mask = e.target.checked
        ? ((item.mask | TF_ALARM) >>> 0)
        : ((item.mask & ~TF_ALARM) >>> 0);
    }
    updateChannelCompileStatus();
  };
  els.tetraIdBody.addEventListener('input', onTetraChange);
  els.tetraIdBody.addEventListener('change', onTetraChange);
  els.tetraIdBody.addEventListener('click', (e) => {
    if (!e.target.closest('[data-cdel="tetraid"]')) return;
    const tr = e.target.closest('tr[data-idx]');
    if (!tr) return;
    chState.model.tetraIds.splice(Number(tr.dataset.idx), 1);
    renderContactTables();
  });

  // Channel Editor bottom actions
  els.btnChFlash.addEventListener('click', runChannelListFlash);

  els.btnChDownloadBin.addEventListener('click', () => {
    if (!chState.compiledBytes) return;
    downloadBytes(chState.compiledBytes, 'channels.bin', 'application/octet-stream');
  });

  els.btnChDownloadH.addEventListener('click', () => {
    if (!chState.compiledBytes) return;
    try {
      const text = exportChannelListHeader(buildNormalizedChannelModel());
      downloadBytes(text, 'channels.h', 'text/plain;charset=utf-8');
    } catch (err) {
      showResult(els.chResult, 'error', `<div class="result-title">Export Error</div><div>${escapeHtml(err.message)}</div>`);
    }
  });

  if (els.btnChExportCsv) {
    els.btnChExportCsv.addEventListener('click', () => {
      if (!chState.model || chState.model.channels.length === 0) return;
      const csv = exportChirpCsv(chState.model);
      downloadBytes(csv, `ultra62-channels-${todayDateStamp()}.csv`, 'text/csv;charset=utf-8');
    });
  }

  els.btnChUseInFlash.addEventListener('click', () => {
    if (!chState.compiledBytes) return;
    const copy = new Uint8Array(chState.compiledBytes);
    setFlashTabChannelsBinary('channels.bin', copy, 'from Channel Editor');
    els.channelsDetails.open = true;
    switchTab('flash', true);
    els.channelsDetails.scrollIntoView({ behavior: 'smooth', block: 'center' });
  });

  // --- Tab 3 Events (Live Monitor) ---
  initMonitorObjects();

  els.btnMonitorConnect.addEventListener('click', () => {
    if (monitor.connected) disconnectMonitor();
    else connectMonitor();
  });

  els.btnMonitorAudio.addEventListener('click', toggleMonitorAudio);
  if (els.btnMonitorRec) els.btnMonitorRec.addEventListener('click', toggleWavRecording);
  if (els.btnMonitorPng) els.btnMonitorPng.addEventListener('click', saveMonitorPng);

  els.monitorVolume.addEventListener('input', () => {
    const vol = Number(els.monitorVolume.value) / 100;
    monitor.audioPlayer.setVolume(vol);
  });

  els.btnMonitorRefresh.addEventListener('click', () => {
    if (!monitor.connected) return;
    monitor.client.requestScreen().catch((err) => setMonitorError(formatSerialError(err)));
  });

  els.monitorModeSwitcher.addEventListener('click', (e) => {
    const btn = e.target.closest('.mode-btn[data-mode-char]');
    if (!btn || !monitor.connected) return;
    monitor.client.setMode(btn.dataset.modeChar).catch((err) => setMonitorError(formatSerialError(err)));
  });

  // WEB-07: Side toggle latch + pointerdown/pointerup >= 600 ms touch/pointer long-press
  const sideBtnEl = els.monitorKeypad.querySelector('.kp-btn[data-key="side"]');
  const setSideLatch = (on) => {
    monitor.sideLatched = Boolean(on);
    if (sideBtnEl) sideBtnEl.classList.toggle('latched', monitor.sideLatched);
  };

  const fireVirtualKey = (key, longPress) => {
    if (!monitor.connected) return;
    if (key === 'side' && !longPress) {
      if (monitor.sideLatched) {
        setSideLatch(false);
        monitor.client.pressKey('side', false).catch((err) => setMonitorError(formatSerialError(err)));
      } else {
        setSideLatch(true);
      }
      return;
    }
    const spec = monitor.sideLatched && key !== 'side' ? `side+${key}` : key;
    if (monitor.sideLatched) setSideLatch(false);
    monitor.client.pressKey(spec, longPress).catch((err) => setMonitorError(formatSerialError(err)));
  };

  let kpHoldTimer = null;
  let kpHoldFired = false;
  let kpHoldBtn = null;

  const cancelKpHold = () => {
    if (kpHoldTimer) {
      clearTimeout(kpHoldTimer);
      kpHoldTimer = null;
    }
    kpHoldBtn = null;
  };

  els.monitorKeypad.addEventListener('pointerdown', (e) => {
    const btn = e.target.closest('.kp-btn[data-key]');
    if (!btn || btn.disabled || !monitor.connected) return;
    cancelKpHold();
    kpHoldFired = false;
    kpHoldBtn = btn;
    kpHoldTimer = setTimeout(() => {
      kpHoldTimer = null;
      if (kpHoldBtn === btn && monitor.connected) {
        kpHoldFired = true;
        fireVirtualKey(btn.dataset.key, true);
      }
    }, 600);
  });

  els.monitorKeypad.addEventListener('pointerup', () => cancelKpHold());
  els.monitorKeypad.addEventListener('pointercancel', () => cancelKpHold());
  els.monitorKeypad.addEventListener('pointerleave', () => cancelKpHold());

  els.monitorKeypad.addEventListener('click', (e) => {
    const btn = e.target.closest('.kp-btn[data-key]');
    if (!btn || !monitor.connected) return;
    if (kpHoldFired) {
      kpHoldFired = false;
      return;
    }
    fireVirtualKey(btn.dataset.key, e.shiftKey);
  });

  // WEB-06: Live Radio Settings event delegation
  if (els.monitorSettingsBody) {
    const onSettingEdit = (e, immediate) => {
      const el = e.target.closest('[data-skey]');
      if (!el || !monitor.connected) return;
      const key = el.dataset.skey;
      const stype = el.dataset.stype;
      if (stype === 'check') {
        sendSettingDebounced(key, el.checked ? '1' : '0', true);
      } else if (stype === 'select') {
        sendSettingDebounced(key, el.value, true);
      } else if (stype === 'coord') {
        const deg = parseFloat(el.value);
        if (Number.isFinite(deg)) {
          sendSettingDebounced(key, String(Math.round(deg * 10000)), immediate);
        }
      } else if (stype === 'number') {
        const raw = el.value.trim();
        if (raw !== '' && /^-?\d+$/.test(raw)) {
          sendSettingDebounced(key, raw, immediate);
        }
      } else {
        sendSettingDebounced(key, el.value, immediate);
      }
    };
    els.monitorSettingsBody.addEventListener('input', (e) => onSettingEdit(e, false));
    els.monitorSettingsBody.addEventListener('change', (e) => onSettingEdit(e, true));
  }

  const setFeedFilter = (filter) => {
    monitor.filter = filter;
    els.btnFeedCalls.classList.toggle('active', filter === 'calls');
    els.btnFeedRaw.classList.toggle('active', filter === 'all');
    renderMonitorFeed();
  };
  els.btnFeedCalls.addEventListener('click', () => setFeedFilter('calls'));
  els.btnFeedRaw.addEventListener('click', () => setFeedFilter('all'));

  els.btnFeedClear.addEventListener('click', () => {
    monitor.feed = [];
    renderMonitorFeed();
  });

  els.btnFeedSave.addEventListener('click', () => {
    const items = monitor.filter === 'all'
      ? monitor.feed
      : monitor.feed.filter((item) => item.kind !== 'raw');
    const text = items
      .map((item) => `[${item.iso || item.time}] [${item.kind.toUpperCase()}] ${item.text}`)
      .join('\n');
    downloadBytes(text || 'No log entries recorded.\n', `ultra62-monitor-${todayDateStamp()}.txt`, 'text/plain;charset=utf-8');
  });

  if (els.btnFeedCsv) {
    els.btnFeedCsv.addEventListener('click', () => {
      const items = monitor.filter === 'all'
        ? monitor.feed
        : monitor.feed.filter((item) => item.kind !== 'raw');
      const lines = ['timestamp,kind,text'];
      for (const item of items) {
        lines.push([item.iso || item.time, item.kind, item.text].map(csvCell).join(','));
      }
      downloadBytes(`${lines.join('\r\n')}\r\n`, `ultra62-monitor-${todayDateStamp()}.csv`, 'text/csv;charset=utf-8');
    });
  }

  // Initial renders
  renderAllChannelEditor();
  updateVariantSelectionUI();
  updateMonitorControlsEnabled();
  updateActionButtons();
  loadManifest();
}

init();
