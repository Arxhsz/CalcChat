// Pairing: a calculator asks for a short code, the owner approves it on the
// dashboard, and the calculator collects its own device token. No secret
// ever has to be typed on the calculator.

import { GatewayError } from './errors.js';
import { randomHex, sha256Hex } from './store.js';

export const CODE_TTL_MS = 10 * 60 * 1000;
const MAX_PENDING = 20;
// No 0/O, 1/I/L: the code is read off a small screen.
const ALPHABET = 'ABCDEFGHJKMNPQRSTUVWXYZ23456789';

export function newCode() {
  const b = crypto.getRandomValues(new Uint8Array(6));
  let s = '';
  for (let i = 0; i < 6; i++) s += ALPHABET[b[i] % ALPHABET.length];
  return `${s.slice(0, 3)}-${s.slice(3)}`;
}

const DEVICE_ID = /^[0-9a-f]{32}$/;
const clean = (v, n) => String(v ?? '').replace(/[^\x20-\x7e]/g, '').slice(0, n);

export async function pairStart(body, store, now = Date.now()) {
  const id = String(body?.device_id || '');
  if (!DEVICE_ID.test(id)) throw new GatewayError('bad_request', 'Bad device id.');

  await store.dropExpiredPending(now);
  if ((await store.countPending(now)) >= MAX_PENDING) {
    throw new GatewayError('rate_limited', 'Too many pairing requests. Try later.', { retryAfter: 60 });
  }

  let code;
  for (let i = 0; i < 5 && !code; i++) {
    const c = newCode();
    if (!(await store.codeInUse(c, now))) code = c;
  }
  if (!code) throw new GatewayError('upstream', 'Could not make a code. Try again.');

  const pollSecret = randomHex(32);
  await store.startPairing({
    id,
    code,
    pollHash: await sha256Hex(pollSecret),
    expires: now + CODE_TTL_MS,
    hwModel: clean(body.model, 24),
    firmware: clean(body.firmware, 16),
    now,
  });
  return { code, poll_secret: pollSecret, expires_in: CODE_TTL_MS / 1000 };
}

export async function pairPoll(body, store, now = Date.now()) {
  const id = String(body?.device_id || '');
  const secret = String(body?.poll_secret || '');
  if (!DEVICE_ID.test(id) || secret.length !== 64) {
    throw new GatewayError('bad_request', 'Bad pairing poll.');
  }
  const row = await store.device(id);
  if (!row || !row.poll_hash || row.poll_hash !== await sha256Hex(secret)) {
    throw new GatewayError('not_found', 'Unknown pairing request.');
  }
  if (row.token_once) {
    await store.collected(id);
    return { status: 'approved', token: row.token_once, name: row.name };
  }
  if (row.status === 'denied') {
    await store.collected(id);
    return { status: 'denied' };
  }
  if (!row.code_expires || row.code_expires <= now) return { status: 'expired' };
  return { status: 'pending' };
}

// Dashboard actions.
export async function approve(store, id, name, now = Date.now()) {
  const row = await store.device(id);
  if (!row || !row.code || !row.code_expires || row.code_expires <= now) {
    throw new GatewayError('not_found', 'No pending request for that device (expired?).');
  }
  const token = randomHex(32);
  await store.approve(id, clean(name, 32) || `calc-${id.slice(0, 4)}`,
    await sha256Hex(token), token, now);
}
