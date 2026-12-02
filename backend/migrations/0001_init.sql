-- CalcChat gateway database (Cloudflare D1). Apply with:
--   npx wrangler d1 migrations apply calcchat --remote

-- One row per calculator (ESP32). Tokens are stored only as SHA-256.
CREATE TABLE devices (
  id               TEXT PRIMARY KEY,         -- 32 hex chars, made by the ESP32
  name             TEXT NOT NULL DEFAULT '',
  status           TEXT NOT NULL,            -- pending | active | denied | revoked
  token_hash       TEXT UNIQUE,              -- hex SHA-256 of the device token
  token_once       TEXT,                     -- plaintext, only until the device collects it
  code             TEXT,                     -- pairing code while pending
  poll_hash        TEXT,                     -- hex SHA-256 of the poll secret
  code_expires     INTEGER,                  -- ms epoch
  hw_model         TEXT NOT NULL DEFAULT '',
  firmware         TEXT NOT NULL DEFAULT '',
  created_at       INTEGER NOT NULL,
  approved_at      INTEGER,
  last_seen        INTEGER
);
CREATE INDEX devices_code ON devices(code);

-- Daily counters per device and model.
CREATE TABLE usage (
  day              TEXT NOT NULL,            -- YYYY-MM-DD (UTC)
  device           TEXT NOT NULL,
  model            TEXT NOT NULL,
  provider         TEXT NOT NULL,
  requests         INTEGER NOT NULL DEFAULT 0,
  errors           INTEGER NOT NULL DEFAULT 0,
  chars_out        INTEGER NOT NULL DEFAULT 0,
  prompt_tokens    INTEGER NOT NULL DEFAULT 0,
  completion_tokens INTEGER NOT NULL DEFAULT 0,
  PRIMARY KEY (day, device, model)
);

-- Latest rate-limit headers reported by a provider for a model.
CREATE TABLE provider_limits (
  model            TEXT PRIMARY KEY,         -- provider model id
  provider         TEXT NOT NULL,
  limit_requests   INTEGER,
  remaining_requests INTEGER,
  reset_requests   TEXT,
  limit_tokens     INTEGER,
  remaining_tokens INTEGER,
  reset_tokens     TEXT,
  updated_at       INTEGER NOT NULL
);

-- Worker invocations per day (compare with the Workers free daily limit).
CREATE TABLE worker_requests (
  day              TEXT PRIMARY KEY,
  count            INTEGER NOT NULL DEFAULT 0
);
