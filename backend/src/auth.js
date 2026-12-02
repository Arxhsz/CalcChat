// Device and admin authentication.
//
// Devices: paired calculators have tokens in D1 (stored as SHA-256 only).
// DEVICE_TOKENS ("name:token,...") still works for bench tools and for
// gateways without a database; those devices are reported as "static:name".
// Admin: ADMIN_TOKEN secret, for the dashboard API.

import { GatewayError } from './errors.js';
import { sha256Hex } from './store.js';

async function sha256(text) {
  const d = await crypto.subtle.digest('SHA-256', new TextEncoder().encode(text));
  return new Uint8Array(d);
}

function equalBytes(a, b) {
  if (a.length !== b.length) return false;
  let diff = 0;
  for (let i = 0; i < a.length; i++) diff |= a[i] ^ b[i];
  return diff === 0;
}

export function parseTokens(raw) {
  const out = [];
  for (const entry of String(raw || '').split(',')) {
    const i = entry.indexOf(':');
    if (i <= 0) continue;
    const name = entry.slice(0, i).trim();
    const token = entry.slice(i + 1).trim();
    if (name && token.length >= 16) out.push({ name, token });
  }
  return out;
}

export function bearer(request) {
  const header = request.headers.get('authorization') || '';
  const m = /^Bearer\s+(\S+)$/i.exec(header);
  return m ? m[1] : null;
}

// Returns { id, name } or null. Static tokens are compared as SHA-256
// digests in constant time, checking every entry.
export async function authenticate(request, env, store) {
  const token = bearer(request);
  if (!token || token.length < 16 || token.length > 200) return null;

  const given = await sha256(token);
  let found = null;
  for (const { name, token: t } of parseTokens(env.DEVICE_TOKENS)) {
    if (equalBytes(given, await sha256(t)) && !found) found = name;
  }
  if (found) return { id: `static:${found}`, name: found };

  if (store) {
    const row = await store.deviceByTokenHash(await sha256Hex(token));
    if (row?.status === 'blocked') {
      throw new GatewayError('blocked', 'This calculator was blocked by the server owner.');
    }
    if (row && row.status !== 'active') {
      throw new GatewayError('removed', 'This calculator was removed from the server. Rejoin to use it again.');
    }
    if (row) return { id: row.id, name: row.name || row.id.slice(0, 8) };
  }
  return null;
}

export async function isAdmin(request, env) {
  const token = bearer(request);
  if (!token || !env.ADMIN_TOKEN || String(env.ADMIN_TOKEN).length < 24) return false;
  return equalBytes(await sha256(token), await sha256(String(env.ADMIN_TOKEN)));
}
