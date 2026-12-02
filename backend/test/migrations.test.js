// Migrations on a database that already has data.
import assert from 'node:assert/strict';
import fs from 'node:fs';
import { DatabaseSync } from 'node:sqlite';
import { it } from 'node:test';

const sql = (f) => fs.readFileSync(new URL(`../migrations/${f}`, import.meta.url), 'utf8');

it('0003 keeps duplicate names working (renamed) and maps old statuses', () => {
  const db = new DatabaseSync(':memory:');
  db.exec(sql('0001_init.sql'));
  db.exec(sql('0002_register.sql'));
  const ins = db.prepare('INSERT INTO devices (id, name, status, created_at) VALUES (?, ?, ?, 0)');
  ins.run('a'.repeat(32), 'Test CE', 'active');
  ins.run('b'.repeat(32), 'test ce', 'active');
  ins.run('c'.repeat(32), 'Old', 'revoked');
  ins.run('d'.repeat(32), '', 'pending');
  db.exec(sql('0003_names_status.sql'));
  const rows = db.prepare('SELECT id, name, status FROM devices ORDER BY id').all().map((r) => ({ ...r }));
  assert.deepEqual(rows.map((r) => [r.name, r.status]), [
    ['Test CE', 'active'], ['test ce (bbbb)', 'active'], ['Old', 'removed'],
  ]);
  assert.throws(() => ins.run('e'.repeat(32), 'TEST CE', 'active'), /UNIQUE/);
});
