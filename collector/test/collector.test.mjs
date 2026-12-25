import test from "node:test";
import assert from "node:assert/strict";
import {
  computeReportHashes,
  hasLeadingZeroBits,
  isoWeekString,
  sha256Bytes,
  signChallenge,
  validateReportPayload,
  verifyChallenge,
  verifyPow,
} from "../src/core.mjs";

function makeValidReport() {
  return {
    schema_version: 1,
    app_version: "1.3.0",
    os: { family: "windows", branch: "11-24H2", arch: "x64" },
    gpu: { pci_vendor: "10de", pci_device: "28e0" },
    device: {
      transport: "usb",
      vid: "046d",
      pid: "c52b",
      bcd_device_major: "12",
      interface_num: 2,
      hid_usage_page: "0xff00",
      hid_usage: "0x0001",
      hid_report_descriptor_hex: "01020304",
      bt_service_uuids: ["0x180f", "0x180a"],
    },
  };
}

test("valid report passes allowlist and sorts bt_service_uuids", () => {
  const res = validateReportPayload(makeValidReport());
  assert.equal(res.ok, true);
  assert.deepEqual(res.report.device.bt_service_uuids, ["0x180a", "0x180f"]);
});

test("unknown root or PII keys are strictly rejected", () => {
  const bad1 = { ...makeValidReport(), friendly_name: "Ivan's Mouse" };
  assert.equal(validateReportPayload(bad1).ok, false);

  const bad2 = makeValidReport();
  bad2.device.serial = "ABC123";
  assert.equal(validateReportPayload(bad2).ok, false);

  const bad3 = makeValidReport();
  bad3.device.vid = "046D"; // uppercase rejected
  assert.equal(validateReportPayload(bad3).ok, false);

  const bad4 = makeValidReport();
  bad4.device.hid_report_descriptor_hex = "abc"; // odd length rejected
  assert.equal(validateReportPayload(bad4).ok, false);

  const bad5 = makeValidReport();
  bad5.gpu.pci_vendor = "10de";
  bad5.gpu.pci_device = ""; // half-empty GPU PCI rejected
  assert.equal(validateReportPayload(bad5).ok, false);
});

test("computeReportHashes is deterministic and matches canonical spec", async () => {
  const res = validateReportPayload(makeValidReport());
  assert.equal(res.ok, true);
  const h1 = await computeReportHashes(res.report);
  const h2 = await computeReportHashes(res.report);
  assert.equal(h1.sigHash, h2.sigHash);
  assert.equal(h1.sigHash.length, 64);
  assert.equal(h1.hidSha256.length, 64);
  assert.equal(
    h1.canonical,
    `v1|usb|046d|c52b|12|2|0xff00|0x0001|${h1.hidSha256}|0x180a,0x180f|11-24H2|10de:28e0`
  );
});

test("challenge HMAC signing and expiration work", async () => {
  const secret = "test-secret-0123456789abcdef";
  const seed = "0123456789abcdef0123456789abcdef";
  const exp = 2000000000;
  const sig = await signChallenge(secret, seed, exp, 12);

  assert.equal(await verifyChallenge(secret, { seed, exp, difficulty: 12, sig }, exp - 10), true);
  assert.equal(await verifyChallenge(secret, { seed, exp, difficulty: 12, sig }, exp + 1), false);
  assert.equal(await verifyChallenge("wrong-secret", { seed, exp, difficulty: 12, sig }, exp - 10), false);
});

test("SHA-256 Proof-of-Work verification works", async () => {
  const seed = "0123456789abcdef0123456789abcdef";
  const difficulty = 10;
  let foundNonce = "";
  for (let n = 0; n < 100000; n++) {
    const nonce = String(n);
    const digest = await sha256Bytes(`${seed}:${nonce}`);
    if (hasLeadingZeroBits(digest, difficulty)) {
      foundNonce = nonce;
      break;
    }
  }
  assert.notEqual(foundNonce, "");
  assert.equal(await verifyPow(seed, foundNonce, difficulty), true);
  assert.equal(await verifyPow(seed, foundNonce + "9", difficulty + 8), false);
});

test("isoWeekString formats coarse ISO week", () => {
  assert.equal(isoWeekString(new Date("2026-12-25T12:00:00Z")), "2026-W52");
  assert.equal(isoWeekString(new Date("2026-01-01T00:00:00Z")), "2026-W01");
});
