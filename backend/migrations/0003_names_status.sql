-- Calculator names are unique (ignoring case) among calculators that are on
-- the server or blocked. Statuses are now: active | removed | blocked
-- (removed = kicked by the owner; it can rejoin from the calculator).
UPDATE devices SET status = 'removed' WHERE status IN ('revoked', 'denied');
DELETE FROM devices WHERE status = 'pending';
-- Existing duplicates keep working: all but the oldest get " (<id>)" added.
UPDATE devices
   SET name = substr(name, 1, 24) || ' (' || substr(id, 1, 4) || ')'
 WHERE status IN ('active', 'blocked')
   AND rowid NOT IN (SELECT MIN(rowid) FROM devices
                      WHERE status IN ('active', 'blocked') GROUP BY lower(name));
CREATE UNIQUE INDEX IF NOT EXISTS devices_name_unique
  ON devices (lower(name)) WHERE status IN ('active', 'blocked');
