// Pure, Web-Crypto-only core of tamado-hw-collector.
// Shared by the Cloudflare Worker (src/index.ts) and Node.js unit tests (test/collector.test.mjs).

export const MAX_BODY_BYTES = 32 * 1024;
export const MAX_DESCRIPTOR_BYTES = 4096;
export const MAX_BT_UUIDS = 32;

const RE_APP_VERSION = /^[0-9]{1,2}\.[0-9]{1,2}\.[0-9]{1,3}(-[a-z0-9.]{1,16})?$/;
const RE_OS_BRANCH = /^(10|11)-[0-9A-Za-z]{2,8}$/;
const RE_HEX4 = /^[0-9a-f]{4}$/;
const RE_HEX4_OR_EMPTY = /^(|[0-9a-f]{4})$/;
const RE_BCD_MAJOR = /^(|[0-9a-f]{1,4})$/;
const RE_USAGE_HEX = /^(|0x[0-9a-f]{4})$/;
const RE_HEX_BYTES = /^([0-9a-f]{2}){0,4096}$/;
const RE_BT_UUID = /^(0x[0-9a-f]{4}|[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12})$/;

const ALLOWED_ROOT_KEYS = new Set(["schema_version", "app_version", "os", "gpu", "device"]);
const ALLOWED_OS_KEYS = new Set(["family", "branch", "arch"]);
const ALLOWED_GPU_KEYS = new Set(["pci_vendor", "pci_device"]);
const ALLOWED_DEVICE_KEYS = new Set([
  "transport",
  "vid",
  "pid",
  "bcd_device_major",
  "interface_num",
  "hid_usage_page",
  "hid_usage",
  "hid_report_descriptor_hex",
  "bt_service_uuids",
]);
const ALLOWED_TRANSPORTS = new Set(["usb", "bt_classic", "ble"]);
const ALLOWED_ARCHES = new Set(["x64", "arm64", "x86"]);

function isPlainObject(v) {
  return v !== null && typeof v === "object" && !Array.isArray(v);
}

function hasOnlyKeys(obj, allowed) {
  const keys = Object.keys(obj);
  if (keys.length !== allowed.size) return false;
  for (const k of keys) {
    if (!allowed.has(k)) return false;
  }
  return true;
}

/**
 * Strict allowlist validation matching report.schema.json (additionalProperties: false).
 * Returns { ok: true, report } or { ok: false, error }.
 */
export function validateReportPayload(raw) {
  if (!isPlainObject(raw) || !hasOnlyKeys(raw, ALLOWED_ROOT_KEYS)) {
    return { ok: false, error: "invalid_root_keys" };
  }
  if (raw.schema_version !== 1) {
    return { ok: false, error: "unsupported_schema_version" };
  }
  if (typeof raw.app_version !== "string" || !RE_APP_VERSION.test(raw.app_version)) {
    return { ok: false, error: "invalid_app_version" };
  }

  const os = raw.os;
  if (!isPlainObject(os) || !hasOnlyKeys(os, ALLOWED_OS_KEYS)) {
    return { ok: false, error: "invalid_os" };
  }
  if (os.family !== "windows" || typeof os.branch !== "string" || !RE_OS_BRANCH.test(os.branch)) {
    return { ok: false, error: "invalid_os_fields" };
  }
  if (typeof os.arch !== "string" || !ALLOWED_ARCHES.has(os.arch)) {
    return { ok: false, error: "invalid_os_arch" };
  }

  const gpu = raw.gpu;
  if (!isPlainObject(gpu) || !hasOnlyKeys(gpu, ALLOWED_GPU_KEYS)) {
    return { ok: false, error: "invalid_gpu" };
  }
  if (
    typeof gpu.pci_vendor !== "string" ||
    typeof gpu.pci_device !== "string" ||
    !RE_HEX4_OR_EMPTY.test(gpu.pci_vendor) ||
    !RE_HEX4_OR_EMPTY.test(gpu.pci_device)
  ) {
    return { ok: false, error: "invalid_gpu_fields" };
  }
  if ((gpu.pci_vendor === "") !== (gpu.pci_device === "")) {
    return { ok: false, error: "incomplete_gpu_pci" };
  }

  const dev = raw.device;
  if (!isPlainObject(dev) || !hasOnlyKeys(dev, ALLOWED_DEVICE_KEYS)) {
    return { ok: false, error: "invalid_device" };
  }
  if (typeof dev.transport !== "string" || !ALLOWED_TRANSPORTS.has(dev.transport)) {
    return { ok: false, error: "invalid_transport" };
  }
  if (typeof dev.vid !== "string" || !RE_HEX4.test(dev.vid)) {
    return { ok: false, error: "invalid_vid" };
  }
  if (typeof dev.pid !== "string" || !RE_HEX4.test(dev.pid)) {
    return { ok: false, error: "invalid_pid" };
  }
  if (typeof dev.bcd_device_major !== "string" || !RE_BCD_MAJOR.test(dev.bcd_device_major)) {
    return { ok: false, error: "invalid_bcd_device_major" };
  }
  if (
    typeof dev.interface_num !== "number" ||
    !Number.isInteger(dev.interface_num) ||
    dev.interface_num < -1 ||
    dev.interface_num > 255
  ) {
    return { ok: false, error: "invalid_interface_num" };
  }
  if (typeof dev.hid_usage_page !== "string" || !RE_USAGE_HEX.test(dev.hid_usage_page)) {
    return { ok: false, error: "invalid_hid_usage_page" };
  }
  if (typeof dev.hid_usage !== "string" || !RE_USAGE_HEX.test(dev.hid_usage)) {
    return { ok: false, error: "invalid_hid_usage" };
  }
  if (
    typeof dev.hid_report_descriptor_hex !== "string" ||
    dev.hid_report_descriptor_hex.length > MAX_DESCRIPTOR_BYTES * 2 ||
    !RE_HEX_BYTES.test(dev.hid_report_descriptor_hex)
  ) {
    return { ok: false, error: "invalid_hid_descriptor" };
  }
  if (!Array.isArray(dev.bt_service_uuids) || dev.bt_service_uuids.length > MAX_BT_UUIDS) {
    return { ok: false, error: "invalid_bt_uuids" };
  }
  const uniqueUuids = new Set();
  for (const u of dev.bt_service_uuids) {
    if (typeof u !== "string" || !RE_BT_UUID.test(u)) {
      return { ok: false, error: "invalid_bt_uuid_item" };
    }
    uniqueUuids.add(u);
  }
  const sortedUuids = Array.from(uniqueUuids).sort();

  return {
    ok: true,
    report: {
      schema_version: 1,
      app_version: raw.app_version,
      os: { family: "windows", branch: os.branch, arch: os.arch },
      gpu: { pci_vendor: gpu.pci_vendor, pci_device: gpu.pci_device },
      device: {
        transport: dev.transport,
        vid: dev.vid,
        pid: dev.pid,
        bcd_device_major: dev.bcd_device_major,
        interface_num: dev.interface_num,
        hid_usage_page: dev.hid_usage_page,
        hid_usage: dev.hid_usage,
        hid_report_descriptor_hex: dev.hid_report_descriptor_hex,
        bt_service_uuids: sortedUuids,
      },
    },
  };
}

export function bytesToHex(bytes) {
  let out = "";
  for (let i = 0; i < bytes.length; i++) {
    out += bytes[i].toString(16).padStart(2, "0");
  }
  return out;
}

export function hexToBytes(hex) {
  const out = new Uint8Array(hex.length / 2);
  for (let i = 0; i < out.length; i++) {
    out[i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16);
  }
  return out;
}

export async function sha256Bytes(data) {
  const bytes = typeof data === "string" ? new TextEncoder().encode(data) : data;
  const digest = await crypto.subtle.digest("SHA-256", bytes);
  return new Uint8Array(digest);
}

export async function sha256Hex(data) {
  return bytesToHex(await sha256Bytes(data));
}

export async function hmacSha256Hex(secret, message) {
  const enc = new TextEncoder();
  const key = await crypto.subtle.importKey(
    "raw",
    enc.encode(secret),
    { name: "HMAC", hash: "SHA-256" },
    false,
    ["sign"]
  );
  const sig = await crypto.subtle.sign("HMAC", key, enc.encode(message));
  return bytesToHex(new Uint8Array(sig));
}

export function constantTimeEqualHex(a, b) {
  if (typeof a !== "string" || typeof b !== "string" || a.length !== b.length) return false;
  let diff = 0;
  for (let i = 0; i < a.length; i++) {
    diff |= a.charCodeAt(i) ^ b.charCodeAt(i);
  }
  return diff === 0;
}

/**
 * Exact canonical signature shared with C++ (src/diag/HwReport.cpp):
 * v1|<transport>|<vid>|<pid>|<bcd_device_major>|<interface_num>|<hid_usage_page>|<hid_usage>|<hid_sha256>|<sorted_uuids_comma>|<os_branch>|<gpu_pci>
 */
export async function computeReportHashes(report) {
  const descHex = report.device.hid_report_descriptor_hex;
  const hidSha256 = descHex.length > 0 ? await sha256Hex(hexToBytes(descHex)) : "";
  const gpuPci = report.gpu.pci_vendor ? `${report.gpu.pci_vendor}:${report.gpu.pci_device}` : "";
  const canonical = [
    "v1",
    report.device.transport,
    report.device.vid,
    report.device.pid,
    report.device.bcd_device_major,
    String(report.device.interface_num),
    report.device.hid_usage_page,
    report.device.hid_usage,
    hidSha256,
    report.device.bt_service_uuids.join(","),
    report.os.branch,
    gpuPci,
  ].join("|");
  const sigHash = await sha256Hex(canonical);
  return { sigHash, hidSha256, gpuPci, canonical };
}

export function hasLeadingZeroBits(bytes, bits) {
  if (!Number.isInteger(bits) || bits < 0 || bits > bytes.length * 8) return false;
  const fullBytes = Math.floor(bits / 8);
  const remBits = bits % 8;
  for (let i = 0; i < fullBytes; i++) {
    if (bytes[i] !== 0) return false;
  }
  if (remBits > 0) {
    const mask = (0xff << (8 - remBits)) & 0xff;
    if ((bytes[fullBytes] & mask) !== 0) return false;
  }
  return true;
}

export async function verifyPow(seed, nonce, difficulty) {
  if (typeof seed !== "string" || seed.length < 16 || seed.length > 128) return false;
  if (typeof nonce !== "string" || nonce.length === 0 || nonce.length > 32) return false;
  const digest = await sha256Bytes(`${seed}:${nonce}`);
  return hasLeadingZeroBits(digest, difficulty);
}

export async function signChallenge(secret, seed, exp, difficulty) {
  return hmacSha256Hex(secret, `${seed}|${exp}|${difficulty}`);
}

export async function verifyChallenge(secret, challenge, nowSec) {
  if (!isPlainObject(challenge)) return false;
  const { seed, exp, difficulty, sig } = challenge;
  if (typeof seed !== "string" || !/^[0-9a-f]{32,64}$/.test(seed)) return false;
  if (typeof exp !== "number" || !Number.isInteger(exp) || exp < nowSec) return false;
  if (typeof difficulty !== "number" || !Number.isInteger(difficulty) || difficulty < 1 || difficulty > 28) {
    return false;
  }
  if (typeof sig !== "string" || !/^[0-9a-f]{64}$/.test(sig)) return false;
  const expected = await signChallenge(secret, seed, exp, difficulty);
  return constantTimeEqualHex(sig, expected);
}

/**
 * Coarse ISO week string ('2026-W52') used instead of exact timestamps to prevent linkability.
 */
export function isoWeekString(date = new Date()) {
  const d = new Date(Date.UTC(date.getUTCFullYear(), date.getUTCMonth(), date.getUTCDate()));
  const dayNum = d.getUTCDay() || 7;
  d.setUTCDate(d.getUTCDate() + 4 - dayNum);
  const yearStart = new Date(Date.UTC(d.getUTCFullYear(), 0, 1));
  const weekNo = Math.ceil(((d.getTime() - yearStart.getTime()) / 86400000 + 1) / 7);
  return `${d.getUTCFullYear()}-W${String(weekNo).padStart(2, "0")}`;
}
