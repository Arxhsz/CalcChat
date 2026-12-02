// D1 access. Every query the gateway runs lives here.

export const today = (now = Date.now()) => new Date(now).toISOString().slice(0, 10);

export async function sha256Hex(text) {
  const d = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(text));
  return [...new Uint8Array(d)].map((b) => b.toString(16).padStart(2, '0')).join('');
}

export function randomHex(bytes) {
  const b = crypto.getRandomValues(new Uint8Array(bytes));
  return [...b].map((x) => x.toString(16).padStart(2, '0')).join('');
}

export class Store {
  constructor(db) {
    this.db = db;
  }

  // --- devices -----------------------------------------------------------

  // Any status: the caller tells a removed or blocked calculator so.
  deviceByTokenHash(hash) {
    return this.db.prepare(
      'SELECT id, name, status FROM devices WHERE token_hash = ?',
    ).bind(hash).first();
  }

  // Is `name` used by another calculator (case-insensitive)?
  nameTaken(name, exceptId) {
    return this.db.prepare(
      `SELECT 1 AS x FROM devices
        WHERE lower(name) = lower(?) AND id != ? AND status IN ('active', 'blocked')`,
    ).bind(name, exceptId).first('x');
  }

  device(id) {
    return this.db.prepare('SELECT * FROM devices WHERE id = ?').bind(id).first();
  }

  async devices() {
    const r = await this.db.prepare(
      `SELECT id, name, status, code, code_expires, hw_model, firmware,
              created_at, approved_at, last_seen
         FROM devices ORDER BY status = 'pending' DESC, created_at DESC`,
    ).all();
    return r.results;
  }

  countPending(now) {
    return this.db.prepare(
      "SELECT COUNT(*) AS n FROM devices WHERE status = 'pending' AND code_expires > ?",
    ).bind(now).first('n');
  }

  dropExpiredPending(now) {
    return this.db.prepare(
      "DELETE FROM devices WHERE status = 'pending' AND code_expires <= ?",
    ).bind(now).run();
  }

  deviceByCode(code, now) {
    return this.db.prepare(
      'SELECT * FROM devices WHERE code = ? AND code_expires > ? AND token_once IS NULL',
    ).bind(code, now).first();
  }

  codeInUse(code, now) {
    return this.db.prepare(
      "SELECT 1 AS x FROM devices WHERE code = ? AND status = 'pending' AND code_expires > ?",
    ).bind(code, now).first('x');
  }

  // A new pairing request. An existing active device keeps working until
  // the new request is approved (approve replaces its token).
  startPairing({ id, code, pollHash, expires, hwModel, firmware, now }) {
    return this.db.prepare(
      `INSERT INTO devices (id, status, code, poll_hash, code_expires, hw_model, firmware, created_at)
       VALUES (?, 'pending', ?, ?, ?, ?, ?, ?)
       ON CONFLICT(id) DO UPDATE SET
         status = CASE WHEN devices.status = 'active' THEN 'active' ELSE 'pending' END,
         code = excluded.code, poll_hash = excluded.poll_hash,
         code_expires = excluded.code_expires, hw_model = excluded.hw_model,
         firmware = excluded.firmware, token_once = NULL`,
    ).bind(id, code, pollHash, expires, hwModel, firmware, now).run();
  }

  approve(id, name, tokenHash, token, now) {
    return this.db.prepare(
      `UPDATE devices SET status = 'active', name = ?, token_hash = ?, token_once = ?,
              approved_at = ?, code_expires = ?
        WHERE id = ? AND code IS NOT NULL`,
    ).bind(name, tokenHash, token, now, now + 10 * 60000, id).run();
  }

  // The device collected its token: forget the plaintext and the code.
  collected(id) {
    return this.db.prepare(
      'UPDATE devices SET token_once = NULL, code = NULL, poll_hash = NULL WHERE id = ?',
    ).bind(id).run();
  }

  // removed | blocked | active. The token hash is kept, so the calculator's
  // next request can be told why it no longer works (and it then forgets
  // the token); a new registration replaces it.
  setStatus(id, status) {
    return this.db.prepare(
      'UPDATE devices SET status = ?, code = NULL, token_once = NULL WHERE id = ?',
    ).bind(status, id).run();
  }

  rename(id, name) {
    return this.db.prepare('UPDATE devices SET name = ? WHERE id = ?').bind(name, id).run();
  }

  remove(id) {
    return this.db.batch([
      this.db.prepare('DELETE FROM devices WHERE id = ?').bind(id),
      this.db.prepare('DELETE FROM usage WHERE device = ?').bind(id),
    ]);
  }

  // --- settings + self-registration ---------------------------------------

  setting(key) {
    return this.db.prepare('SELECT value FROM settings WHERE key = ?').bind(key).first('value');
  }

  putSetting(key, value) {
    return this.db.prepare(
      'INSERT INTO settings (key, value) VALUES (?, ?) ON CONFLICT(key) DO UPDATE SET value = excluded.value',
    ).bind(key, value).run();
  }

  async fails(keys, hour) {
    const r = await this.db.prepare(
      `SELECT key, fails FROM register_fails WHERE hour = ? AND key IN (${keys.map(() => '?').join(',')})`,
    ).bind(hour, ...keys).all();
    return Object.fromEntries(r.results.map((x) => [x.key, x.fails]));
  }

  addFail(keys, hour) {
    return this.db.batch([
      ...keys.map((k) => this.db.prepare(
        `INSERT INTO register_fails (key, hour, fails) VALUES (?, ?, 1)
         ON CONFLICT(key, hour) DO UPDATE SET fails = fails + 1`,
      ).bind(k, hour)),
      this.db.prepare('DELETE FROM register_fails WHERE hour < ?').bind(hour - 24),
    ]);
  }

  countActive() {
    return this.db.prepare("SELECT COUNT(*) AS n FROM devices WHERE status = 'active'").first('n');
  }

  register({ id, name, tokenHash, hwModel, firmware, now }) {
    return this.db.prepare(
      `INSERT INTO devices (id, name, status, token_hash, hw_model, firmware, created_at, approved_at)
       VALUES (?, ?, 'active', ?, ?, ?, ?, ?)
       ON CONFLICT(id) DO UPDATE SET name = excluded.name, status = 'active',
         token_hash = excluded.token_hash, token_once = NULL, code = NULL, poll_hash = NULL,
         hw_model = excluded.hw_model, firmware = excluded.firmware, approved_at = excluded.approved_at`,
    ).bind(id, name, tokenHash, hwModel, firmware, now, now).run();
  }

  // --- usage -------------------------------------------------------------

  deviceRequestsToday(device, now) {
    return this.db.prepare(
      'SELECT COALESCE(SUM(requests), 0) AS n FROM usage WHERE day = ? AND device = ?',
    ).bind(today(now), device).first('n');
  }

  recordChat({ device, model, provider, ok, chars, promptTokens, completionTokens, limits, now }) {
    const day = today(now);
    const stmts = [
      this.db.prepare(
        `INSERT INTO usage (day, device, model, provider, requests, errors, chars_out,
                            prompt_tokens, completion_tokens)
         VALUES (?, ?, ?, ?, 1, ?, ?, ?, ?)
         ON CONFLICT(day, device, model) DO UPDATE SET
           requests = requests + 1, errors = errors + excluded.errors,
           chars_out = chars_out + excluded.chars_out,
           prompt_tokens = prompt_tokens + excluded.prompt_tokens,
           completion_tokens = completion_tokens + excluded.completion_tokens`,
      ).bind(day, device, model, provider, ok ? 0 : 1, chars | 0,
        promptTokens | 0, completionTokens | 0),
    ];
    if (device && !device.startsWith('static:')) {
      stmts.push(this.db.prepare('UPDATE devices SET last_seen = ? WHERE id = ?').bind(now, device));
    }
    if (limits) {
      stmts.push(this.db.prepare(
        `INSERT INTO provider_limits (model, provider, limit_requests, remaining_requests,
           reset_requests, limit_tokens, remaining_tokens, reset_tokens, updated_at)
         VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
         ON CONFLICT(model) DO UPDATE SET
           provider = excluded.provider, limit_requests = excluded.limit_requests,
           remaining_requests = excluded.remaining_requests,
           reset_requests = excluded.reset_requests, limit_tokens = excluded.limit_tokens,
           remaining_tokens = excluded.remaining_tokens, reset_tokens = excluded.reset_tokens,
           updated_at = excluded.updated_at`,
      ).bind(limits.model, provider, limits.limitRequests, limits.remainingRequests,
        limits.resetRequests, limits.limitTokens, limits.remainingTokens,
        limits.resetTokens, now));
    }
    return this.db.batch(stmts);
  }

  countWorkerRequest(now) {
    return this.db.prepare(
      `INSERT INTO worker_requests (day, count) VALUES (?, 1)
       ON CONFLICT(day) DO UPDATE SET count = count + 1`,
    ).bind(today(now)).run();
  }

  async overview(now, days = 7) {
    const since = today(now - (days - 1) * 86400000);
    const [byDay, byDevice, byModel, limits, worker, totals] = await this.db.batch([
      this.db.prepare(
        `SELECT day, SUM(requests) AS requests, SUM(errors) AS errors,
                SUM(prompt_tokens + completion_tokens) AS tokens
           FROM usage WHERE day >= ? GROUP BY day ORDER BY day`,
      ).bind(since),
      this.db.prepare(
        `SELECT device, SUM(requests) AS requests, SUM(errors) AS errors,
                SUM(prompt_tokens + completion_tokens) AS tokens
           FROM usage WHERE day = ? GROUP BY device`,
      ).bind(today(now)),
      this.db.prepare(
        `SELECT model, provider, SUM(requests) AS requests, SUM(errors) AS errors,
                SUM(prompt_tokens) AS prompt_tokens, SUM(completion_tokens) AS completion_tokens
           FROM usage WHERE day = ? GROUP BY model, provider`,
      ).bind(today(now)),
      this.db.prepare('SELECT * FROM provider_limits ORDER BY model'),
      this.db.prepare('SELECT day, count FROM worker_requests WHERE day >= ? ORDER BY day').bind(since),
      this.db.prepare(
        `SELECT device, SUM(requests) AS requests, SUM(prompt_tokens) AS prompt_tokens,
                SUM(completion_tokens) AS completion_tokens
           FROM usage GROUP BY device`,
      ),
    ]);
    return {
      byDay: byDay.results,
      byDevice: byDevice.results,
      byModel: byModel.results,
      limits: limits.results,
      worker: worker.results,
      totals: totals.results,          // all time, per calculator
    };
  }
}
