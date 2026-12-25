-- Tamado Hardware Compatibility Collector (Cloudflare D1, EU jurisdiction)
-- Designed for Free Tier efficiency:
--   - hid_descriptors has zero secondary indexes (INSERT OR IGNORE costs 0 writes on duplicates)
--   - device_profiles has exactly ONE secondary index on (vid, pid), untouched on report_count updates

CREATE TABLE IF NOT EXISTS hid_descriptors (
    hid_sha256 TEXT PRIMARY KEY,
    size_bytes INTEGER NOT NULL,
    descriptor_hex TEXT NOT NULL
);

CREATE TABLE IF NOT EXISTS device_profiles (
    sig_hash TEXT PRIMARY KEY,
    transport TEXT NOT NULL,         -- 'usb' | 'bt_classic' | 'ble'
    vid TEXT NOT NULL,               -- 4 lowercase hex chars, e.g. '046d'
    pid TEXT NOT NULL,               -- 4 lowercase hex chars, e.g. 'c52b'
    bcd_device_major TEXT NOT NULL,  -- e.g. '12' or ''
    interface_num INTEGER NOT NULL,  -- -1..255
    hid_usage_page TEXT NOT NULL,    -- '0xff02' or ''
    hid_usage TEXT NOT NULL,         -- '0x0002' or ''
    hid_sha256 TEXT,                 -- references hid_descriptors(hid_sha256)
    bt_uuids_json TEXT NOT NULL,     -- sorted JSON array of standard/service UUIDs
    os_branch TEXT NOT NULL,         -- coarse branch, e.g. '11-24H2'
    gpu_pci TEXT NOT NULL,           -- '10de:28e0' or ''
    app_version TEXT NOT NULL,       -- e.g. '1.3.0'
    report_count INTEGER NOT NULL DEFAULT 1,
    first_seen_week TEXT NOT NULL,   -- ISO week '2026-W52' (no exact timestamp!)
    last_seen_week TEXT NOT NULL,
    digest_sent INTEGER NOT NULL DEFAULT 0
);

CREATE INDEX IF NOT EXISTS idx_profiles_vid_pid ON device_profiles(vid, pid);

CREATE TABLE IF NOT EXISTS summary_cache (
    id INTEGER PRIMARY KEY CHECK (id = 1),
    generated_week TEXT NOT NULL,
    summary_json TEXT NOT NULL
);
