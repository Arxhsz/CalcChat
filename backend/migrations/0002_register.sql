-- Self-registration from the calculator (name + setup PIN).

-- Small key/value settings, e.g. the setup PIN.
CREATE TABLE settings (
  key   TEXT PRIMARY KEY,
  value TEXT NOT NULL
);

-- Wrong-PIN counters per hour: key = 'ip:<hash>' or 'global'.
CREATE TABLE register_fails (
  key    TEXT NOT NULL,
  hour   INTEGER NOT NULL,
  fails  INTEGER NOT NULL DEFAULT 0,
  PRIMARY KEY (key, hour)
);
