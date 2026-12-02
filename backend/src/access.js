// Cloudflare Access login for the owner dashboard (admin Worker).
//
// Cloudflare Access sits in front of the dashboard: you log in with
// Cloudflare (one-time code to your email, or GitHub/Google), and Access
// adds a signed token (Cf-Access-Jwt-Assertion, RS256) to every request.
// This module checks that token itself too, so the dashboard stays closed
// even if Access were switched off by mistake. It fails closed: without
// ACCESS_TEAM and ACCESS_AUD nothing is allowed.
//
//   ACCESS_TEAM   your Zero Trust team name (<team>.cloudflareaccess.com)
//   ACCESS_AUD    the Access application's AUD tag
//   ADMIN_EMAILS  optional, comma-separated emails allowed in (extra check)

import { GatewayError } from './errors.js';

let certs = { team: '', at: 0, keys: new Map() };

function b64urlBytes(s) {
  const b = atob(s.replace(/-/g, '+').replace(/_/g, '/') + '==='.slice((s.length + 3) % 4));
  return Uint8Array.from(b, (c) => c.charCodeAt(0));
}

const json = (s) => JSON.parse(new TextDecoder().decode(b64urlBytes(s)));

async function key(team, kid, fetchFn, now) {
  if (certs.team !== team || now - certs.at > 3600000 || !certs.keys.has(kid)) {
    const r = await fetchFn(`https://${team}.cloudflareaccess.com/cdn-cgi/access/certs`);
    if (!r.ok) throw new GatewayError('auth', 'Could not fetch Cloudflare Access keys.');
    const { keys = [] } = await r.json();
    const map = new Map();
    for (const k of keys) {
      if (k.kty !== 'RSA' || !k.kid) continue;
      map.set(k.kid, await crypto.subtle.importKey('jwk', k,
        { name: 'RSASSA-PKCS1-v1_5', hash: 'SHA-256' }, false, ['verify']));
    }
    certs = { team, at: now, keys: map };
  }
  return certs.keys.get(kid);
}

// Returns { email } for a valid Access login, else throws GatewayError('auth').
export async function verifyAccess(request, env, { fetchFn = fetch, now = Date.now() } = {}) {
  const team = String(env.ACCESS_TEAM || '').trim().toLowerCase();
  const aud = String(env.ACCESS_AUD || '').trim();
  if (!/^[a-z0-9-]+$/.test(team) || !aud) {
    throw new GatewayError('auth', 'Cloudflare Access is not set up for this dashboard yet.');
  }
  const token = request.headers.get('cf-access-jwt-assertion') || '';
  const parts = token.split('.');
  if (parts.length !== 3) throw new GatewayError('auth', 'Log in with Cloudflare Access.');
  let head, body;
  try {
    head = json(parts[0]);
    body = json(parts[1]);
  } catch {
    throw new GatewayError('auth', 'Bad Access token.');
  }
  if (head.alg !== 'RS256' || !head.kid) throw new GatewayError('auth', 'Bad Access token.');
  const k = await key(team, head.kid, fetchFn, now);
  const ok = k && await crypto.subtle.verify('RSASSA-PKCS1-v1_5', k, b64urlBytes(parts[2]),
    new TextEncoder().encode(`${parts[0]}.${parts[1]}`));
  if (!ok) throw new GatewayError('auth', 'Bad Access token.');
  const auds = Array.isArray(body.aud) ? body.aud : [body.aud];
  if (!auds.includes(aud)) throw new GatewayError('auth', 'Access token is for another app.');
  if (body.iss !== `https://${team}.cloudflareaccess.com`) throw new GatewayError('auth', 'Bad Access issuer.');
  if (!(body.exp * 1000 > now) || (body.nbf && body.nbf * 1000 > now + 60000)) {
    throw new GatewayError('auth', 'Access login expired. Reload the page.');
  }
  const email = String(body.email || '').toLowerCase();
  const allowed = String(env.ADMIN_EMAILS || '').toLowerCase().split(',').map((s) => s.trim()).filter(Boolean);
  if (allowed.length && !allowed.includes(email)) throw new GatewayError('auth', 'This account is not allowed.');
  return { email };
}
