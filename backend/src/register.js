// Self-registration: the calculator sends its name, and its ESP32 proves it
// belongs to the owner, then gets its own device token back immediately.
// No website, no code to type.
//
// Proof, either of:
// - the enrollment key (ENROLL_KEY secret, 64 hex). The owner's own firmware
//   builds carry it (backend/.enroll-key, baked in at flash time and kept in
//   NVS through factory resets). It is never in the public repo or release
//   images, so the user only picks Wi-Fi and a name.
// - the owner's 8-digit setup PIN (fallback for an ESP32 without the key).
//
// Security (the firmware and gateway URL are public, so the key/PIN is what
// keeps strangers out):
// - 8-digit PIN, compared in constant time, stored in D1 (settings), shown
//   and changeable only on the admin dashboard.
// - Wrong PINs are counted in D1 per hour: 5 per network address, 30 for
//   everyone together. Past either limit registration answers 429 until
//   the hour ends, even for the right PIN, so guessing 10^8 PINs is hopeless.
// - At most MAX_DEVICES active calculators (default 10).

import { GatewayError } from './errors.js';
import { randomHex, sha256Hex } from './store.js';

export const PIN_LEN = 8;
const IP_FAILS = 5;
const GLOBAL_FAILS = 30;
const DEVICE_ID = /^[0-9a-f]{32}$/;
const clean = (v, n) => String(v ?? '').replace(/[^\x20-\x7e]/g, '').trim().slice(0, n);

export function newPin() {
  const b = crypto.getRandomValues(new Uint32Array(2));
  // 10^8 values: two draws, rejection-free enough for a PIN (bias < 1e-9).
  const n = (BigInt(b[0]) << 32n | BigInt(b[1])) % 100000000n;
  return n.toString().padStart(PIN_LEN, '0');
}

export async function setupPin(store) {
  let pin = await store.setting('setup_pin');
  if (!pin) {
    pin = newPin();
    await store.putSetting('setup_pin', pin);
  }
  return pin;
}

function sameText(a, b) {
  const x = new TextEncoder().encode(a);
  const y = new TextEncoder().encode(b);
  let diff = x.length ^ y.length;
  for (let i = 0; i < Math.max(x.length, y.length); i++) diff |= (x[i] ?? 0) ^ (y[i] ?? 0);
  return diff === 0;
}

export async function register(body, store, env, ip, now = Date.now()) {
  const id = String(body?.device_id || '');
  const pin = String(body?.pin ?? '').replace(/\D/g, '');
  const key = String(body?.key ?? '').trim().toLowerCase();
  const name = clean(body?.name, 32);
  if (!DEVICE_ID.test(id)) throw new GatewayError('bad_request', 'Bad device id.');
  if (!name) throw new GatewayError('bad_request', 'Give the calculator a name.');

  const hour = Math.floor(now / 3600000);
  const ipKey = `ip:${(await sha256Hex(`calcchat:${ip}`)).slice(0, 24)}`;
  const f = await store.fails([ipKey, 'global'], hour);
  const wait = 60 - Math.floor((now % 3600000) / 60000);
  if ((f[ipKey] ?? 0) >= IP_FAILS || (f.global ?? 0) >= GLOBAL_FAILS) {
    throw new GatewayError('rate_limited', `Too many failed setups. Try again in ${wait} min.`,
      { retryAfter: wait * 60 });
  }

  if (key) {
    const enroll = String(env.ENROLL_KEY ?? '').trim().toLowerCase();
    if (!/^[0-9a-f]{64}$/.test(enroll) || !sameText(key, enroll)) {
      await store.addFail([ipKey, 'global'], hour);
      throw new GatewayError('auth', enroll
        ? 'This ESP32\'s server key does not match. Use the setup PIN, or flash it again.'
        : 'This server has no enrollment key. Use the setup PIN.');
    }
  } else if (!pin) {
    throw new GatewayError('auth', 'Enter the setup PIN.');
  } else if (pin.length !== PIN_LEN || !sameText(pin, await setupPin(store))) {
    await store.addFail([ipKey, 'global'], hour);
    const left = IP_FAILS - (f[ipKey] ?? 0) - 1;
    throw new GatewayError('auth', left > 0
      ? `Wrong setup PIN. ${left} ${left === 1 ? 'try' : 'tries'} left this hour.`
      : `Wrong setup PIN. Locked for ${wait} min.`);
  }

  const existing = await store.device(id);
  if (existing?.status === 'blocked') {
    throw new GatewayError('blocked', 'This calculator was blocked by the server owner.');
  }
  if (await store.nameTaken(name, id)) {
    throw new GatewayError('name_taken', `"${name}" is already used by another calculator. Pick another name.`);
  }
  const max = Number(env.MAX_DEVICES) || 10;
  if (!(existing?.status === 'active') && (await store.countActive()) >= max) {
    throw new GatewayError('quota', `This server already has ${max} calculators. Remove one on the dashboard.`);
  }

  const token = randomHex(32);
  await store.register({
    id,
    name,
    tokenHash: await sha256Hex(token),
    hwModel: clean(body?.model, 24),
    firmware: clean(body?.firmware, 16),
    now,
  });
  return { token, name };
}
