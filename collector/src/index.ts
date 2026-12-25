import {
  MAX_BODY_BYTES,
  bytesToHex,
  computeReportHashes,
  hmacSha256Hex,
  isoWeekString,
  signChallenge,
  validateReportPayload,
  verifyChallenge,
  verifyPow,
  type ChallengeToken,
} from "./core.mjs";

export interface Env {
  DB: D1Database;
  RATE_LIMITER: DurableObjectNamespace;
  ASSETS?: Fetcher;
  POW_DIFFICULTY?: string;
  HOURLY_LIMIT?: string;
  CHALLENGE_TTL_SEC?: string;
  CHALLENGE_SECRET: string;
  ROTATING_PEPPER: string;
  TELEGRAM_BOT_TOKEN?: string;
  TELEGRAM_CHAT_ID?: string;
  GITHUB_ISSUE_TOKEN?: string;
  GITHUB_REPO?: string;
}

interface RateCheckRequest {
  rlKey: string;
  seed: string;
  seedExp: number;
  limit: number;
}

interface RateCheckResponse {
  allowed: boolean;
  reason?: "rate_limited" | "seed_reused";
  retryAfterSec?: number;
}

/**
 * SQLite-backed Durable Object for atomic hourly rate limiting and PoW seed replay prevention.
 * Never receives or stores raw IP addresses — only an ephemeral hourly HMAC key.
 */
export class RateLimitDO implements DurableObject {
  private readonly sql: SqlStorage;

  constructor(ctx: DurableObjectState) {
    this.sql = ctx.storage.sql;
    this.sql.exec(`
      CREATE TABLE IF NOT EXISTS rate_windows (
        rl_key TEXT PRIMARY KEY,
        count INTEGER NOT NULL,
        expires_at INTEGER NOT NULL
      );
      CREATE TABLE IF NOT EXISTS used_seeds (
        seed TEXT PRIMARY KEY,
        expires_at INTEGER NOT NULL
      );
    `);
  }

  async fetch(request: Request): Promise<Response> {
    if (request.method !== "POST") {
      return new Response("method_not_allowed", { status: 405 });
    }
    const body = (await request.json()) as RateCheckRequest;
    const now = Math.floor(Date.now() / 1000);

    // Opportunistic cleanup of expired buckets/seeds so SQLite stays tiny.
    this.sql.exec("DELETE FROM rate_windows WHERE expires_at <= ?", now);
    this.sql.exec("DELETE FROM used_seeds WHERE expires_at <= ?", now);

    const existingSeed = this.sql
      .exec("SELECT 1 AS hit FROM used_seeds WHERE seed = ?", body.seed)
      .toArray();
    if (existingSeed.length > 0) {
      return Response.json({ allowed: false, reason: "seed_reused" } satisfies RateCheckResponse);
    }

    const row = this.sql
      .exec("SELECT count, expires_at FROM rate_windows WHERE rl_key = ?", body.rlKey)
      .toArray()[0] as { count: number; expires_at: number } | undefined;

    if (row && row.count >= body.limit) {
      return Response.json({
        allowed: false,
        reason: "rate_limited",
        retryAfterSec: Math.max(1, row.expires_at - now),
      } satisfies RateCheckResponse);
    }

    const windowExp = now + 3600;
    if (row) {
      this.sql.exec("UPDATE rate_windows SET count = count + 1 WHERE rl_key = ?", body.rlKey);
    } else {
      this.sql.exec(
        "INSERT INTO rate_windows (rl_key, count, expires_at) VALUES (?, 1, ?)",
        body.rlKey,
        windowExp
      );
    }
    this.sql.exec(
      "INSERT INTO used_seeds (seed, expires_at) VALUES (?, ?)",
      body.seed,
      Math.max(now + 60, body.seedExp + 30)
    );

    return Response.json({ allowed: true } satisfies RateCheckResponse);
  }
}

function jsonResponse(data: unknown, status = 200, extraHeaders?: Record<string, string>): Response {
  return new Response(JSON.stringify(data), {
    status,
    headers: {
      "Content-Type": "application/json; charset=utf-8",
      "Cache-Control": "no-store",
      "X-Content-Type-Options": "nosniff",
      ...(extraHeaders ?? {}),
    },
  });
}

async function readBodyBounded(request: Request, maxBytes: number): Promise<string | null> {
  const cl = request.headers.get("Content-Length");
  if (cl !== null) {
    const declared = Number(cl);
    if (!Number.isFinite(declared) || declared < 0 || declared > maxBytes) return null;
  }
  if (!request.body) return "";
  const reader = request.body.getReader();
  const chunks: Uint8Array[] = [];
  let total = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    if (value) {
      total += value.byteLength;
      if (total > maxBytes) {
        await reader.cancel();
        return null;
      }
      chunks.push(value);
    }
  }
  const merged = new Uint8Array(total);
  let offset = 0;
  for (const c of chunks) {
    merged.set(c, offset);
    offset += c.byteLength;
  }
  return new TextDecoder().decode(merged);
}

async function handleChallenge(env: Env): Promise<Response> {
  if (!env.CHALLENGE_SECRET) {
    return jsonResponse({ error: "collector_not_configured" }, 503);
  }
  const difficulty = Math.min(24, Math.max(12, Number(env.POW_DIFFICULTY ?? "18") || 18));
  const ttlSec = Math.min(300, Math.max(30, Number(env.CHALLENGE_TTL_SEC ?? "120") || 120));
  const seedBytes = new Uint8Array(16);
  crypto.getRandomValues(seedBytes);
  const seed = bytesToHex(seedBytes);
  const exp = Math.floor(Date.now() / 1000) + ttlSec;
  const sig = await signChallenge(env.CHALLENGE_SECRET, seed, exp, difficulty);
  return jsonResponse({ seed, exp, difficulty, sig } satisfies ChallengeToken, 200);
}

async function handleReport(request: Request, env: Env): Promise<Response> {
  if (!env.CHALLENGE_SECRET || !env.ROTATING_PEPPER) {
    return jsonResponse({ error: "collector_not_configured" }, 503);
  }
  const contentType = (request.headers.get("Content-Type") ?? "").toLowerCase();
  if (!contentType.startsWith("application/json")) {
    return jsonResponse({ error: "unsupported_media_type" }, 415);
  }

  const rawText = await readBodyBounded(request, MAX_BODY_BYTES);
  if (rawText === null) {
    return jsonResponse({ error: "payload_too_large" }, 413);
  }

  let parsed: unknown;
  try {
    parsed = JSON.parse(rawText);
  } catch {
    return jsonResponse({ error: "invalid_json" }, 400);
  }

  if (!parsed || typeof parsed !== "object" || Array.isArray(parsed)) {
    return jsonResponse({ error: "invalid_envelope" }, 400);
  }
  const envObj = parsed as Record<string, unknown>;
  const allowedEnvelope = new Set(["pow", "report"]);
  const envKeys = Object.keys(envObj);
  if (envKeys.length !== 2 || !envKeys.every((k) => allowedEnvelope.has(k))) {
    return jsonResponse({ error: "invalid_envelope_keys" }, 400);
  }

  const powObj = envObj.pow as Record<string, unknown> | null;
  if (!powObj || typeof powObj !== "object" || Array.isArray(powObj)) {
    return jsonResponse({ error: "invalid_pow" }, 400);
  }
  const nowSec = Math.floor(Date.now() / 1000);
  const minDiff = Math.min(24, Math.max(12, Number(env.POW_DIFFICULTY ?? "18") || 18));
  if (!(await verifyChallenge(env.CHALLENGE_SECRET, powObj, nowSec))) {
    return jsonResponse({ error: "invalid_or_expired_challenge" }, 403);
  }
  if (Number(powObj.difficulty) < minDiff) {
    return jsonResponse({ error: "difficulty_too_low" }, 403);
  }
  if (!(await verifyPow(String(powObj.seed), String(powObj.nonce ?? ""), Number(powObj.difficulty)))) {
    return jsonResponse({ error: "invalid_pow_solution" }, 403);
  }

  const validated = validateReportPayload(envObj.report);
  if (!validated.ok) {
    return jsonResponse({ error: validated.error }, 400);
  }
  const report = validated.report;

  // Ephemeral hourly HMAC of CF-Connecting-IP in RAM only (IP is never persisted or logged).
  const cfIp = request.headers.get("CF-Connecting-IP") ?? "unknown";
  const hourBucket = Math.floor(nowSec / 3600);
  const rlKey = await hmacSha256Hex(env.ROTATING_PEPPER, `${cfIp}:${hourBucket}`);
  const hourlyLimit = Math.max(1, Math.min(200, Number(env.HOURLY_LIMIT ?? "20") || 20));

  const stub = env.RATE_LIMITER.get(env.RATE_LIMITER.idFromName("global-v1"));
  const rlResp = await stub.fetch("https://rate-limiter/check", {
    method: "POST",
    body: JSON.stringify({
      rlKey,
      seed: String(powObj.seed),
      seedExp: Number(powObj.exp),
      limit: hourlyLimit,
    } satisfies RateCheckRequest),
  });
  const rl = (await rlResp.json()) as RateCheckResponse;
  if (!rl.allowed) {
    if (rl.reason === "seed_reused") {
      return jsonResponse({ error: "challenge_reused" }, 409);
    }
    return jsonResponse(
      { error: "rate_limited" },
      429,
      rl.retryAfterSec ? { "Retry-After": String(rl.retryAfterSec) } : undefined
    );
  }

  const { sigHash, hidSha256, gpuPci } = await computeReportHashes(report);
  const week = isoWeekString(new Date(nowSec * 1000));

  if (hidSha256) {
    await env.DB.prepare(
      "INSERT OR IGNORE INTO hid_descriptors (hid_sha256, size_bytes, descriptor_hex) VALUES (?, ?, ?)"
    )
      .bind(hidSha256, report.device.hid_report_descriptor_hex.length / 2, report.device.hid_report_descriptor_hex)
      .run();
  }

  const upsert = await env.DB.prepare(`
    INSERT INTO device_profiles (
      sig_hash, transport, vid, pid, bcd_device_major, interface_num,
      hid_usage_page, hid_usage, hid_sha256, bt_uuids_json,
      os_branch, gpu_pci, app_version, report_count, first_seen_week, last_seen_week, digest_sent
    ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, 1, ?, ?, 0)
    ON CONFLICT(sig_hash) DO UPDATE SET
      report_count = report_count + 1,
      last_seen_week = excluded.last_seen_week
  `)
    .bind(
      sigHash,
      report.device.transport,
      report.device.vid,
      report.device.pid,
      report.device.bcd_device_major,
      report.device.interface_num,
      report.device.hid_usage_page,
      report.device.hid_usage,
      hidSha256 || null,
      JSON.stringify(report.device.bt_service_uuids),
      report.os.branch,
      gpuPci,
      report.app_version,
      week,
      week
    )
    .run();

  return jsonResponse(
    {
      ok: true,
      sig_hash: sigHash,
      week,
      stored: (upsert.meta?.changes ?? 0) > 0,
    },
    200
  );
}

async function handleSummary(env: Env): Promise<Response> {
  const row = await env.DB.prepare("SELECT summary_json FROM summary_cache WHERE id = 1").first<{
    summary_json: string;
  }>();
  const payload =
    row?.summary_json ??
    JSON.stringify({
      generated_week: isoWeekString(),
      total_profiles: 0,
      total_reports: 0,
      devices: [],
    });
  return new Response(payload, {
    status: 200,
    headers: {
      "Content-Type": "application/json; charset=utf-8",
      "Cache-Control": "public, max-age=3600",
      "X-Content-Type-Options": "nosniff",
    },
  });
}

async function runDailyAggregation(env: Env): Promise<void> {
  const week = isoWeekString();
  const totals = await env.DB.prepare(
    "SELECT COUNT(*) AS profiles, COALESCE(SUM(report_count), 0) AS reports FROM device_profiles"
  ).first<{ profiles: number; reports: number }>();

  const rows = await env.DB.prepare(`
    SELECT transport, vid, pid,
           COUNT(*) AS profile_count,
           SUM(report_count) AS report_count,
           MIN(first_seen_week) AS first_seen_week,
           MAX(last_seen_week) AS last_seen_week
    FROM device_profiles
    GROUP BY transport, vid, pid
    ORDER BY report_count DESC, vid ASC, pid ASC
    LIMIT 500
  `).all<{
    transport: string;
    vid: string;
    pid: string;
    profile_count: number;
    report_count: number;
    first_seen_week: string;
    last_seen_week: string;
  }>();

  const summary = {
    generated_week: week,
    total_profiles: totals?.profiles ?? 0,
    total_reports: totals?.reports ?? 0,
    devices: rows.results ?? [],
  };

  await env.DB.prepare(`
    INSERT INTO summary_cache (id, generated_week, summary_json)
    VALUES (1, ?, ?)
    ON CONFLICT(id) DO UPDATE SET
      generated_week = excluded.generated_week,
      summary_json = excluded.summary_json
  `)
    .bind(week, JSON.stringify(summary))
    .run();

  // Optional daily digest of newly seen profiles (never per-request, respects Telegram/GitHub limits).
  const newRows = await env.DB.prepare(`
    SELECT sig_hash, transport, vid, pid, hid_usage_page, hid_usage, os_branch, report_count
    FROM device_profiles
    WHERE digest_sent = 0
    ORDER BY report_count DESC
    LIMIT 30
  `).all<{
    sig_hash: string;
    transport: string;
    vid: string;
    pid: string;
    hid_usage_page: string;
    hid_usage: string;
    os_branch: string;
    report_count: number;
  }>();

  const fresh = newRows.results ?? [];
  if (fresh.length === 0) return;

  const lines = fresh.map(
    (r) =>
      `- ${r.vid}:${r.pid} (${r.transport}${r.hid_usage_page ? ` ${r.hid_usage_page}/${r.hid_usage}` : ""}, ${r.os_branch}, x${r.report_count})`
  );
  const digestText = `Tamado HW Collector (${week}) — new device profiles (${fresh.length}):\n${lines.join("\n")}`;

  let delivered = false;
  if (env.TELEGRAM_BOT_TOKEN && env.TELEGRAM_CHAT_ID) {
    const resp = await fetch(`https://api.telegram.org/bot${env.TELEGRAM_BOT_TOKEN}/sendMessage`, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({
        chat_id: env.TELEGRAM_CHAT_ID,
        text: digestText,
        disable_web_page_preview: true,
      }),
    });
    delivered = resp.ok;
  } else if (env.GITHUB_ISSUE_TOKEN && env.GITHUB_REPO) {
    const resp = await fetch(`https://api.github.com/repos/${env.GITHUB_REPO}/issues`, {
      method: "POST",
      headers: {
        Authorization: `Bearer ${env.GITHUB_ISSUE_TOKEN}`,
        Accept: "application/vnd.github+json",
        "User-Agent": "tamado-hw-collector",
        "Content-Type": "application/json",
      },
      body: JSON.stringify({
        title: `Hardware compatibility digest (${week}, ${fresh.length} new)`,
        body: digestText,
        labels: ["hardware-report"],
      }),
    });
    delivered = resp.ok;
  }

  if (delivered) {
    const hashes = fresh.map((r) => r.sig_hash);
    const placeholders = hashes.map(() => "?").join(",");
    await env.DB.prepare(`UPDATE device_profiles SET digest_sent = 1 WHERE sig_hash IN (${placeholders})`)
      .bind(...hashes)
      .run();
  }
}

export default {
  async fetch(request: Request, env: Env): Promise<Response> {
    const url = new URL(request.url);
    if (url.pathname === "/v1/challenge" && request.method === "GET") {
      return handleChallenge(env);
    }
    if (url.pathname === "/v1/report" && request.method === "POST") {
      return handleReport(request, env);
    }
    if (url.pathname === "/v1/summary.json" && request.method === "GET") {
      return handleSummary(env);
    }
    if (url.pathname === "/v1/health" && request.method === "GET") {
      return jsonResponse({ ok: true, schema_version: 1 });
    }
    if (env.ASSETS) {
      return env.ASSETS.fetch(request);
    }
    return jsonResponse({ error: "not_found" }, 404);
  },

  async scheduled(_controller: ScheduledController, env: Env): Promise<void> {
    await runDailyAggregation(env);
  },
} satisfies ExportedHandler<Env>;
