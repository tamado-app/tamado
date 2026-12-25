# tamado-hw-collector

Open-source, zero-cost (`$0/month` on Cloudflare Free Tier) hardware compatibility collector for [Tamado](https://github.com/tamado-app/tamado) under **GNU GPL v3.0**.

## Privacy guarantees
- **Strict allowlist schema (`report.schema.json`):** accepts exactly one device per request (`VID`, `PID`, `bcdDevice`, static HID capability descriptor, Bluetooth service UUIDs, coarse OS branch, GPU PCI ID). Rejects any unknown field (`additionalProperties: false`).
- **Never collected or stored:** serial numbers, `Device Instance Path`, Bluetooth MAC addresses, `FriendlyName`, `MachineGuid`, file paths, locales, exact timestamps (rounded to ISO week `YYYY-Www`), or IP addresses.
- **No invocation logs:** `wrangler.jsonc` explicitly sets `"invocation_logs": false`.
- **EU database:** Cloudflare D1 is created with `--jurisdiction=eu`.
- **Anti-spam without CAPTCHA or accounts:** 32 KB body cap, Cloudflare WAF rule, invisible SHA-256 Proof-of-Work (`GET /v1/challenge`), and hourly rate limiting in a SQLite Durable Object keyed by an ephemeral in-memory `HMAC(ROTATING_PEPPER, CF-Connecting-IP + hour)`.

## Deploy on Cloudflare Free Tier ($0/month)

1. Install dependencies:
   ```bash
   cd collector
   npm install
   ```
2. Log in to Cloudflare:
   ```bash
   npx wrangler login
   ```
3. Create the D1 database in EU jurisdiction (cannot be changed later) and paste the returned `database_id` into `wrangler.jsonc`:
   ```bash
   npx wrangler d1 create tamado-hw-compat-db --jurisdiction=eu
   ```
4. Apply the schema:
   ```bash
   npx wrangler d1 execute tamado-hw-compat-db --remote --file=schema.sql
   ```
5. Generate and upload two random secrets (32+ random bytes hex each):
   ```bash
   npx wrangler secret put CHALLENGE_SECRET
   npx wrangler secret put ROTATING_PEPPER
   ```
   Optional daily digest of newly seen devices (never sent per request):
   - Telegram: `TELEGRAM_BOT_TOKEN` + `TELEGRAM_CHAT_ID`
   - or GitHub Issues: `GITHUB_ISSUE_TOKEN` + `GITHUB_REPO` (e.g. `tamado-app/tamado`)
6. Deploy:
   ```bash
   npx wrangler deploy
   ```
   Cloudflare will print your free `https://tamado-hw-collector.<your-subdomain>.workers.dev` URL.
7. (Recommended) Add 1 free Cloudflare WAF Rate Limiting rule on `/v1/report`: max 10 POST requests per 10 seconds per IP.
8. Wire the URL into Tamado at build time:
   ```bash
   cmake -B build/release -DTAMADO_HW_COLLECTOR_URL="https://tamado-hw-collector.<your-subdomain>.workers.dev"
   ```

## Local tests (zero dependencies)
```bash
node --test test/collector.test.mjs
```
