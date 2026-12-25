export const MAX_BODY_BYTES: number;
export const MAX_DESCRIPTOR_BYTES: number;
export const MAX_BT_UUIDS: number;

export interface HardwareReport {
  schema_version: 1;
  app_version: string;
  os: {
    family: "windows";
    branch: string;
    arch: "x64" | "arm64" | "x86";
  };
  gpu: {
    pci_vendor: string;
    pci_device: string;
  };
  device: {
    transport: "usb" | "bt_classic" | "ble";
    vid: string;
    pid: string;
    bcd_device_major: string;
    interface_num: number;
    hid_usage_page: string;
    hid_usage: string;
    hid_report_descriptor_hex: string;
    bt_service_uuids: string[];
  };
}

export interface ChallengeToken {
  seed: string;
  exp: number;
  difficulty: number;
  sig: string;
}

export function validateReportPayload(
  raw: unknown
): { ok: true; report: HardwareReport } | { ok: false; error: string };

export function bytesToHex(bytes: Uint8Array): string;
export function hexToBytes(hex: string): Uint8Array;
export function sha256Bytes(data: string | Uint8Array): Promise<Uint8Array>;
export function sha256Hex(data: string | Uint8Array): Promise<string>;
export function hmacSha256Hex(secret: string, message: string): Promise<string>;
export function constantTimeEqualHex(a: string, b: string): boolean;
export function computeReportHashes(report: HardwareReport): Promise<{
  sigHash: string;
  hidSha256: string;
  gpuPci: string;
  canonical: string;
}>;
export function hasLeadingZeroBits(bytes: Uint8Array, bits: number): boolean;
export function verifyPow(seed: string, nonce: string, difficulty: number): Promise<boolean>;
export function signChallenge(
  secret: string,
  seed: string,
  exp: number,
  difficulty: number
): Promise<string>;
export function verifyChallenge(
  secret: string,
  challenge: unknown,
  nowSec: number
): Promise<boolean>;
export function isoWeekString(date?: Date): string;
