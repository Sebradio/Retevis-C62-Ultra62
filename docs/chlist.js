// Ultra 62 / Super62 channel list compiler, decompiler, and C header parser/exporter.
// 100% byte-compatible with Super62/scripts/chlist.py ("OCHL" v2 + "DMRC" v2 + "P25X" v1).
// Zero-dependency vanilla ES module.

export const OPMODE = Object.freeze({
  FM: 1,
  DMR: 2,
  M17: 3,
  TETRA: 4,
  NXDN: 5,
  P25: 7,
  YSF: 8,
  DSTAR: 9,
  POCSAG: 10,
  AM: 11,
  AUTO: 12,
  TETRAPOL: 13,
});

export const OPMODE_NAME = Object.freeze({
  1: "FM",
  2: "DMR",
  3: "M17",
  4: "TETRA",
  5: "NXDN",
  7: "P25",
  8: "YSF",
  9: "DSTAR",
  10: "POCSAG",
  11: "AM",
  12: "AUTO",
  13: "TETRAPOL",
});

// Exact 50 CTCSS tones in tenths of Hz (matching scripts/chlist.py & openrtx/src/core/cps.c).
export const CTCSS_TONES = Object.freeze([
  670, 693, 719, 744, 770, 797, 825, 854, 885, 915, 948, 974, 1000,
  1035, 1072, 1109, 1148, 1188, 1230, 1273, 1318, 1365, 1413, 1462,
  1514, 1567, 1598, 1622, 1655, 1679, 1713, 1738, 1773, 1799, 1835,
  1862, 1899, 1928, 1966, 1995, 2035, 2065, 2107, 2181, 2257, 2291,
  2336, 2418, 2503, 2541,
]);

// Exact 104 standard DCS codes as 3-digit octal strings (matching scripts/chlist.py).
export const DCS_CODES = Object.freeze([
  "023", "025", "026", "031", "032", "036", "043", "047", "051", "053", "054", "065",
  "071", "072", "073", "074", "114", "115", "116", "122", "125", "131",
  "132", "134", "143", "145", "152", "155", "156", "162", "165", "172",
  "174", "205", "212", "223", "225", "226", "243", "244", "245", "246",
  "251", "252", "255", "261", "263", "265", "266", "271", "274", "306",
  "311", "315", "325", "331", "332", "343", "346", "351", "356", "364",
  "365", "371", "411", "412", "413", "423", "431", "432", "445", "446",
  "452", "454", "455", "462", "464", "465", "466", "503", "506", "516",
  "523", "526", "532", "546", "565", "606", "612", "624", "627", "631",
  "632", "654", "662", "664", "703", "712", "723", "731", "732", "734",
  "743", "754",
]);

export const MAX_IMAGE_SIZE = 65536;
export const MAX_TETRA_FILTERS = 30;
export const TF_ALARM = 0x00000001;
export const TF_SAVE = 0x80000000;
export const TF_EVERY = 0x7FFFFFFE;
export const P25_ALLOW = 0x01;
export const P25_BLOCK = 0x02;
export const P25_SAVE = 0x04;
export const DMR_PRIVATE = 0x02000000;
export const DMR_BLOCK = 0x04000000;
export const DMR_PRIO_SHIFT = 27;
export const DMR_PRIO_MASK = 0x78000000;

const VERSION = 2;
const HEADER_SIZE = 32;
const DMR_VERSION = 2;
const DMR_HEADER_SIZE = 20;
const DMR_KEY_ID = 1;
const P25_VERSION = 1;
const P25_HEADER_SIZE = 20;

const BW_12_5 = 0;
const BW_25 = 1;
const BW_6_25 = 2;
const TONE_ON = 0x80;
const RX_DCS = 0x01;
const TX_DCS = 0x02;
const RX_DCS_INV = 0x04;
const TX_DCS_INV = 0x08;
const RX_ONLY_FLAG = 0x01;
const SCAN_SKIP_FLAG = 0x02;
const MAX_PRIORITY = 15;
const SSI_MASK = 0xFFFFFF;
const NXDN_NAME_FLAG = 0x01000000;
const DMR_FLAGS_MASK = (DMR_PRIVATE | DMR_BLOCK | DMR_PRIO_MASK) >>> 0;
const DMR_SORT_MASK = 0x01FFFFFF;
const P25_CH_SITE = 0x01;
const P25_NO_SITE = 0xFF;
const TX_WRAP_RE = /^\s*TX\s*\((.+)\)\s*$/;
const LCN_WRAP_RE = /^\s*LCN\s*\((.+)\)\s*$/;
const SYS_WRAP_RE = /^\s*SYS\s*\((.+)\)\s*$/;

const OPMODE_BY_MACRO = Object.freeze({
  OPMODE_FM: OPMODE.FM,
  OPMODE_DMR: OPMODE.DMR,
  OPMODE_M17: OPMODE.M17,
  OPMODE_TETRA: OPMODE.TETRA,
  OPMODE_NXDN: OPMODE.NXDN,
  OPMODE_P25: OPMODE.P25,
  OPMODE_YSF: OPMODE.YSF,
  OPMODE_DSTAR: OPMODE.DSTAR,
  OPMODE_POCSAG: OPMODE.POCSAG,
  OPMODE_AM: OPMODE.AM,
  OPMODE_AUTO: OPMODE.AUTO,
  OPMODE_TETRAPOL: OPMODE.TETRAPOL,
});

const MACROS = new Set([
  "CPS_CHANNEL", "FM_CHANNEL", "TETRA_FILTER", "TETRA_ID",
  "TETRA_LA", "TETRA_ID_RANGE", "DMR_ID", "DMR_CHANNEL",
  "NXDN_CHANNEL", "NXDN_ID", "P25_CHANNEL", "P25_SITE",
  "P25_TG", "P25_RID", "YSF_CHANNEL", "DSTAR_CHANNEL",
]);

const FORMAT_RE = /%(%|[0-]*\d{0,2}u|.?)/g;

// Precomputed IEEE 802.3 CRC-32 lookup table.
const CRC32_TABLE = new Uint32Array(256);
for (let i = 0; i < 256; i++) {
  let c = i;
  for (let b = 0; b < 8; b++) {
    c = (c & 1) ? (0xEDB88320 ^ (c >>> 1)) : (c >>> 1);
  }
  CRC32_TABLE[i] = c >>> 0;
}

/**
 * Compute IEEE 802.3 CRC-32 (matches Python zlib.crc32 & OpenRTX chlist_crc32).
 * @param {Uint8Array} bytes
 * @param {number} [offset=0]
 * @param {number} [length=bytes.length - offset]
 * @returns {number} unsigned 32-bit CRC
 */
export function crc32(bytes, offset = 0, length = bytes.length - offset) {
  let crc = 0xFFFFFFFF;
  const end = offset + length;
  for (let i = offset; i < end; i++) {
    crc = CRC32_TABLE[(crc ^ bytes[i]) & 0xFF] ^ (crc >>> 8);
  }
  return (crc ^ 0xFFFFFFFF) >>> 0;
}

function encodeAscii(str, context = "string") {
  const out = new Uint8Array(str.length);
  for (let i = 0; i < str.length; i++) {
    const code = str.charCodeAt(i);
    if (code > 0x7F) {
      throw new Error(`${context}: ${JSON.stringify(str)}: use ASCII characters only`);
    }
    out[i] = code;
  }
  return out;
}

function decodeAscii(bytes, start, end) {
  let s = "";
  for (let i = start; i < end; i++) {
    s += String.fromCharCode(bytes[i]);
  }
  return s;
}

function validateRangeFormat(fmt, context = "TETRA_ID_RANGE") {
  const matches = [];
  FORMAT_RE.lastIndex = 0;
  let m;
  while ((m = FORMAT_RE.exec(fmt)) !== null) {
    matches.push(m[1]);
  }
  const nonPercent = matches.filter((c) => c !== "%");
  const uCount = matches.filter((c) => c.endsWith("u")).length;
  if (nonPercent.length !== uCount || uCount !== 1) {
    throw new Error(`${context}: the name needs exactly one %u, e.g. "Run %u"`);
  }
}

function encodeToneValue(val, context = "tone") {
  if (val === null || val === undefined || val === "" || val === 0 || val === "0" || val === "-") {
    return { byte: 0, dcs: false, inv: false };
  }
  if (typeof val === "string") {
    const trimmed = val.trim();
    if (!trimmed || trimmed === "0" || trimmed === "-") {
      return { byte: 0, dcs: false, inv: false };
    }
    const dm = /^D([0-7]{3})([NIni]?)$/.exec(trimmed);
    if (dm) {
      const idx = DCS_CODES.indexOf(dm[1]);
      if (idx < 0) {
        throw new Error(`${context}: ${trimmed}: not a standard DCS code`);
      }
      return {
        byte: TONE_ON | idx,
        dcs: true,
        inv: dm[2].toUpperCase() === "I",
      };
    }
    // Accept either tenths of Hz ("1035") or Hz with decimal ("103.5").
    const tenths = trimmed.includes(".")
      ? Math.round(parseFloat(trimmed) * 10)
      : Number(trimmed);
    if (!Number.isFinite(tenths) || tenths === 0) {
      if (tenths === 0) return { byte: 0, dcs: false, inv: false };
      throw new Error(`${context}: ${trimmed}: invalid tone`);
    }
    const idx = CTCSS_TONES.indexOf(tenths);
    if (idx < 0) {
      let near = CTCSS_TONES[0];
      for (const t of CTCSS_TONES) {
        if (Math.abs(t - tenths) < Math.abs(near - tenths)) near = t;
      }
      throw new Error(
        `${context}: ${trimmed}: not a CTCSS tone (tenths of Hz; nearest ${Math.floor(near / 10)}.${near % 10} Hz is ${near})`,
      );
    }
    return { byte: TONE_ON | idx, dcs: false, inv: false };
  }
  if (typeof val === "number") {
    if (val === 0) return { byte: 0, dcs: false, inv: false };
    // Support tenths of Hz (e.g. 1035) or float Hz (e.g. 103.5).
    const tenths = CTCSS_TONES.includes(val) ? val : Math.round(val * 10);
    const idx = CTCSS_TONES.indexOf(tenths);
    if (idx < 0) {
      throw new Error(`${context}: ${val}: not a CTCSS tone`);
    }
    return { byte: TONE_ON | idx, dcs: false, inv: false };
  }
  throw new Error(`${context}: unsupported tone value`);
}

function decodeToneValue(byte, isDcs, isInv) {
  if (!(byte & TONE_ON)) return "";
  const idx = byte & 0x7F;
  if (isDcs) {
    if (idx >= DCS_CODES.length) return "";
    return `D${DCS_CODES[idx]}${isInv ? "I" : "N"}`;
  }
  if (idx >= CTCSS_TONES.length) return "";
  const c = CTCSS_TONES[idx];
  return `${Math.floor(c / 10)}.${c % 10}`;
}

function formatToneForHeader(val) {
  if (val === null || val === undefined || val === "" || val === 0 || val === "0" || val === "-") {
    return "0";
  }
  const t = encodeToneValue(val);
  if (!(t.byte & TONE_ON)) return "0";
  const idx = t.byte & 0x7F;
  if (t.dcs) {
    return `D${DCS_CODES[idx]}${t.inv ? "I" : "N"}`;
  }
  return String(CTCSS_TONES[idx]);
}

function parseHexKey5(hexStr, context = "DMR key") {
  const s = String(hexStr).trim();
  if (!/^[0-9A-Fa-f]{1,10}$/.test(s)) {
    throw new Error(`${context}: key ${JSON.stringify(s)}: 1 to 10 hex digits`);
  }
  const padded = s.padStart(10, "0");
  const out = new Uint8Array(5);
  for (let i = 0; i < 5; i++) {
    out[i] = parseInt(padded.slice(i * 2, i * 2 + 2), 16);
  }
  return out;
}

// ============================================================================
// String table builder (deduplicated, NUL-terminated, non-empty)
// ============================================================================

class StringTable {
  constructor() {
    this.offsets = new Map();
    this.chunks = [];
    this.length = 0;
  }

  ref(str, context = "string") {
    const existing = this.offsets.get(str);
    if (existing !== undefined) return existing;
    const bytes = encodeAscii(str, context);
    const off = this.length;
    this.offsets.set(str, off);
    const withNul = new Uint8Array(bytes.length + 1);
    withNul.set(bytes);
    withNul[bytes.length] = 0;
    this.chunks.push(withNul);
    this.length += withNul.length;
    return off;
  }

  toUint8Array() {
    if (this.length === 0) {
      return new Uint8Array([0]);
    }
    const out = new Uint8Array(this.length);
    let pos = 0;
    for (const c of this.chunks) {
      out.set(c, pos);
      pos += c.length;
    }
    return out;
  }
}

class ByteWriter {
  constructor(initialCap = 256) {
    this.buf = new Uint8Array(initialCap);
    this.view = new DataView(this.buf.buffer);
    this.len = 0;
  }

  ensure(extra) {
    if (this.len + extra <= this.buf.length) return;
    let next = this.buf.length;
    while (next < this.len + extra) next *= 2;
    const nb = new Uint8Array(next);
    nb.set(this.buf.subarray(0, this.len));
    this.buf = nb;
    this.view = new DataView(this.buf.buffer);
  }

  u8(v) {
    this.ensure(1);
    this.buf[this.len++] = v & 0xFF;
  }

  u16(v) {
    this.ensure(2);
    this.view.setUint16(this.len, v & 0xFFFF, true);
    this.len += 2;
  }

  u32(v) {
    this.ensure(4);
    this.view.setUint32(this.len, v >>> 0, true);
    this.len += 4;
  }

  bytes(arr) {
    this.ensure(arr.length);
    this.buf.set(arr, this.len);
    this.len += arr.length;
  }

  ascii(str) {
    this.ensure(str.length);
    for (let i = 0; i < str.length; i++) {
      this.buf[this.len++] = str.charCodeAt(i) & 0xFF;
    }
  }

  padTo4() {
    const pad = (4 - (this.len % 4)) % 4;
    if (pad > 0) {
      this.ensure(pad);
      this.buf.fill(0, this.len, this.len + pad);
      this.len += pad;
    }
  }

  toUint8Array() {
    return this.buf.slice(0, this.len);
  }
}

// ============================================================================
// Binary Compiler: compileChannelList(model) -> Uint8Array
// ============================================================================

function buildDmrcBlock(dmrContacts, nxdnContacts, keys) {
  const contactMap = new Map();
  for (const c of dmrContacts) {
    const id = Number(c.id);
    if (!Number.isInteger(id) || id < 1 || id >= 0x1000000) {
      throw new Error(`DMR ID ${c.id}: must be 1 to 16777215`);
    }
    if (contactMap.has(id)) {
      throw new Error(`DMR ID ${id} listed twice`);
    }
    const prio = Number(c.priority ?? 0);
    if (!Number.isInteger(prio) || prio < 0 || prio > MAX_PRIORITY) {
      throw new Error(`DMR ID ${id}: priority must be 0 to ${MAX_PRIORITY}`);
    }
    const flagsWord = (
      (c.private ? DMR_PRIVATE : 0)
      | (c.block ? DMR_BLOCK : 0)
      | (((prio & 0x0F) << DMR_PRIO_SHIFT) >>> 0)
    ) >>> 0;
    const word = ((id & SSI_MASK) | flagsWord) >>> 0;
    contactMap.set(id, { word, name: String(c.name ?? "") });
  }
  for (const c of nxdnContacts) {
    const id = Number(c.id);
    if (!Number.isInteger(id) || id < 1 || id > 0xFFFF) {
      throw new Error(`NXDN ID ${c.id}: must be 1 to 65535`);
    }
    const flagged = (id | NXDN_NAME_FLAG) >>> 0;
    if (contactMap.has(flagged)) {
      throw new Error(`NXDN ID ${id} listed twice`);
    }
    contactMap.set(flagged, { word: flagged, name: String(c.name ?? "") });
  }

  if (contactMap.size === 0 && keys.length === 0) {
    return null;
  }

  const sortedKeys = Array.from(contactMap.keys()).sort((a, b) => (a & DMR_SORT_MASK) - (b & DMR_SORT_MASK));
  const strtab = new StringTable();
  const body = new ByteWriter(sortedKeys.length * 8 + keys.length * 8);

  for (const sortKey of sortedKeys) {
    const entry = contactMap.get(sortKey);
    const nameOff = strtab.ref(entry.name, `contact ${sortKey & SSI_MASK}`);
    body.u32(entry.word);
    body.u32(nameOff);
  }
  for (const k of keys) {
    body.u16(k.channelIndex);
    body.u8(k.keyId ?? DMR_KEY_ID);
    body.bytes(k.keyBytes);
  }

  const bodyBytes = body.toUint8Array();
  const strBytes = strtab.toUint8Array();
  const rest = new Uint8Array(bodyBytes.length + strBytes.length);
  rest.set(bodyBytes, 0);
  rest.set(strBytes, bodyBytes.length);

  const out = new ByteWriter(DMR_HEADER_SIZE + rest.length);
  out.ascii("DMRC");
  out.u16(DMR_VERSION);
  out.u16(sortedKeys.length);
  out.u32(DMR_HEADER_SIZE + rest.length);
  out.u32(crc32(rest));
  out.u16(keys.length);
  out.u16(0);
  out.bytes(rest);
  return out.toUint8Array();
}

function buildP25xBlock(p25Tgs, p25Rids, p25Sites) {
  if (p25Tgs.length === 0 && p25Rids.length === 0 && p25Sites.length === 0) {
    return null;
  }
  if (p25Sites.length > 255) {
    throw new Error(`at most 255 P25 sites (got ${p25Sites.length})`);
  }

  const tgMap = new Map();
  for (const tg of p25Tgs) {
    const tgid = Number(tg.tgid);
    if (!Number.isInteger(tgid) || tgid < 1 || tgid > 0xFFFF) {
      throw new Error(`P25 TG ${tg.tgid}: must be 1 to 65535`);
    }
    const sysId = Number(tg.sysId ?? 0);
    if (!Number.isInteger(sysId) || sysId < 0 || sysId > 0xFFFF) {
      throw new Error(`P25 TG ${tgid}: SYS ID must be 0 to 0xFFFF`);
    }
    const compKey = `${tgid}:${sysId}`;
    if (tgMap.has(compKey)) {
      throw new Error(`P25 TG ${tgid}${sysId ? ` (SYS 0x${sysId.toString(16).toUpperCase()})` : ""} listed twice`);
    }
    const flags = typeof tg.flags === "number"
      ? (tg.flags & 0xFF)
      : ((tg.allow ? P25_ALLOW : 0) | (tg.block ? P25_BLOCK : 0) | (tg.save ? P25_SAVE : 0));
    if (flags & ~(P25_ALLOW | P25_BLOCK | P25_SAVE)) {
      throw new Error(`P25 TG ${tgid}: unknown flags 0x${flags.toString(16)}`);
    }
    const prio = Number(tg.priority ?? 0);
    if (!Number.isInteger(prio) || prio < 0 || prio > MAX_PRIORITY) {
      throw new Error(`P25 TG ${tgid}: priority must be 0 to ${MAX_PRIORITY}`);
    }
    tgMap.set(compKey, {
      tgid,
      alias: String(tg.alias ?? tg.name ?? ""),
      flags,
      prio,
      nac: Number(tg.nac ?? 0) & 0xFFFF,
      sysId: sysId & 0xFFFF,
    });
  }

  const ridMap = new Map();
  for (const r of p25Rids) {
    const rid = Number(r.rid);
    if (!Number.isInteger(rid) || rid < 1 || rid >= 0x1000000) {
      throw new Error(`P25 RID ${r.rid}: must be 1 to 16777215`);
    }
    if (ridMap.has(rid)) {
      throw new Error(`P25 RID ${rid} listed twice`);
    }
    ridMap.set(rid, String(r.name ?? ""));
  }

  const sortedTgs = Array.from(tgMap.values()).sort((a, b) => (a.tgid - b.tgid) || (a.sysId - b.sysId));
  const sortedRids = Array.from(ridMap.keys()).sort((a, b) => a - b);
  const strtab = new StringTable();
  const body = new ByteWriter(sortedTgs.length * 12 + sortedRids.length * 8 + p25Sites.length * 16);

  for (const tg of sortedTgs) {
    const nameOff = strtab.ref(tg.alias, `P25 TG ${tg.tgid}`);
    body.u16(tg.tgid);
    body.u8(tg.flags);
    body.u8(tg.prio);
    body.u32(nameOff);
    body.u16(tg.nac);
    body.u16(tg.sysId);
  }

  for (const rid of sortedRids) {
    const nameOff = strtab.ref(ridMap.get(rid), `P25 RID ${rid}`);
    body.u32(rid);
    body.u32(nameOff);
  }

  const allCcs = [];
  for (let i = 0; i < p25Sites.length; i++) {
    const site = p25Sites[i];
    const ccs = Array.isArray(site.ccs) ? site.ccs : [];
    if (ccs.length < 1 || ccs.length > 16) {
      throw new Error(`P25 site ${JSON.stringify(site.name)}: needs 1 to 16 control channel frequencies`);
    }
    for (const f of ccs) {
      if (!Number.isInteger(f) || f < 1 || f >= 0x100000000) {
        throw new Error(`P25 site ${JSON.stringify(site.name)}: bad frequency ${f}`);
      }
    }
    const nameOff = strtab.ref(String(site.name ?? ""), `P25 site ${i}`);
    body.u32(nameOff);
    body.u16(allCcs.length);
    body.u8(ccs.length);
    body.u8(0);
    for (const f of ccs) allCcs.push(f);
  }

  for (const freq of allCcs) {
    body.u32(freq);
  }

  const bodyBytes = body.toUint8Array();
  const strBytes = strtab.toUint8Array();
  const rest = new Uint8Array(bodyBytes.length + strBytes.length);
  rest.set(bodyBytes, 0);
  rest.set(strBytes, bodyBytes.length);

  const out = new ByteWriter(P25_HEADER_SIZE + rest.length);
  out.ascii("P25X");
  out.u16(P25_VERSION);
  out.u16(sortedTgs.length);
  out.u32(P25_HEADER_SIZE + rest.length);
  out.u32(crc32(rest));
  out.u16(sortedRids.length);
  out.u16(p25Sites.length);
  out.bytes(rest);
  return out.toUint8Array();
}

function buildZoneBlock(zones) {
  if (!zones || zones.length === 0) return null;
  const ZONE_HEADER_SIZE = 16;
  const ZONE_VERSION = 1;
  const strtab = new StringTable();
  const body = new ByteWriter(zones.length * 8 + 32);
  for (let i = 0; i < zones.length; i++) {
    const z = zones[i];
    const nameOff = strtab.ref(String(z.name ?? `Zone ${i + 1}`), `zone ${i + 1}`);
    body.u32(nameOff);
    body.u16(z.firstCh & 0xFFFF);
    body.u16(z.count & 0xFFFF);
  }
  const bodyBytes = body.toUint8Array();
  const strBytes = strtab.toUint8Array();
  const rest = new Uint8Array(bodyBytes.length + strBytes.length);
  rest.set(bodyBytes, 0);
  rest.set(strBytes, bodyBytes.length);

  const out = new ByteWriter(ZONE_HEADER_SIZE + rest.length);
  out.ascii("ZONE");
  out.u16(ZONE_VERSION);
  out.u16(zones.length);
  out.u32(ZONE_HEADER_SIZE + rest.length);
  out.u32(crc32(rest));
  out.bytes(rest);
  return out.toUint8Array();
}

/**
 * Compile a structured channel list model into an Ultra 62 channels.bin image.
 * @param {object} model
 * @returns {Uint8Array}
 */
export function compileChannelList(model) {
  const rawChannels = model?.channels ?? [];
  // Group channels by zone so each named zone forms a contiguous [firstCh, count) slice
  const hasZones = rawChannels.some((c) => String(c.zone ?? "").trim() !== "");
  let channels = rawChannels;
  const zones = [];
  if (hasZones) {
    const order = [];
    const byZone = new Map();
    const unzoned = [];
    for (const c of rawChannels) {
      const zn = String(c.zone ?? "").trim();
      if (!zn) {
        unzoned.push(c);
      } else {
        if (!byZone.has(zn)) {
          byZone.set(zn, []);
          order.push(zn);
        }
        byZone.get(zn).push(c);
      }
    }
    channels = [];
    for (const zn of order) {
      const list = byZone.get(zn);
      zones.push({ name: zn, firstCh: channels.length, count: list.length });
      channels.push(...list);
    }
    channels.push(...unzoned);
  }
  const dmrContacts = model?.dmrContacts ?? [];
  const nxdnContacts = model?.nxdnContacts ?? [];
  const p25Tgs = model?.p25Tgs ?? [];
  const p25Rids = model?.p25Rids ?? [];
  const p25Sites = (model?.p25Sites ?? []).map((s) => ({
    name: String(s.name ?? ""),
    ccs: Array.isArray(s.ccs) ? s.ccs.map(Number) : [],
  }));
  const tetraFilters = model?.tetraFilters ?? [];
  const tetraIds = model?.tetraIds ?? [];
  const tetraLas = model?.tetraLas ?? [];
  const tetraRanges = model?.tetraRanges ?? [];

  if (tetraFilters.length > MAX_TETRA_FILTERS) {
    throw new Error(`${tetraFilters.length} TETRA filters: at most ${MAX_TETRA_FILTERS}`);
  }

  const strtab = new StringTable();
  const body = new ByteWriter(channels.length * 20 + 256);
  const dmrKeys = [];

  for (let i = 0; i < channels.length; i++) {
    const ch = channels[i];
    const mode = typeof ch.mode === "string"
      ? (OPMODE[ch.mode.toUpperCase()] ?? OPMODE_BY_MACRO[ch.mode])
      : Number(ch.mode);
    if (!OPMODE_NAME[mode]) {
      throw new Error(`channel ${i + 1}: unknown mode ${ch.mode}`);
    }

    const name = String(ch.name ?? "");
    let rxHz = Number(ch.rxHz);
    if (!Number.isInteger(rxHz) || rxHz < 1 || rxHz >= 0x100000000) {
      throw new Error(`channel ${i + 1} (${name}): bad RX frequency ${ch.rxHz}`);
    }

    let txHz = ch.txHz !== undefined && ch.txHz !== null ? Number(ch.txHz) : rxHz;
    if (!Number.isInteger(txHz) || txHz < 0 || txHz >= 0x100000000) {
      throw new Error(`channel ${i + 1} (${name}): bad TX frequency ${ch.txHz}`);
    }
    const rxOnly = Boolean(ch.rxOnly) || (mode === OPMODE.FM && txHz === 0);
    if (txHz === 0) txHz = rxHz;

    let bwByte;
    if (ch.bw === 12500 || ch.bandwidth === BW_12_5) {
      bwByte = BW_12_5;
    } else if (ch.bw === 25000 || ch.bandwidth === BW_25) {
      bwByte = BW_25;
    } else if (ch.bw === 6250 || ch.bandwidth === BW_6_25) {
      bwByte = BW_6_25;
    } else if (ch.bw === undefined && ch.bandwidth === undefined) {
      bwByte = mode === OPMODE.FM || mode === OPMODE.M17 || mode === OPMODE.TETRA || mode === OPMODE.POCSAG ? BW_25 : BW_12_5;
    } else {
      throw new Error(`channel ${i + 1} (${name}): width must be 6250, 12500 or 25000`);
    }

    const flags = (rxOnly ? RX_ONLY_FLAG : 0) | (ch.scanSkip ? SCAN_SKIP_FLAG : 0);
    let rxt = 0;
    let txt = 0;
    let tflags = 0;
    let res = 0;
    let extra = 0;

    if (mode === OPMODE.FM) {
      const rxTone = encodeToneValue(ch.rxTone, `channel ${i + 1} RX tone`);
      const txTone = encodeToneValue(ch.txTone, `channel ${i + 1} TX tone`);
      rxt = rxTone.byte;
      txt = txTone.byte;
      tflags = (rxTone.dcs ? RX_DCS : 0)
        | (txTone.dcs ? TX_DCS : 0)
        | (rxTone.inv ? RX_DCS_INV : 0)
        | (txTone.inv ? TX_DCS_INV : 0);
    } else if (mode === OPMODE.DMR) {
      if (ch.dmrKey && String(ch.dmrKey).trim() !== "") {
        dmrKeys.push({
          channelIndex: i,
          keyId: ch.dmrKeyId ?? DMR_KEY_ID,
          keyBytes: parseHexKey5(ch.dmrKey, `channel ${i + 1} (${name})`),
        });
      }
      const dmrTg = Number(ch.dmrTg ?? 0);
      if (!Number.isInteger(dmrTg) || dmrTg < 0 || dmrTg > 0xFFFFFF) {
        throw new Error(`channel ${i + 1} (${name}): DMR TG ${ch.dmrTg}: 0 to 16777215`);
      }
      let ccEnc = 0;
      if (ch.dmrCc !== null && ch.dmrCc !== undefined && ch.dmrCc !== "" && Number(ch.dmrCc) !== -1) {
        const cc = Number(ch.dmrCc);
        if (!Number.isInteger(cc) || cc < 0 || cc > 15) {
          throw new Error(`channel ${i + 1} (${name}): DMR CC ${ch.dmrCc}: 0 to 15`);
        }
        ccEnc = cc + 1;
      }
      const tsEnc = Number(ch.dmrTs ?? 0);
      if (!Number.isInteger(tsEnc) || tsEnc < 0 || tsEnc > 2) {
        throw new Error(`channel ${i + 1} (${name}): DMR TS ${ch.dmrTs}: 0, 1, or 2`);
      }
      rxt = dmrTg & 0xFF;
      txt = (dmrTg >>> 8) & 0xFF;
      tflags = (dmrTg >>> 16) & 0xFF;
      res = (ccEnc & 0x1F) | ((tsEnc & 0x03) << 5) | (ch.dmrPrivate ? 0x80 : 0);
      const bpKey = Number(ch.dmrBpKey ?? 0);
      if (!Number.isInteger(bpKey) || bpKey < 0 || bpKey > 255) {
        throw new Error(`channel ${i + 1} (${name}): DMR BP Key ${ch.dmrBpKey}: 0 to 255`);
      }
      extra = bpKey & 0xFF;
    } else if (mode === OPMODE.NXDN) {
      let ranEnc = 0;
      if (ch.nxdnRan !== null && ch.nxdnRan !== undefined && ch.nxdnRan !== "" && Number(ch.nxdnRan) !== -1) {
        const ran = Number(ch.nxdnRan);
        if (!Number.isInteger(ran) || ran < 0 || ran > 63) {
          throw new Error(`channel ${i + 1} (${name}): NXDN RAN ${ch.nxdnRan}: 0 to 63`);
        }
        ranEnc = ran + 1;
      }
      const nxdnTg = Number(ch.nxdnTg ?? 0);
      if (!Number.isInteger(nxdnTg) || nxdnTg < 0 || nxdnTg > 0xFFFF) {
        throw new Error(`channel ${i + 1} (${name}): NXDN TG ${ch.nxdnTg}: 0 to 65535`);
      }
      const nxdnLcn = Number(ch.nxdnLcn ?? 0);
      if (!Number.isInteger(nxdnLcn) || nxdnLcn < 0 || nxdnLcn > 0xFFFF) {
        throw new Error(`channel ${i + 1} (${name}): NXDN LCN ${ch.nxdnLcn}: 0 to 65535`);
      }
      rxt = ranEnc;
      txt = nxdnTg & 0xFF;
      tflags = (nxdnTg >>> 8) & 0xFF;
      res = nxdnLcn & 0xFF;
      extra = (nxdnLcn >>> 8) & 0xFF;
    } else if (mode === OPMODE.P25) {
      if (ch.p25Site) {
        let siteIdx = ch.siteIndex;
        if (siteIdx === null || siteIdx === undefined) {
          const ccs = Array.isArray(ch.siteCcs) && ch.siteCcs.length > 0 ? ch.siteCcs.map(Number) : [rxHz];
          siteIdx = p25Sites.length;
          p25Sites.push({ name, ccs });
        }
        if (!Number.isInteger(siteIdx) || siteIdx < 0 || siteIdx >= p25Sites.length || siteIdx >= 255) {
          throw new Error(`channel ${i + 1} (${name}): invalid P25 site index ${siteIdx}`);
        }
        rxHz = p25Sites[siteIdx].ccs[0];
        txHz = rxHz;
        tflags = P25_CH_SITE;
        res = siteIdx;
      } else {
        res = P25_NO_SITE;
        if (ch.nac !== null && ch.nac !== undefined && ch.nac !== "") {
          const nac = Number(ch.nac);
          if (!Number.isInteger(nac) || nac < 0 || nac > 0xFFF) {
            throw new Error(`channel ${i + 1} (${name}): P25 NAC ${ch.nac}: 0 to 0xFFF`);
          }
          const rxNac = nac + 1;
          rxt = rxNac & 0xFF;
          txt = (rxNac >> 8) & 0xFF;
        }
      }
    } else if (mode === OPMODE.YSF) {
      const dgId = Number(ch.dgId ?? 0);
      if (!Number.isInteger(dgId) || dgId < 0 || dgId > 99) {
        throw new Error(`channel ${i + 1} (${name}): YSF DG-ID ${ch.dgId}: 0 to 99`);
      }
      const txDgId = Number(ch.txDgId ?? 0);
      if (!Number.isInteger(txDgId) || txDgId < 0 || txDgId > 100) {
        throw new Error(`channel ${i + 1} (${name}): YSF TX DG-ID ${ch.txDgId}: 0 (settings) or 1..100`);
      }
      rxt = dgId;
      txt = txDgId;
    }

    const nameOff = strtab.ref(name, `channel ${i + 1}`);
    body.u32(rxHz);
    body.u32(txHz);
    body.u32(nameOff);
    body.u8(mode);
    body.u8(bwByte);
    body.u8(flags);
    body.u8(rxt);
    body.u8(txt);
    body.u8(tflags);
    body.u8(res);
    body.u8(extra);
  }

  for (let i = 0; i < tetraFilters.length; i++) {
    const f = tetraFilters[i];
    const name = typeof f === "string" ? f : String(f.name ?? "");
    body.u32(strtab.ref(name, `TETRA filter ${i + 1}`));
  }

  for (let i = 0; i < tetraIds.length; i++) {
    const item = tetraIds[i];
    const ssiVal = Number(item.ssi);
    const prio = Number(item.priority ?? 0);
    if (!Number.isInteger(ssiVal) || ssiVal < 0 || ssiVal > SSI_MASK) {
      throw new Error(`TETRA ID ${item.ssi}: SSI must be 0 to ${SSI_MASK}`);
    }
    if (!Number.isInteger(prio) || prio < 0 || prio > MAX_PRIORITY) {
      throw new Error(`TETRA ID ${ssiVal}: priority must be 0 to ${MAX_PRIORITY}`);
    }
    const packedSsi = (ssiVal | ((prio & 0xFF) << 24)) >>> 0;
    const nameOff = strtab.ref(String(item.name ?? ""), `TETRA ID ${ssiVal}`);
    body.u32(packedSsi);
    body.u32(nameOff);
    body.u32((Number(item.mask ?? 0)) >>> 0);
  }

  for (let i = 0; i < tetraLas.length; i++) {
    const item = tetraLas[i];
    const la = Number(item.la) & 0xFFFF;
    const nameOff = strtab.ref(String(item.name ?? ""), `TETRA LA ${la}`);
    body.u16(la);
    body.u16(0);
    body.u32(nameOff);
  }

  for (let i = 0; i < tetraRanges.length; i++) {
    const r = tetraRanges[i];
    const first = Number(r.first);
    const last = Number(r.last);
    const prio = Number(r.priority ?? 0);
    const fmt = String(r.format ?? "");
    if (!Number.isInteger(first) || first < 0 || first > SSI_MASK) {
      throw new Error(`TETRA range ${i + 1}: first SSI must be 0 to ${SSI_MASK}`);
    }
    if (!Number.isInteger(last) || last < 0 || last > SSI_MASK) {
      throw new Error(`TETRA range ${i + 1}: last SSI must be 0 to ${SSI_MASK}`);
    }
    if (!Number.isInteger(prio) || prio < 0 || prio > MAX_PRIORITY) {
      throw new Error(`TETRA range ${i + 1}: priority must be 0 to ${MAX_PRIORITY}`);
    }
    validateRangeFormat(fmt, `TETRA range ${i + 1}`);
    const packedFirst = (first | ((prio & 0xFF) << 24)) >>> 0;
    const fmtOff = strtab.ref(fmt, `TETRA range ${i + 1}`);
    body.u32(packedFirst);
    body.u32(last >>> 0);
    body.u32(fmtOff);
    body.u32(Number(r.base ?? 0) >>> 0);
    body.u32(Number(r.mask ?? 0) >>> 0);
  }

  const bodyBytes = body.toUint8Array();
  const strBytes = strtab.toUint8Array();
  const strAt = HEADER_SIZE + bodyBytes.length;
  const rest = new Uint8Array(bodyBytes.length + strBytes.length);
  rest.set(bodyBytes, 0);
  rest.set(strBytes, bodyBytes.length);
  const ochlSize = HEADER_SIZE + rest.length;

  const image = new ByteWriter(ochlSize + 256);
  image.ascii("OCHL");
  image.u16(VERSION);
  image.u16(HEADER_SIZE);
  image.u32(ochlSize);
  image.u32(crc32(rest));
  image.u16(channels.length);
  image.u16(tetraFilters.length);
  image.u16(tetraIds.length);
  image.u16(tetraLas.length);
  image.u16(tetraRanges.length);
  image.u16(0);
  image.u32(strAt);
  image.bytes(rest);

  const dmrc = buildDmrcBlock(dmrContacts, nxdnContacts, dmrKeys);
  if (dmrc) {
    image.padTo4();
    image.bytes(dmrc);
  }

  const p25x = buildP25xBlock(p25Tgs, p25Rids, p25Sites);
  if (p25x) {
    image.padTo4();
    image.bytes(p25x);
  }

  const zoneBlk = buildZoneBlock(zones);
  if (zoneBlk) {
    image.padTo4();
    image.bytes(zoneBlk);
  }

  const result = image.toUint8Array();
  if (result.length > MAX_IMAGE_SIZE) {
    throw new Error(`image of ${result.length} bytes: at most ${MAX_IMAGE_SIZE}`);
  }
  return result;
}

// ============================================================================
// Binary Decompiler: parseChannelListBin(bytes) -> model
// ============================================================================

function readCString(bytes, base, offset, limit) {
  const start = base + offset;
  if (start < base || start >= limit) {
    throw new Error(`string offset ${offset} out of bounds`);
  }
  let end = start;
  while (end < limit && bytes[end] !== 0) end++;
  if (end >= limit) {
    throw new Error(`unterminated string at offset ${offset}`);
  }
  return decodeAscii(bytes, start, end);
}

/**
 * Parse a compiled Ultra 62 channels.bin image into the structured model.
 * @param {Uint8Array|ArrayBuffer} input
 * @returns {object}
 */
export function parseChannelListBin(input) {
  const data = input instanceof Uint8Array ? input : new Uint8Array(input);
  if (data.length < HEADER_SIZE || decodeAscii(data, 0, 4) !== "OCHL") {
    throw new Error("not a channel list image (no OCHL at the start)");
  }
  const view = new DataView(data.buffer, data.byteOffset, data.byteLength);
  const ver = view.getUint16(4, true);
  const hsize = view.getUint16(6, true);
  const size = view.getUint32(8, true);
  const crc = view.getUint32(12, true);
  const nc = view.getUint16(16, true);
  const nf = view.getUint16(18, true);
  const ni = view.getUint16(20, true);
  const nl = view.getUint16(22, true);
  const nr = view.getUint16(24, true);
  const strAt = view.getUint32(28, true);

  if ((ver !== 1 && ver !== 2) || hsize !== HEADER_SIZE) {
    throw new Error(`unsupported OCHL version ${ver} or header size ${hsize}`);
  }
  if (size < HEADER_SIZE || size > data.length) {
    throw new Error(`bad OCHL image size ${size} (buffer ${data.length})`);
  }
  const expectedBodyEnd = HEADER_SIZE + nc * 20 + nf * 4 + ni * 12 + nl * 8 + nr * 20;
  if (strAt !== expectedBodyEnd || strAt >= size || data[size - 1] !== 0) {
    throw new Error(`bad OCHL string table offset ${strAt}`);
  }
  const actualCrc = crc32(data, HEADER_SIZE, size - HEADER_SIZE);
  if (actualCrc !== crc) {
    throw new Error(`bad OCHL CRC (got 0x${actualCrc.toString(16)}, expected 0x${crc.toString(16)})`);
  }

  let at = HEADER_SIZE;
  const channels = [];
  for (let i = 0; i < nc; i++) {
    const rxHz = view.getUint32(at, true);
    const txHz = view.getUint32(at + 4, true);
    const nameOff = view.getUint32(at + 8, true);
    const mode = data[at + 12];
    const bwByteRaw = data[at + 13];
    const bw = bwByteRaw === BW_12_5 ? 12500 : (bwByteRaw === BW_6_25 ? 6250 : 25000);
    const flags = data[at + 14];
    const rxt = data[at + 15];
    const txt = data[at + 16];
    const tflags = data[at + 17];
    const res = data[at + 18];
    const extra = data[at + 19];
    at += 20;

    const ch = {
      name: readCString(data, strAt, nameOff, size),
      mode,
      rxHz,
      txHz,
      bw,
      rxOnly: Boolean(flags & RX_ONLY_FLAG),
      scanSkip: Boolean(flags & SCAN_SKIP_FLAG),
      rxTone: "",
      txTone: "",
      dmrKey: "",
      dmrBpKey: 0,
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
      dgId: 0,
      txDgId: 0,
    };

    if (mode === OPMODE.FM) {
      ch.rxTone = decodeToneValue(rxt, Boolean(tflags & RX_DCS), Boolean(tflags & RX_DCS_INV));
      ch.txTone = decodeToneValue(txt, Boolean(tflags & TX_DCS), Boolean(tflags & TX_DCS_INV));
    } else if (mode === OPMODE.DMR) {
      ch.dmrTg = (rxt | (txt << 8) | (tflags << 16)) >>> 0;
      const ccEnc = res & 0x1F;
      ch.dmrCc = ccEnc >= 1 && ccEnc <= 16 ? ccEnc - 1 : null;
      const tsEnc = (res >>> 5) & 0x03;
      ch.dmrTs = tsEnc >= 1 && tsEnc <= 2 ? tsEnc : 0;
      ch.dmrPrivate = Boolean(res & 0x80);
      ch.dmrBpKey = extra & 0xFF;
    } else if (mode === OPMODE.NXDN) {
      ch.nxdnRan = rxt >= 1 && rxt <= 64 ? rxt - 1 : null;
      ch.nxdnTg = (txt | (tflags << 8)) & 0xFFFF;
      ch.nxdnLcn = (res | (extra << 8)) & 0xFFFF;
    } else if (mode === OPMODE.P25) {
      if (tflags & P25_CH_SITE) {
        ch.p25Site = true;
        ch.siteIndex = res;
      } else {
        const rxNac = rxt | (txt << 8);
        ch.nac = rxNac ? rxNac - 1 : null;
      }
    } else if (mode === OPMODE.YSF) {
      ch.dgId = rxt <= 99 ? rxt : 0;
      ch.txDgId = txt <= 100 ? txt : 0;
    }

    channels.push(ch);
  }

  const tetraFilters = [];
  for (let i = 0; i < nf; i++) {
    const nameOff = view.getUint32(at, true);
    at += 4;
    const name = readCString(data, strAt, nameOff, size);
    tetraFilters.push({ id: makeFilterId(name, i, tetraFilters), name });
  }

  const tetraIds = [];
  for (let i = 0; i < ni; i++) {
    const packed = view.getUint32(at, true);
    const nameOff = view.getUint32(at + 4, true);
    const mask = view.getUint32(at + 8, true);
    at += 12;
    tetraIds.push({
      ssi: packed & SSI_MASK,
      name: readCString(data, strAt, nameOff, size),
      mask,
      priority: (packed >>> 24) & 0xFF,
    });
  }

  const tetraLas = [];
  for (let i = 0; i < nl; i++) {
    const la = view.getUint16(at, true);
    const nameOff = view.getUint32(at + 4, true);
    at += 8;
    tetraLas.push({
      la,
      name: readCString(data, strAt, nameOff, size),
    });
  }

  const tetraRanges = [];
  for (let i = 0; i < nr; i++) {
    const packedFirst = view.getUint32(at, true);
    const last = view.getUint32(at + 4, true);
    const fmtOff = view.getUint32(at + 8, true);
    const base = view.getUint32(at + 12, true);
    const mask = view.getUint32(at + 16, true);
    at += 20;
    tetraRanges.push({
      first: packedFirst & SSI_MASK,
      last,
      format: readCString(data, strAt, fmtOff, size),
      base,
      mask,
      priority: (packedFirst >>> 24) & 0xFF,
    });
  }

  const dmrContacts = [];
  const nxdnContacts = [];
  const p25Tgs = [];
  const p25Rids = [];
  const p25Sites = [];

  let ext = size + ((4 - (size % 4)) % 4);
  if (ext + DMR_HEADER_SIZE <= data.length && decodeAscii(data, ext, ext + 4) === "DMRC") {
    const dVer = view.getUint16(ext + 4, true);
    const nContacts = view.getUint16(ext + 6, true);
    const dSize = view.getUint32(ext + 8, true);
    const dCrc = view.getUint32(ext + 12, true);
    const nKeys = view.getUint16(ext + 16, true);
    if (dVer !== DMR_VERSION || dSize < DMR_HEADER_SIZE || ext + dSize > data.length) {
      throw new Error(`bad DMRC extension header (ver=${dVer}, size=${dSize})`);
    }
    const dActual = crc32(data, ext + DMR_HEADER_SIZE, dSize - DMR_HEADER_SIZE);
    if (dActual !== dCrc) {
      throw new Error(`bad DMRC CRC (got 0x${dActual.toString(16)}, expected 0x${dCrc.toString(16)})`);
    }
    const contactsBase = ext + DMR_HEADER_SIZE;
    const keysBase = contactsBase + nContacts * 8;
    const namesBase = keysBase + nKeys * 8;
    const extEnd = ext + dSize;
    if (namesBase >= extEnd || data[extEnd - 1] !== 0) {
      throw new Error(`bad DMRC table bounds (contacts=${nContacts}, keys=${nKeys}, size=${dSize})`);
    }

    for (let i = 0; i < nContacts; i++) {
      const ident = view.getUint32(contactsBase + i * 8, true);
      const nameOff = view.getUint32(contactsBase + i * 8 + 4, true);
      const name = readCString(data, namesBase, nameOff, extEnd);
      if (ident & NXDN_NAME_FLAG) {
        nxdnContacts.push({ id: ident & 0xFFFF, name });
      } else {
        dmrContacts.push({
          id: ident & SSI_MASK,
          name,
          private: Boolean(ident & DMR_PRIVATE),
          block: Boolean(ident & DMR_BLOCK),
          priority: (ident >>> DMR_PRIO_SHIFT) & 0x0F,
        });
      }
    }
    for (let i = 0; i < nKeys; i++) {
      const kOff = keysBase + i * 8;
      const chIdx = view.getUint16(kOff, true);
      const keyId = data[kOff + 2];
      let hex = "";
      for (let b = 0; b < 5; b++) {
        hex += data[kOff + 3 + b].toString(16).toUpperCase().padStart(2, "0");
      }
      if (chIdx < channels.length) {
        channels[chIdx].dmrKey = hex;
        channels[chIdx].dmrKeyId = keyId;
      }
    }
    ext += dSize + ((4 - (dSize % 4)) % 4);
  }

  if (ext + P25_HEADER_SIZE <= data.length && decodeAscii(data, ext, ext + 4) === "P25X") {
    const pVer = view.getUint16(ext + 4, true);
    const nTg = view.getUint16(ext + 6, true);
    const pSize = view.getUint32(ext + 8, true);
    const pCrc = view.getUint32(ext + 12, true);
    const nRid = view.getUint16(ext + 16, true);
    const nSite = view.getUint16(ext + 18, true);
    if (pVer !== P25_VERSION || pSize < P25_HEADER_SIZE || ext + pSize > data.length) {
      throw new Error(`bad P25X extension header (ver=${pVer}, size=${pSize})`);
    }
    const pActual = crc32(data, ext + P25_HEADER_SIZE, pSize - P25_HEADER_SIZE);
    if (pActual !== pCrc) {
      throw new Error(`bad P25X CRC (got 0x${pActual.toString(16)}, expected 0x${pCrc.toString(16)})`);
    }
    const tgsBase = ext + P25_HEADER_SIZE;
    const ridsBase = tgsBase + nTg * 12;
    const sitesBase = ridsBase + nRid * 8;
    const ccsBase = sitesBase + nSite * 8;
    const extEnd = ext + pSize;
    if (nSite > 255 || ccsBase > extEnd) {
      throw new Error(`bad P25X table bounds (tg=${nTg}, rid=${nRid}, site=${nSite}, size=${pSize})`);
    }
    let totalCcs = 0;
    for (let i = 0; i < nSite; i++) {
      const firstCc = view.getUint16(sitesBase + i * 8 + 4, true);
      const nCc = data[sitesBase + i * 8 + 6];
      if (firstCc + nCc > totalCcs) totalCcs = firstCc + nCc;
    }
    const pStrBase = ccsBase + totalCcs * 4;
    if (pStrBase >= extEnd || data[extEnd - 1] !== 0) {
      throw new Error(`bad P25X string table bounds (ccs=${totalCcs}, size=${pSize})`);
    }

    for (let i = 0; i < nTg; i++) {
      const o = tgsBase + i * 12;
      const tgid = view.getUint16(o, true);
      const tflags = data[o + 2];
      const priority = data[o + 3];
      const nameOff = view.getUint32(o + 4, true);
      const nac = view.getUint16(o + 8, true);
      const sysId = view.getUint16(o + 10, true);
      p25Tgs.push({
        tgid,
        alias: readCString(data, pStrBase, nameOff, extEnd),
        allow: Boolean(tflags & P25_ALLOW),
        block: Boolean(tflags & P25_BLOCK),
        save: Boolean(tflags & P25_SAVE),
        priority,
        nac,
        sysId,
      });
    }

    for (let i = 0; i < nRid; i++) {
      const o = ridsBase + i * 8;
      const rid = view.getUint32(o, true);
      const nameOff = view.getUint32(o + 4, true);
      p25Rids.push({
        rid,
        name: readCString(data, pStrBase, nameOff, extEnd),
      });
    }

    for (let i = 0; i < nSite; i++) {
      const o = sitesBase + i * 8;
      const nameOff = view.getUint32(o, true);
      const firstCc = view.getUint16(o + 4, true);
      const nCc = data[o + 6];
      const ccs = [];
      for (let j = 0; j < nCc; j++) {
        ccs.push(view.getUint32(ccsBase + (firstCc + j) * 4, true));
      }
      p25Sites.push({
        name: readCString(data, pStrBase, nameOff, extEnd),
        ccs,
      });
    }

    for (const ch of channels) {
      if (ch.mode === OPMODE.P25 && ch.p25Site && ch.siteIndex !== null && p25Sites[ch.siteIndex]) {
        ch.siteCcs = [...p25Sites[ch.siteIndex].ccs];
      }
    }
    ext = (extEnd + 3) & ~3;
  }

  if (ext + 16 <= data.length && decodeAscii(data, ext, ext + 4) === "ZONE") {
    const zVer = view.getUint16(ext + 4, true);
    const nZones = view.getUint16(ext + 6, true);
    const zSize = view.getUint32(ext + 8, true);
    const zCrc = view.getUint32(ext + 12, true);
    const zEnd = ext + zSize;
    if (zVer === 1 && zEnd <= data.length && zSize > 16) {
      const zActual = crc32(data.subarray(ext + 16, zEnd));
      if (zActual === zCrc) {
        const zRecsBase = ext + 16;
        const zStrBase = zRecsBase + nZones * 8;
        if (zStrBase < zEnd) {
          for (let i = 0; i < nZones; i++) {
            const o = zRecsBase + i * 8;
            const nameOff = view.getUint32(o, true);
            const firstCh = view.getUint16(o + 4, true);
            const count = view.getUint16(o + 6, true);
            const zName = readCString(data, zStrBase, nameOff, zEnd);
            for (let k = firstCh; k < firstCh + count && k < channels.length; k++) {
              channels[k].zone = zName;
            }
          }
        }
      }
    }
  }

  return {
    channels,
    dmrContacts,
    nxdnContacts,
    p25Tgs,
    p25Rids,
    p25Sites,
    tetraFilters,
    tetraIds,
    tetraLas,
    tetraRanges,
  };
}

function makeFilterId(name, index, existing) {
  let base = name.toUpperCase().replace(/[^A-Z0-9]+/g, "_").replace(/^_+|_+$/g, "");
  if (!base || /^[0-9]/.test(base)) base = `FILTER_${index + 1}`;
  let cand = base;
  let n = 2;
  const used = new Set(existing.map((f) => f.id));
  while (used.has(cand)) cand = `${base}_${n++}`;
  return cand;
}

// ============================================================================
// C Header Parser: parseChannelListHeader(text) -> model
// ============================================================================

function stripCommentsAndPreproc(text) {
  const out = [];
  let i = 0;
  const n = text.length;
  while (i < n) {
    const c = text[i];
    if (c === "\"") {
      let j = i + 1;
      while (j < n && text[j] !== "\"") {
        j += text[j] === "\\" ? 2 : 1;
      }
      out.push(text.slice(i, j + 1));
      i = j + 1;
    } else if (c === "/" && text[i + 1] === "*") {
      let j = text.indexOf("*/", i + 2);
      j = j < 0 ? n : j + 2;
      let newlines = 0;
      for (let k = i; k < j; k++) if (text[k] === "\n") newlines++;
      if (newlines > 0) out.push("\n".repeat(newlines));
      i = j;
    } else if (c === "/" && text[i + 1] === "/") {
      const j = text.indexOf("\n", i);
      i = j < 0 ? n : j;
    } else {
      out.push(c);
      i++;
    }
  }
  return out
    .join("")
    .split("\n")
    .map((line) => (line.trimStart().startsWith("#") ? "" : line))
    .join("\n");
}

function splitMacroArgs(s) {
  const args = [];
  let depth = 0;
  let cur = "";
  let i = 0;
  while (i < s.length) {
    const c = s[i];
    if (c === "\"") {
      let j = i + 1;
      while (j < s.length && s[j] !== "\"") {
        j += s[j] === "\\" ? 2 : 1;
      }
      cur += s.slice(i, j + 1);
      i = j + 1;
      continue;
    }
    if (c === "(") depth++;
    else if (c === ")") depth--;
    else if (c === "," && depth === 0) {
      args.push(cur.trim());
      cur = "";
      i++;
      continue;
    }
    cur += c;
    i++;
  }
  args.push(cur.trim());
  return args;
}

function scanEntries(rawText) {
  const text = stripCommentsAndPreproc(rawText);
  const items = [];
  let i = 0;
  const n = text.length;
  let line = 1;

  while (i < n) {
    const ch = text[i];
    if (ch === "\n") {
      line++;
      i++;
      continue;
    }
    if (/\s/.test(ch) || ch === ";") {
      i++;
      continue;
    }
    const startLine = line;
    const idMatch = /^[A-Za-z_]\w*/.exec(text.slice(i));
    if (!idMatch) {
      throw new Error(`line ${startLine}: unexpected ${JSON.stringify(ch)}`);
    }
    const name = idMatch[0];
    let j = i + name.length;
    while (j < n && /\s/.test(text[j])) {
      if (text[j] === "\n") line++;
      j++;
    }
    if (!MACROS.has(name) || j >= n || text[j] !== "(") {
      throw new Error(`line ${startLine}: unknown entry ${name}`);
    }
    let k = j + 1;
    let depth = 1;
    while (k < n && depth > 0) {
      const ck = text[k];
      if (ck === "\n") line++;
      if (ck === "\"") {
        k++;
        while (k < n && text[k] !== "\"") {
          if (text[k] === "\n") line++;
          if (text[k] === "\\") {
            if (text[k + 1] === "\n") line++;
            k += 2;
          } else {
            k++;
          }
        }
      } else if (ck === "(") {
        depth++;
      } else if (ck === ")") {
        depth--;
      }
      k++;
    }
    if (depth !== 0) {
      throw new Error(`line ${startLine}: ${name}( is not closed`);
    }
    items.push({ line: startLine, name, args: splitMacroArgs(text.slice(j + 1, k - 1)) });
    i = k;
  }
  return items;
}

function parseCStringArg(arg, line) {
  const parts = [];
  const litRe = /"((?:[^"\\]|\\.)*)"/g;
  let m;
  while ((m = litRe.exec(arg)) !== null) {
    parts.push(m[1]);
  }
  const leftover = arg.replace(/"(?:[^"\\]|\\.)*"/g, "").trim();
  if (parts.length === 0 || leftover.length > 0) {
    throw new Error(`line ${line}: expected a string, got ${arg}`);
  }
  const unescaped = parts.join("").replace(/\\(.)/g, (_, ch) => {
    if (ch === "n") return "\n";
    if (ch === "t") return "\t";
    return ch;
  });
  // Verify ASCII
  encodeAscii(unescaped, `line ${line}`);
  return unescaped;
}

const CONST_NAMES = new Map([
  ["OPMODE_FM", BigInt(OPMODE.FM)],
  ["OPMODE_DMR", BigInt(OPMODE.DMR)],
  ["OPMODE_M17", BigInt(OPMODE.M17)],
  ["OPMODE_TETRA", BigInt(OPMODE.TETRA)],
  ["OPMODE_NXDN", BigInt(OPMODE.NXDN)],
  ["OPMODE_P25", BigInt(OPMODE.P25)],
  ["OPMODE_YSF", BigInt(OPMODE.YSF)],
  ["OPMODE_DSTAR", BigInt(OPMODE.DSTAR)],
  ["TF_EVERY", BigInt(TF_EVERY)],
  ["TF_ALARM", BigInt(TF_ALARM)],
  ["TF_SAVE", BigInt(TF_SAVE)],
  ["P25_ALLOW", BigInt(P25_ALLOW)],
  ["P25_BLOCK", BigInt(P25_BLOCK)],
  ["P25_SAVE", BigInt(P25_SAVE)],
  ["DMR_PRIVATE", BigInt(DMR_PRIVATE)],
  ["DMR_BLOCK", BigInt(DMR_BLOCK)],
]);

function parseBigIntLiteral(tok) {
  const clean = tok.replace(/[uUlL]+$/, "");
  if (/^0[xX][0-9a-fA-F]+$/.test(clean)) return BigInt(clean);
  if (/^0[oO][0-7]+$/.test(clean)) return BigInt(clean);
  if (/^0[bB][01]+$/.test(clean)) return BigInt(clean);
  if (/^0[0-7]+$/.test(clean)) return BigInt(`0o${clean.slice(1)}`);
  if (/^\d+$/.test(clean)) return BigInt(clean);
  return null;
}

/**
 * Evaluate a safe C integer expression using BigInt (supports |, <<, +, -, *, (),
 * TF(id), TF_PRIORITY(n), P25_PRIORITY(n), and known constants).
 */
function evalNumberExpr(arg, line, filters = null) {
  let expr = arg.replace(/\b(?:TF|P25)_PRIORITY\s*\(\s*(\w+)\s*\)/g, (_, raw) => {
    const val = parseBigIntLiteral(raw);
    if (val === null || val < 1n || val > BigInt(MAX_PRIORITY)) {
      throw new Error(`line ${line}: TF_PRIORITY(${raw}): priority 1 to ${MAX_PRIORITY}`);
    }
    return String(val << 32n);
  });
  if (/\b(?:TF|P25)_PRIORITY\b/.test(expr)) {
    throw new Error(`line ${line}: priority needs a number, 1 to ${MAX_PRIORITY}`);
  }
  expr = expr.replace(/\bDMR_PRIO\s*\(\s*(\w+)\s*\)/g, (_, raw) => {
    const val = parseBigIntLiteral(raw);
    if (val === null || val < 0n || val > BigInt(MAX_PRIORITY)) {
      throw new Error(`line ${line}: DMR_PRIO(${raw}): priority 0 to ${MAX_PRIORITY}`);
    }
    return String((val & 0xFn) << BigInt(DMR_PRIO_SHIFT));
  });
  if (/\bDMR_PRIO\b/.test(expr)) {
    throw new Error(`line ${line}: DMR_PRIO needs a number, 0 to ${MAX_PRIORITY}`);
  }
  expr = expr.replace(/\bTF\s*\(\s*([A-Za-z_]\w*)\s*\)/g, (_, fid) => {
    if (!filters || !filters.has(fid)) {
      throw new Error(`line ${line}: unknown filter ${fid}`);
    }
    return String(1n << BigInt(filters.get(fid)));
  });

  // Tokenize
  const tokens = [];
  let i = 0;
  while (i < expr.length) {
    if (/\s/.test(expr[i])) {
      i++;
      continue;
    }
    if (expr[i] === "<" && expr[i + 1] === "<") {
      tokens.push({ t: "<<" });
      i += 2;
      continue;
    }
    if ("|+-*()".includes(expr[i])) {
      tokens.push({ t: expr[i] });
      i++;
      continue;
    }
    const numM = /^(?:0[xX][0-9a-fA-F]+|0[oO][0-7]+|0[bB][01]+|\d+)[uUlL]*/.exec(expr.slice(i));
    if (numM) {
      const v = parseBigIntLiteral(numM[0]);
      if (v === null) throw new Error(`line ${line}: cannot read ${arg}`);
      tokens.push({ t: "num", v });
      i += numM[0].length;
      continue;
    }
    const idM = /^[A-Za-z_]\w*/.exec(expr.slice(i));
    if (idM) {
      const v = CONST_NAMES.get(idM[0]);
      if (v === undefined) throw new Error(`line ${line}: cannot read ${arg}`);
      tokens.push({ t: "num", v });
      i += idM[0].length;
      continue;
    }
    throw new Error(`line ${line}: cannot read ${arg}`);
  }

  let pos = 0;
  const peek = () => tokens[pos];
  const next = () => tokens[pos++];

  function parseBitOr() {
    let left = parseShift();
    while (peek()?.t === "|") {
      next();
      left |= parseShift();
    }
    return left;
  }

  function parseShift() {
    let left = parseAdd();
    while (peek()?.t === "<<") {
      next();
      const rhs = parseAdd();
      if (rhs < 0n || rhs > 64n) throw new Error(`line ${line}: bad shift in ${arg}`);
      left <<= rhs;
    }
    return left;
  }

  function parseAdd() {
    let left = parseMul();
    while (peek()?.t === "+" || peek()?.t === "-") {
      const op = next().t;
      const rhs = parseMul();
      left = op === "+" ? left + rhs : left - rhs;
    }
    return left;
  }

  function parseMul() {
    let left = parsePrimary();
    while (peek()?.t === "*") {
      next();
      left *= parsePrimary();
    }
    return left;
  }

  function parsePrimary() {
    const tok = peek();
    if (!tok) throw new Error(`line ${line}: cannot read ${arg}`);
    if (tok.t === "-") {
      next();
      return -parsePrimary();
    }
    if (tok.t === "+") {
      next();
      return parsePrimary();
    }
    if (tok.t === "num") {
      next();
      return tok.v;
    }
    if (tok.t === "(") {
      next();
      const v = parseBitOr();
      if (peek()?.t !== ")") throw new Error(`line ${line}: cannot read ${arg}`);
      next();
      return v;
    }
    throw new Error(`line ${line}: cannot read ${arg}`);
  }

  const val = parseBitOr();
  if (pos !== tokens.length) {
    throw new Error(`line ${line}: cannot read ${arg}`);
  }
  return val;
}

function evalNum(arg, line, filters = null) {
  return Number(evalNumberExpr(arg, line, filters));
}

function parseToneArg(arg, line) {
  const dm = /^\s*D([0-7]{3})([NIni]?)\s*$/.exec(arg);
  if (dm) {
    const idx = DCS_CODES.indexOf(dm[1]);
    if (idx < 0) {
      throw new Error(`line ${line}: ${arg}: not a standard DCS code`);
    }
    return `D${dm[1]}${dm[2].toUpperCase() === "I" ? "I" : "N"}`;
  }
  const v = evalNum(arg, line);
  if (v === 0) return "";
  const idx = CTCSS_TONES.indexOf(v);
  if (idx < 0) {
    let near = CTCSS_TONES[0];
    for (const t of CTCSS_TONES) {
      if (Math.abs(t - v) < Math.abs(near - v)) near = t;
    }
    throw new Error(
      `line ${line}: ${arg}: not a CTCSS tone (tenths of Hz; nearest ${Math.floor(near / 10)}.${near % 10} Hz is ${near})`,
    );
  }
  return `${Math.floor(v / 10)}.${v % 10}`;
}

function parseSsiArg(arg, line) {
  const v = evalNum(arg, line);
  if (!Number.isInteger(v) || v < 0 || v > SSI_MASK) {
    throw new Error(`line ${line}: ${arg}: an SSI is 0 to ${SSI_MASK}`);
  }
  return v;
}

function parseTxFreqArg(arg, rxHz, line) {
  let s = String(arg ?? "").trim();
  const wm = TX_WRAP_RE.exec(s);
  if (wm) s = wm[1].trim();
  const val = evalNum(s, line);
  const tx = (s.startsWith("+") || s.startsWith("-")) ? (rxHz + val) : val;
  if (!Number.isInteger(tx) || tx < 1 || tx >= 0x100000000) {
    throw new Error(`line ${line}: bad TX frequency ${arg}`);
  }
  return tx;
}

function makeDefaultChannel(overrides) {
  return {
    name: "",
    mode: OPMODE.FM,
    rxHz: 146520000,
    txHz: 146520000,
    bw: 12500,
    rxOnly: true,
    rxTone: "",
    txTone: "",
    dmrKey: "",
    dmrKeyId: DMR_KEY_ID,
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
    dgId: 0,
    txDgId: 0,
    ...overrides,
  };
}

/**
 * Parse a C channel list header (.h) into the structured model.
 * @param {string} text
 * @returns {object}
 */
export function parseChannelListHeader(text) {
  const items = scanEntries(text);
  const channels = [];
  const dmrContacts = [];
  const nxdnContacts = [];
  const p25Tgs = [];
  const p25Rids = [];
  const p25Sites = [];
  const tetraFilters = [];
  const tetraIds = [];
  const tetraLas = [];
  const tetraRanges = [];

  const filterBitById = new Map();
  const seenDmr = new Set();
  const seenNxdn = new Set();
  const seenP25Tg = new Set();
  const seenP25Rid = new Set();

  // Pass 1: collect TETRA_FILTER declarations so TF() can reference any filter.
  for (const { line, name, args } of items) {
    if (name !== "TETRA_FILTER") continue;
    if (args.length !== 2) {
      throw new Error(`line ${line}: TETRA_FILTER(ID, "Name")`);
    }
    const fid = args[0];
    if (filterBitById.has(fid)) {
      throw new Error(`line ${line}: filter ${fid} twice`);
    }
    if (filterBitById.size === MAX_TETRA_FILTERS) {
      throw new Error(`line ${line}: at most ${MAX_TETRA_FILTERS} filters`);
    }
    filterBitById.set(fid, filterBitById.size + 1);
    tetraFilters.push({ id: fid, name: parseCStringArg(args[1], line) });
  }

  // Pass 2: process all entries in file order.
  for (const item of items) {
    const { line, name } = item;
    let args = item.args;

    if (name === "TETRA_FILTER") continue;

    if (name === "P25_CHANNEL") {
      let rxOnly = true;
      const pargs = args.slice();
      if (pargs.length >= 3
          && (pargs[pargs.length - 1].trim() === "TX"
              || pargs[pargs.length - 1].trim() === "RX_ONLY")) {
        rxOnly = pargs.pop().trim() !== "TX";
      }
      if (pargs.length < 2 || pargs.length > 4) {
        throw new Error(`line ${line}: P25_CHANNEL takes 2 to 4 arguments (plus optional TX/RX_ONLY)`);
      }
      const chName = parseCStringArg(pargs[0], line);
      const freq = evalNum(pargs[1], line);
      if (freq < 1 || freq >= 0x100000000) {
        throw new Error(`line ${line}: bad frequency ${pargs[1]}`);
      }
      let txHz = freq;
      let hasTx = false;
      let nac = null;
      let hasNac = false;
      for (let k = 2; k < pargs.length; k++) {
        const sArg = pargs[k].trim();
        if (TX_WRAP_RE.test(sArg) || sArg.startsWith("+") || sArg.startsWith("-")) {
          if (hasTx) throw new Error(`line ${line}: P25_CHANNEL TX specified twice`);
          txHz = parseTxFreqArg(sArg, freq, line);
          hasTx = true;
        } else {
          const val = evalNum(sArg, line);
          if (val > 0xFFF) {
            if (hasTx) throw new Error(`line ${line}: P25_CHANNEL TX specified twice`);
            if (val < 1 || val >= 0x100000000) {
              throw new Error(`line ${line}: bad TX frequency ${sArg}`);
            }
            txHz = val;
            hasTx = true;
          } else {
            if (hasNac) throw new Error(`line ${line}: P25_CHANNEL NAC specified twice`);
            if (val < 0 || val > 0xFFF) {
              throw new Error(`line ${line}: P25 NAC ${sArg}: 0 to 0xFFF`);
            }
            nac = val;
            hasNac = true;
          }
        }
      }
      channels.push(makeDefaultChannel({
        name: chName,
        mode: OPMODE.P25,
        rxHz: freq,
        txHz,
        bw: 12500,
        rxOnly,
        nac,
      }));
      continue;
    }

    if (name === "P25_SITE") {
      if (args.length < 2 || args.length > 17) {
        throw new Error(`line ${line}: P25_SITE needs a name and 1 to 16 control channel frequencies`);
      }
      if (p25Sites.length >= 255) {
        throw new Error(`line ${line}: at most 255 P25 sites`);
      }
      const sname = parseCStringArg(args[0], line);
      const ccs = [];
      for (let k = 1; k < args.length; k++) {
        const freq = evalNum(args[k], line);
        if (freq < 1 || freq >= 0x100000000) {
          throw new Error(`line ${line}: bad frequency ${args[k]}`);
        }
        ccs.push(freq);
      }
      const siteIdx = p25Sites.length;
      p25Sites.push({ name: sname, ccs });
      channels.push(makeDefaultChannel({
        name: sname,
        mode: OPMODE.P25,
        rxHz: ccs[0],
        txHz: ccs[0],
        bw: 12500,
        rxOnly: true,
        p25Site: true,
        siteIndex: siteIdx,
        siteCcs: [...ccs],
      }));
      continue;
    }

    if (name === "P25_TG") {
      if (args.length < 2 || args.length > 4) {
        throw new Error(`line ${line}: P25_TG takes 2 to 4 arguments`);
      }
      const tgid = evalNum(args[0], line);
      if (tgid < 1 || tgid > 0xFFFF) {
        throw new Error(`line ${line}: P25 TG ${args[0]}: 1 to 65535`);
      }
      const alias = parseCStringArg(args[1], line);
      let sysId = 0;
      const flagArgs = [];
      for (let k = 2; k < args.length; k++) {
        const sm = SYS_WRAP_RE.exec(args[k]);
        if (sm) {
          sysId = evalNum(sm[1], line);
          if (sysId < 0 || sysId > 0xFFFF) {
            throw new Error(`line ${line}: P25 SYS ${args[k]}: 0 to 0xFFFF`);
          }
        } else {
          flagArgs.push(args[k]);
        }
      }
      if (flagArgs.length > 1) {
        throw new Error(`line ${line}: P25_TG unexpected extra argument ${flagArgs[1]}`);
      }
      const tgKey = `${tgid}:${sysId}`;
      if (seenP25Tg.has(tgKey)) {
        throw new Error(`line ${line}: P25 TG ${tgid}${sysId ? ` (SYS 0x${sysId.toString(16).toUpperCase()})` : ""} twice`);
      }
      seenP25Tg.add(tgKey);
      const v = flagArgs.length === 1 ? evalNumberExpr(flagArgs[0], line) : 0n;
      const low32 = Number(v & 0xFFFFFFFFn);
      if (low32 & ~(P25_ALLOW | P25_BLOCK | P25_SAVE)) {
        throw new Error(`line ${line}: unknown P25_TG flags ${flagArgs[0]}`);
      }
      const tgFlags = low32 & 0xFF;
      const priority = Number((v >> 32n) & 0xFFn);
      p25Tgs.push({
        tgid,
        alias,
        allow: Boolean(tgFlags & P25_ALLOW),
        block: Boolean(tgFlags & P25_BLOCK),
        save: Boolean(tgFlags & P25_SAVE),
        priority,
        nac: 0,
        sysId,
      });
      continue;
    }

    if (name === "P25_RID") {
      if (args.length !== 2) {
        throw new Error(`line ${line}: P25_RID takes 2 arguments`);
      }
      const rid = evalNum(args[0], line);
      if (rid < 1 || rid >= 0x1000000) {
        throw new Error(`line ${line}: P25 RID ${args[0]}: 1 to 16777215`);
      }
      if (seenP25Rid.has(rid)) {
        throw new Error(`line ${line}: P25 RID ${rid} twice`);
      }
      seenP25Rid.add(rid);
      p25Rids.push({ rid, name: parseCStringArg(args[1], line) });
      continue;
    }

    if (name === "YSF_CHANNEL") {
      let rxOnly = true;
      const yargs = args.slice();
      if (yargs.length >= 3
          && (yargs[yargs.length - 1].trim() === "TX"
              || yargs[yargs.length - 1].trim() === "RX_ONLY")) {
        rxOnly = yargs.pop().trim() !== "TX";
      }
      if (yargs.length < 2 || yargs.length > 5) {
        throw new Error(`line ${line}: YSF_CHANNEL takes 2 to 5 arguments (plus optional TX/RX_ONLY)`);
      }
      const chName = parseCStringArg(yargs[0], line);
      const freq = evalNum(yargs[1], line);
      if (freq < 1 || freq >= 0x100000000) {
        throw new Error(`line ${line}: bad frequency ${yargs[1]}`);
      }
      let txHz = freq;
      let restArgs = yargs.slice(2);
      if (restArgs.length > 0) {
        const s0 = restArgs[0].trim();
        if (TX_WRAP_RE.test(s0) || s0.startsWith("+") || s0.startsWith("-")) {
          txHz = parseTxFreqArg(s0, freq, line);
          restArgs = restArgs.slice(1);
        } else {
          const v0 = evalNum(s0, line);
          if (v0 >= 100000000) {
            if (v0 < 1 || v0 >= 0x100000000) {
              throw new Error(`line ${line}: bad TX frequency ${s0}`);
            }
            txHz = v0;
            restArgs = restArgs.slice(1);
          }
        }
      }
      if (restArgs.length > 2) {
        throw new Error(`line ${line}: YSF_CHANNEL has too many arguments`);
      }
      let dgId = 0;
      let txDgId = 0;
      if (restArgs.length >= 1) {
        dgId = evalNum(restArgs[0], line);
        if (dgId < 0 || dgId > 99) {
          throw new Error(`line ${line}: YSF DG-ID ${restArgs[0]}: 0 to 99`);
        }
      }
      if (restArgs.length >= 2) {
        txDgId = evalNum(restArgs[1], line);
        if (txDgId < 0 || txDgId > 100) {
          throw new Error(`line ${line}: YSF TX DG-ID ${restArgs[1]}: 0 (settings) or 1..100`);
        }
      }
      channels.push(makeDefaultChannel({
        name: chName,
        mode: OPMODE.YSF,
        rxHz: freq,
        txHz,
        bw: 12500,
        rxOnly,
        dgId,
        txDgId,
      }));
      continue;
    }

    if (name === "DSTAR_CHANNEL") {
      let rxOnly = false;
      const dargs = args.slice();
      if (dargs.length >= 3
          && (dargs[dargs.length - 1].trim() === "TX"
              || dargs[dargs.length - 1].trim() === "RX_ONLY")) {
        rxOnly = dargs.pop().trim() === "RX_ONLY";
      }
      if (dargs.length !== 2 && dargs.length !== 3) {
        throw new Error(`line ${line}: DSTAR_CHANNEL takes 2 or 3 arguments (plus optional TX/RX_ONLY)`);
      }
      const chName = parseCStringArg(dargs[0], line);
      const freq = evalNum(dargs[1], line);
      if (freq < 1 || freq >= 0x100000000) {
        throw new Error(`line ${line}: bad frequency ${dargs[1]}`);
      }
      let txHz = freq;
      if (dargs.length === 3) {
        txHz = parseTxFreqArg(dargs[2], freq, line);
      }
      channels.push(makeDefaultChannel({
        name: chName,
        mode: OPMODE.DSTAR,
        rxHz: freq,
        txHz,
        bw: 12500,
        rxOnly,
      }));
      continue;
    }

    if (name === "DMR_CHANNEL") {
      const dargs = args.slice();
      let txWord = null;
      let dmrPrivate = false;
      while (dargs.length > 3) {
        const tok = dargs[dargs.length - 1].trim();
        if (tok === "TX" || tok === "RX_ONLY") {
          txWord = dargs.pop().trim();
        } else if (tok === "PRIVATE" || tok === "DMR_PRIVATE") {
          dargs.pop();
          dmrPrivate = true;
        } else {
          break;
        }
      }
      if (dargs.length < 3 || dargs.length > 6) {
        throw new Error(`line ${line}: DMR_CHANNEL takes 3 to 6 arguments (plus optional PRIVATE, TX/RX_ONLY)`);
      }
      const chName = parseCStringArg(dargs[0], line);
      const freq = evalNum(dargs[1], line);
      if (freq < 1 || freq >= 0x100000000) {
        throw new Error(`line ${line}: bad frequency ${dargs[1]}`);
      }
      const key = parseCStringArg(dargs[2], line);
      let normKey = "";
      if (key) {
        const kb = parseHexKey5(key, `line ${line}`);
        normKey = Array.from(kb, (b) => b.toString(16).toUpperCase().padStart(2, "0")).join("");
      }
      let dmrTg = 0;
      let dmrCc = null;
      let dmrTs = 0;
      if (dargs.length >= 4) {
        dmrTg = evalNum(dargs[3], line);
        if (dmrTg < 0 || dmrTg > 0xFFFFFF) {
          throw new Error(`line ${line}: DMR TG ${dargs[3]}: 0 to 16777215`);
        }
      }
      if (dargs.length >= 5) {
        const cc = evalNum(dargs[4], line);
        if (cc === -1) {
          dmrCc = null;
        } else if (cc >= 0 && cc <= 15) {
          dmrCc = cc;
        } else {
          throw new Error(`line ${line}: DMR CC ${dargs[4]}: 0 to 15 (or -1 for settings)`);
        }
      }
      if (dargs.length >= 6) {
        dmrTs = evalNum(dargs[5], line);
        if (dmrTs < 0 || dmrTs > 2) {
          throw new Error(`line ${line}: DMR TS ${dargs[5]}: 0 (settings), 1, or 2`);
        }
      }
      channels.push(makeDefaultChannel({
        name: chName,
        mode: OPMODE.DMR,
        rxHz: freq,
        txHz: freq,
        bw: 12500,
        rxOnly: txWord === "RX_ONLY",
        dmrKey: normKey,
        dmrKeyId: DMR_KEY_ID,
        dmrTg,
        dmrCc,
        dmrTs,
        dmrPrivate,
      }));
      continue;
    }

    if (name === "NXDN_CHANNEL") {
      if (args.length < 2) {
        throw new Error(`line ${line}: NXDN_CHANNEL needs at least 2 arguments`);
      }
      let rxOnly = true;
      let nxdnLcn = 0;
      const posArgs = [args[0], args[1]];
      for (let k = 2; k < args.length; k++) {
        const sa = args[k].trim();
        const lm = LCN_WRAP_RE.exec(sa);
        if (sa === "TX" || sa === "RX_ONLY") {
          rxOnly = sa !== "TX";
        } else if (lm) {
          nxdnLcn = evalNum(lm[1], line);
          if (nxdnLcn < 0 || nxdnLcn > 0xFFFF) {
            throw new Error(`line ${line}: NXDN LCN ${args[k]}: 0 to 65535`);
          }
        } else {
          posArgs.push(args[k]);
        }
      }
      const chName = parseCStringArg(posArgs[0], line);
      const freq = evalNum(posArgs[1], line);
      if (freq < 1 || freq >= 0x100000000) {
        throw new Error(`line ${line}: bad frequency ${posArgs[1]}`);
      }
      let txHz = freq;
      let restArgs = posArgs.slice(2);
      if (restArgs.length > 0) {
        const s0 = restArgs[0].trim();
        if (TX_WRAP_RE.test(s0) || s0.startsWith("+") || s0.startsWith("-")) {
          txHz = parseTxFreqArg(s0, freq, line);
          restArgs = restArgs.slice(1);
        } else {
          const v0 = evalNum(s0, line);
          if (v0 >= 100000000) {
            if (v0 < 1 || v0 >= 0x100000000) {
              throw new Error(`line ${line}: bad TX frequency ${s0}`);
            }
            txHz = v0;
            restArgs = restArgs.slice(1);
          }
        }
      }
      if (restArgs.length > 2) {
        throw new Error(`line ${line}: NXDN_CHANNEL has too many arguments`);
      }
      let nxdnRan = null;
      let nxdnTg = 0;
      if (restArgs.length >= 1) {
        const ran = evalNum(restArgs[0], line);
        if (ran === -1) {
          nxdnRan = null;
        } else if (ran >= 0 && ran <= 63) {
          nxdnRan = ran;
        } else {
          throw new Error(`line ${line}: NXDN RAN ${restArgs[0]}: 0 to 63 (or -1 for settings)`);
        }
      }
      if (restArgs.length >= 2) {
        nxdnTg = evalNum(restArgs[1], line);
        if (nxdnTg < 0 || nxdnTg > 0xFFFF) {
          throw new Error(`line ${line}: NXDN TG ${restArgs[1]}: 0 to 65535`);
        }
      }
      channels.push(makeDefaultChannel({
        name: chName,
        mode: OPMODE.NXDN,
        rxHz: freq,
        txHz,
        bw: 12500,
        rxOnly,
        nxdnRan,
        nxdnTg,
        nxdnLcn,
      }));
      continue;
    }

    if (name === "DMR_ID") {
      if (args.length !== 2 && args.length !== 3) {
        throw new Error(`line ${line}: DMR_ID takes 2 or 3 arguments`);
      }
      const ident = evalNum(args[0], line);
      if (ident < 1 || ident >= 0x1000000) {
        throw new Error(`line ${line}: DMR ID ${args[0]}: 1 to 16777215`);
      }
      if (seenDmr.has(ident)) {
        throw new Error(`line ${line}: DMR ID ${ident} twice`);
      }
      seenDmr.add(ident);
      const dflagsBig = args.length === 3 ? evalNumberExpr(args[2], line) : 0n;
      const dflags = Number(dflagsBig & 0xFFFFFFFFn) >>> 0;
      if ((dflags & ~DMR_FLAGS_MASK) !== 0 || dflagsBig < 0n || dflagsBig > 0xFFFFFFFFn) {
        throw new Error(`line ${line}: unknown DMR_ID flags ${args[2]}`);
      }
      dmrContacts.push({
        id: ident,
        name: parseCStringArg(args[1], line),
        private: Boolean(dflags & DMR_PRIVATE),
        block: Boolean(dflags & DMR_BLOCK),
        priority: (dflags >>> DMR_PRIO_SHIFT) & 0x0F,
      });
      continue;
    }

    const wantMap = {
      CPS_CHANNEL: 3,
      FM_CHANNEL: 6,
      TETRA_ID: 3,
      TETRA_LA: 2,
      TETRA_ID_RANGE: 5,
      NXDN_ID: 2,
    };
    const want = wantMap[name];
    if (args.length !== want) {
      throw new Error(`line ${line}: ${name} takes ${want} arguments`);
    }

    if (name === "CPS_CHANNEL") {
      const chName = parseCStringArg(args[0], line);
      const freq = evalNum(args[1], line);
      const mode = evalNum(args[2], line);
      if (!OPMODE_NAME[mode]) {
        throw new Error(`line ${line}: unknown mode ${args[2]}`);
      }
      if (freq < 1 || freq >= 0x100000000) {
        throw new Error(`line ${line}: bad frequency ${args[1]}`);
      }
      channels.push(makeDefaultChannel({
        name: chName,
        mode,
        rxHz: freq,
        txHz: freq,
        bw: 25000,
        rxOnly: true,
      }));
    } else if (name === "FM_CHANNEL") {
      const chName = parseCStringArg(args[0], line);
      const rx = evalNum(args[1], line);
      const tx = evalNum(args[2], line);
      const width = evalNum(args[3], line);
      if (rx < 1 || rx >= 0x100000000) {
        throw new Error(`line ${line}: bad frequency ${args[1]}`);
      }
      if (tx < 0 || tx >= 0x100000000) {
        throw new Error(`line ${line}: bad frequency ${args[2]}`);
      }
      if (width !== 12500 && width !== 25000) {
        throw new Error(`line ${line}: width ${args[3]}: 12500 or 25000`);
      }
      const rxTone = parseToneArg(args[4], line);
      const txTone = parseToneArg(args[5], line);
      channels.push(makeDefaultChannel({
        name: chName,
        mode: OPMODE.FM,
        rxHz: rx,
        txHz: tx || rx,
        bw: width,
        rxOnly: tx === 0,
        rxTone,
        txTone,
      }));
    } else if (name === "TETRA_ID") {
      const ssiVal = parseSsiArg(args[0], line);
      const idName = parseCStringArg(args[1], line);
      const v = evalNumberExpr(args[2], line, filterBitById);
      tetraIds.push({
        ssi: ssiVal,
        name: idName,
        mask: Number(v & 0xFFFFFFFFn),
        priority: Number((v >> 32n) & 0xFFn),
      });
    } else if (name === "TETRA_LA") {
      tetraLas.push({
        la: evalNum(args[0], line) & 0xFFFF,
        name: parseCStringArg(args[1], line),
      });
    } else if (name === "TETRA_ID_RANGE") {
      const first = parseSsiArg(args[0], line);
      const last = parseSsiArg(args[1], line);
      const fmt = parseCStringArg(args[2], line);
      validateRangeFormat(fmt, `line ${line}`);
      const base = evalNum(args[3], line);
      const v = evalNumberExpr(args[4], line, filterBitById);
      tetraRanges.push({
        first,
        last,
        format: fmt,
        base,
        mask: Number(v & 0xFFFFFFFFn),
        priority: Number((v >> 32n) & 0xFFn),
      });
    } else if (name === "NXDN_ID") {
      const ident = evalNum(args[0], line);
      if (ident < 1 || ident > 0xFFFF) {
        throw new Error(`line ${line}: NXDN ID ${args[0]}: 1 to 65535`);
      }
      if (seenNxdn.has(ident)) {
        throw new Error(`line ${line}: NXDN ID ${ident} twice`);
      }
      seenNxdn.add(ident);
      nxdnContacts.push({ id: ident, name: parseCStringArg(args[1], line) });
    }
  }

  return {
    channels,
    dmrContacts,
    nxdnContacts,
    p25Tgs,
    p25Rids,
    p25Sites,
    tetraFilters,
    tetraIds,
    tetraLas,
    tetraRanges,
  };
}

// ============================================================================
// C Header Generator: exportChannelListHeader(model) -> string
// ============================================================================

function escapeCString(str) {
  return `"${String(str ?? "")
    .replace(/\\/g, "\\\\")
    .replace(/"/g, "\\\"")
    .replace(/\n/g, "\\n")
    .replace(/\t/g, "\\t")}"`;
}

function formatTetraMaskExpr(mask, priority, filterIds) {
  const m = (mask >>> 0);
  const parts = [];
  const allBits = (m & TF_EVERY) === TF_EVERY;
  if (allBits) {
    parts.push("TF_EVERY");
  } else {
    for (let i = 0; i < filterIds.length && i < MAX_TETRA_FILTERS; i++) {
      if ((m >>> (i + 1)) & 1) {
        parts.push(`TF(${filterIds[i]})`);
      }
    }
  }
  if (m & TF_ALARM) parts.push("TF_ALARM");
  if (m & TF_SAVE) parts.push("TF_SAVE");
  if (priority > 0) parts.push(`TF_PRIORITY(${priority})`);
  return parts.length > 0 ? parts.join(" | ") : "0";
}

function formatP25TgFlags(tg) {
  const parts = [];
  if (tg.allow) parts.push("P25_ALLOW");
  if (tg.block) parts.push("P25_BLOCK");
  if (tg.save) parts.push("P25_SAVE");
  if (tg.priority > 0) parts.push(`P25_PRIORITY(${tg.priority})`);
  return parts.join(" | ");
}

/**
 * Generate a clean, readable Ultra 62 C channel list header (.h).
 * @param {object} model
 * @returns {string}
 */
export function exportChannelListHeader(model) {
  const lines = [
    "/*",
    " * Ultra 62 Channel List",
    " * Generated by Ultra 62 Web Channel Editor (compatible with scripts/chlist.py)",
    " */",
    "",
  ];

  const channels = model?.channels ?? [];
  const p25Sites = model?.p25Sites ?? [];

  if (channels.length > 0) {
    lines.push("/* Channels */");
    for (const ch of channels) {
      const name = escapeCString(ch.name);
      const rx = ch.rxHz >>> 0;
      const mode = ch.mode;
      const bw = ch.bw === 12500 ? 12500 : 25000;

      if (mode === OPMODE.FM) {
        const tx = ch.rxOnly ? 0 : (ch.txHz >>> 0);
        const rxt = formatToneForHeader(ch.rxTone);
        const txt = formatToneForHeader(ch.txTone);
        lines.push(`FM_CHANNEL(${name}, ${rx}, ${tx}, ${bw}, ${rxt}, ${txt})`);
      } else if (mode === OPMODE.DMR) {
        const hasDmrExt = Boolean(ch.dmrTg || (ch.dmrCc !== null && ch.dmrCc !== undefined) || ch.dmrTs || ch.dmrPrivate);
        if (bw === 25000 && ch.rxOnly && !ch.dmrKey && !hasDmrExt) {
          lines.push(`CPS_CHANNEL(${name}, ${rx}, OPMODE_DMR)`);
        } else {
          const parts = [name, String(rx), escapeCString(ch.dmrKey ?? "")];
          if (ch.dmrTs) {
            parts.push(String(ch.dmrTg ?? 0));
            parts.push(ch.dmrCc !== null && ch.dmrCc !== undefined ? String(ch.dmrCc) : "-1");
            parts.push(String(ch.dmrTs));
          } else if (ch.dmrCc !== null && ch.dmrCc !== undefined) {
            parts.push(String(ch.dmrTg ?? 0));
            parts.push(String(ch.dmrCc));
          } else if (ch.dmrTg) {
            parts.push(String(ch.dmrTg));
          }
          if (ch.dmrPrivate) parts.push("PRIVATE");
          if (ch.rxOnly) parts.push("RX_ONLY");
          lines.push(`DMR_CHANNEL(${parts.join(", ")})`);
        }
      } else if (mode === OPMODE.NXDN) {
        const tx = (ch.txHz >>> 0) || rx;
        const hasNxdnExt = Boolean(tx !== rx || (ch.nxdnRan !== null && ch.nxdnRan !== undefined) || ch.nxdnTg || ch.nxdnLcn);
        if (bw === 25000 && ch.rxOnly && !hasNxdnExt) {
          lines.push(`CPS_CHANNEL(${name}, ${rx}, OPMODE_NXDN)`);
        } else {
          const parts = [name, String(rx)];
          if (tx !== rx) parts.push(String(tx));
          if (ch.nxdnTg) {
            parts.push(ch.nxdnRan !== null && ch.nxdnRan !== undefined ? String(ch.nxdnRan) : "-1");
            parts.push(String(ch.nxdnTg));
          } else if (ch.nxdnRan !== null && ch.nxdnRan !== undefined) {
            parts.push(String(ch.nxdnRan));
          }
          if (ch.nxdnLcn) parts.push(`LCN(${ch.nxdnLcn})`);
          if (!ch.rxOnly) parts.push("TX");
          lines.push(`NXDN_CHANNEL(${parts.join(", ")})`);
        }
      } else if (mode === OPMODE.P25) {
        const tx = (ch.txHz >>> 0) || rx;
        if (ch.p25Site) {
          const site = ch.siteIndex !== null && ch.siteIndex !== undefined ? p25Sites[ch.siteIndex] : null;
          const ccs = site?.ccs?.length ? site.ccs : (ch.siteCcs?.length ? ch.siteCcs : [rx]);
          lines.push(`P25_SITE(${name}, ${ccs.join(", ")})`);
        } else if (bw === 25000 && (ch.nac === null || ch.nac === undefined) && ch.rxOnly !== false && tx === rx) {
          lines.push(`CPS_CHANNEL(${name}, ${rx}, OPMODE_P25)`);
        } else {
          const parts = [name, String(rx)];
          if (tx !== rx) parts.push(`TX(${tx})`);
          if (ch.nac !== null && ch.nac !== undefined) {
            parts.push(`0x${Number(ch.nac).toString(16).toUpperCase().padStart(3, "0")}`);
          }
          if (ch.rxOnly === false) parts.push("TX");
          lines.push(`P25_CHANNEL(${parts.join(", ")})`);
        }
      } else if (mode === OPMODE.YSF) {
        const tx = (ch.txHz >>> 0) || rx;
        if (bw === 25000 && !ch.dgId && !ch.txDgId && ch.rxOnly !== false && tx === rx) {
          lines.push(`CPS_CHANNEL(${name}, ${rx}, OPMODE_YSF)`);
        } else {
          const parts = [name, String(rx)];
          if (tx !== rx) parts.push(String(tx));
          if (ch.txDgId) {
            parts.push(String(ch.dgId ?? 0));
            parts.push(String(ch.txDgId));
          } else if (ch.dgId) {
            parts.push(String(ch.dgId));
          }
          if (ch.rxOnly === false) parts.push("TX");
          lines.push(`YSF_CHANNEL(${parts.join(", ")})`);
        }
      } else if (mode === OPMODE.DSTAR) {
        const tx = (ch.txHz >>> 0) || rx;
        if (bw === 25000 && ch.rxOnly && tx === rx) {
          lines.push(`CPS_CHANNEL(${name}, ${rx}, OPMODE_DSTAR)`);
        } else {
          const parts = [name, String(rx)];
          if (tx !== rx) parts.push(String(tx));
          if (ch.rxOnly) parts.push("RX_ONLY");
          lines.push(`DSTAR_CHANNEL(${parts.join(", ")})`);
        }
      } else {
        const modeName = OPMODE_NAME[mode] ?? "FM";
        lines.push(`CPS_CHANNEL(${name}, ${rx}, OPMODE_${modeName})`);
      }
    }
    lines.push("");
  }

  const dmrContacts = model?.dmrContacts ?? [];
  if (dmrContacts.length > 0) {
    lines.push("/* DMR Contacts & Talkgroups */");
    for (const c of dmrContacts) {
      const fl = [];
      if (c.private) fl.push("DMR_PRIVATE");
      if (c.block) fl.push("DMR_BLOCK");
      if (c.priority > 0) fl.push(`DMR_PRIO(${c.priority})`);
      lines.push(
        fl.length > 0
          ? `DMR_ID(${c.id}, ${escapeCString(c.name)}, ${fl.join(" | ")})`
          : `DMR_ID(${c.id}, ${escapeCString(c.name)})`,
      );
    }
    lines.push("");
  }

  const nxdnContacts = model?.nxdnContacts ?? [];
  if (nxdnContacts.length > 0) {
    lines.push("/* NXDN Talkgroups & Units */");
    for (const c of nxdnContacts) {
      lines.push(`NXDN_ID(${c.id}, ${escapeCString(c.name)})`);
    }
    lines.push("");
  }

  const p25Tgs = model?.p25Tgs ?? [];
  const p25Rids = model?.p25Rids ?? [];
  if (p25Tgs.length > 0 || p25Rids.length > 0) {
    lines.push("/* P25 Talkgroups & Radio IDs */");
    for (const tg of p25Tgs) {
      const fl = formatP25TgFlags(tg);
      const sysPart = tg.sysId ? `SYS(0x${Number(tg.sysId).toString(16).toUpperCase().padStart(3, "0")})` : "";
      const extras = [fl, sysPart].filter(Boolean);
      lines.push(
        extras.length > 0
          ? `P25_TG(${tg.tgid}, ${escapeCString(tg.alias)}, ${extras.join(", ")})`
          : `P25_TG(${tg.tgid}, ${escapeCString(tg.alias)})`,
      );
    }
    for (const r of p25Rids) {
      lines.push(`P25_RID(${r.rid}, ${escapeCString(r.name)})`);
    }
    lines.push("");
  }

  const tetraFilters = model?.tetraFilters ?? [];
  const tetraIds = model?.tetraIds ?? [];
  const tetraRanges = model?.tetraRanges ?? [];
  const tetraLas = model?.tetraLas ?? [];
  const filterIds = [];

  if (tetraFilters.length > 0) {
    lines.push("/* TETRA Talkgroup Filters */");
    for (let i = 0; i < tetraFilters.length; i++) {
      const f = tetraFilters[i];
      const fid = f.id || makeFilterId(f.name, i, tetraFilters.slice(0, i));
      filterIds.push(fid);
      lines.push(`TETRA_FILTER(${fid}, ${escapeCString(f.name)})`);
    }
    lines.push("");
  }

  if (tetraIds.length > 0) {
    lines.push("/* TETRA Talkgroups & Radio SSIs */");
    for (const item of tetraIds) {
      const expr = formatTetraMaskExpr(item.mask ?? 0, item.priority ?? 0, filterIds);
      lines.push(`TETRA_ID(${item.ssi}, ${escapeCString(item.name)}, ${expr})`);
    }
    lines.push("");
  }

  if (tetraRanges.length > 0) {
    lines.push("/* TETRA Numbering Plan Ranges */");
    for (const r of tetraRanges) {
      const expr = formatTetraMaskExpr(r.mask ?? 0, r.priority ?? 0, filterIds);
      lines.push(
        `TETRA_ID_RANGE(${r.first}, ${r.last}, ${escapeCString(r.format)}, ${r.base}, ${expr})`,
      );
    }
    lines.push("");
  }

  if (tetraLas.length > 0) {
    lines.push("/* TETRA Location Areas */");
    for (const item of tetraLas) {
      lines.push(`TETRA_LA(${item.la}, ${escapeCString(item.name)})`);
    }
    lines.push("");
  }

  return lines.join("\n");
}

// ============================================================================
// Starter Template
// ============================================================================

export const SAMPLE_CHANNEL_LIST = Object.freeze({
  channels: [
    {
      name: "2m Calling",
      mode: OPMODE.FM,
      rxHz: 146520000,
      txHz: 146520000,
      bw: 25000,
      rxOnly: false,
      rxTone: "",
      txTone: "",
      dmrKey: "",
      nac: null,
      p25Site: false,
      siteIndex: null,
      dgId: 0,
    },
    {
      name: "70cm Rptr",
      mode: OPMODE.FM,
      rxHz: 443150000,
      txHz: 448150000,
      bw: 12500,
      rxOnly: false,
      rxTone: "103.5",
      txTone: "103.5",
      dmrKey: "",
      nac: null,
      p25Site: false,
      siteIndex: null,
      dgId: 0,
    },
    {
      name: "DMR Simplex",
      mode: OPMODE.DMR,
      rxHz: 441000000,
      txHz: 441000000,
      bw: 12500,
      rxOnly: false,
      rxTone: "",
      txTone: "",
      dmrKey: "",
      nac: null,
      p25Site: false,
      siteIndex: null,
      dgId: 0,
    },
    {
      name: "P25 Simplex",
      mode: OPMODE.P25,
      rxHz: 146580000,
      txHz: 146580000,
      bw: 12500,
      rxOnly: true,
      rxTone: "",
      txTone: "",
      dmrKey: "",
      nac: 0x293,
      p25Site: false,
      siteIndex: null,
      dgId: 0,
    },
    {
      name: "YSF Simplex",
      mode: OPMODE.YSF,
      rxHz: 446100000,
      txHz: 446100000,
      bw: 12500,
      rxOnly: true,
      rxTone: "",
      txTone: "",
      dmrKey: "",
      nac: null,
      p25Site: false,
      siteIndex: null,
      dgId: 0,
    },
    {
      name: "D-STAR Simp",
      mode: OPMODE.DSTAR,
      rxHz: 433612500,
      txHz: 433612500,
      bw: 12500,
      rxOnly: false,
      rxTone: "",
      txTone: "",
      dmrKey: "",
      nac: null,
      p25Site: false,
      siteIndex: null,
      dgId: 0,
    },
    {
      name: "TETRA Site 1",
      mode: OPMODE.TETRA,
      rxHz: 421012500,
      txHz: 421012500,
      bw: 25000,
      rxOnly: true,
      rxTone: "",
      txTone: "",
      dmrKey: "",
      nac: null,
      p25Site: false,
      siteIndex: null,
      dgId: 0,
    },
    {
      name: "M17 Simplex",
      mode: OPMODE.M17,
      rxHz: 433475000,
      txHz: 433475000,
      bw: 25000,
      rxOnly: true,
      rxTone: "",
      txTone: "",
      dmrKey: "",
      nac: null,
      p25Site: false,
      siteIndex: null,
      dgId: 0,
    },
  ],
  dmrContacts: [
    { id: 91, name: "Worldwide" },
    { id: 99, name: "Simplex" },
  ],
  nxdnContacts: [],
  p25Tgs: [
    { tgid: 1, alias: "Local Tac", allow: true, block: false, save: false, priority: 5, nac: 0, sysId: 0 },
  ],
  p25Rids: [],
  p25Sites: [],
  tetraFilters: [
    { id: "OPS", name: "Operations" },
  ],
  tetraIds: [
    { ssi: 1001, name: "Dispatch", mask: 0x02, priority: 5 },
    { ssi: 9999, name: "Emergency", mask: TF_EVERY | TF_ALARM, priority: 0 },
  ],
  tetraLas: [
    { la: 1, name: "Downtown" },
  ],
  tetraRanges: [],
});
