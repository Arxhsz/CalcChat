// Minimal Cloudflare D1 stand-in backed by Node's built-in SQLite, so the
// gateway's real SQL runs in tests.
import { readFileSync } from 'node:fs';
import { DatabaseSync } from 'node:sqlite';

class Stmt {
  constructor(db, sql, args = []) {
    this.db = db;
    this.sql = sql;
    this.args = args;
  }

  bind(...args) {
    return new Stmt(this.db, this.sql, args.map((a) => (a === undefined ? null : a)));
  }

  async first(col) {
    const row = this.db.prepare(this.sql).get(...this.args);
    if (!row) return null;
    const plain = { ...row };
    return col ? plain[col] : plain;
  }

  async all() {
    return { results: this.db.prepare(this.sql).all(...this.args).map((r) => ({ ...r })) };
  }

  async run() {
    const r = this.db.prepare(this.sql).run(...this.args);
    return { meta: { changes: Number(r.changes) } };
  }

  isRead() {
    return /^\s*SELECT/i.test(this.sql);
  }
}

export class FakeD1 {
  constructor(migration = new URL('../../migrations/0001_init.sql', import.meta.url)) {
    this.db = new DatabaseSync(':memory:');
    this.db.exec(readFileSync(migration, 'utf8'));
  }

  prepare(sql) {
    return new Stmt(this.db, sql);
  }

  async batch(stmts) {
    this.db.exec('BEGIN');
    try {
      const out = [];
      for (const s of stmts) out.push(s.isRead() ? await s.all() : await s.run());
      this.db.exec('COMMIT');
      return out;
    } catch (e) {
      this.db.exec('ROLLBACK');
      throw e;
    }
  }
}
