// Owner dashboard: Cloudflare Access check and the admin Worker.
import assert from 'node:assert/strict';
import { describe, it } from 'node:test';

import { verifyAccess } from '../src/access.js';
import { handleAdmin } from '../src/admin-worker.js';

const TEAM = 'calcteam';
const AUD = 'aud-tag-123';
const b64u = (bytes) => Buffer.from(bytes).toString('base64url');

async function keys() {
  const pair = await crypto.subtle.generateKey(
    { name: 'RSASSA-PKCS1-v1_5', modulusLength: 2048, publicExponent: new Uint8Array([1, 0, 1]), hash: 'SHA-256' },
    true, ['sign', 'verify']);
  const jwk = { ...(await crypto.subtle.exportKey('jwk', pair.publicKey)), kid: 'k1', alg: 'RS256', use: 'sig' };
  return { pair, jwk };
}

async function jwt(pair, claims, kid = 'k1') {
  const head = b64u(Buffer.from(JSON.stringify({ alg: 'RS256', kid, typ: 'JWT' })));
  const body = b64u(Buffer.from(JSON.stringify(claims)));
  const sig = await crypto.subtle.sign('RSASSA-PKCS1-v1_5', pair.privateKey, new TextEncoder().encode(`${head}.${body}`));
  return `${head}.${body}.${b64u(new Uint8Array(sig))}`;
}

const K = await keys();
const fetchFn = async (url) => {
  assert.equal(url, `https://${TEAM}.cloudflareaccess.com/cdn-cgi/access/certs`);
  return new Response(JSON.stringify({ keys: [K.jwk] }));
};
const now = Date.now();
const good = { aud: [AUD], iss: `https://${TEAM}.cloudflareaccess.com`, exp: Math.floor(now / 1000) + 600, email: 'Owner@Example.com' };
const env = { ACCESS_TEAM: TEAM, ACCESS_AUD: AUD, ADMIN_EMAILS: 'owner@example.com', ADMIN_TOKEN: 't'.repeat(32) };
const req = (path, token, init = {}) => new Request(`https://admin.test${path}`, {
  ...init, headers: { ...(token ? { 'cf-access-jwt-assertion': token } : {}), ...(init.headers || {}) },
});

describe('Cloudflare Access check', () => {
  it('accepts a valid login for the right app and email', async () => {
    const who = await verifyAccess(req('/', await jwt(K.pair, good)), env, { fetchFn, now });
    assert.equal(who.email, 'owner@example.com');
  });

  it('refuses everything until Access is configured', async () => {
    await assert.rejects(verifyAccess(req('/', await jwt(K.pair, good)), { ...env, ACCESS_AUD: '' }, { fetchFn, now }), /not set up/);
  });

  it('refuses missing, forged, expired, wrong-app and wrong-email tokens', async () => {
    const bad = async (claims, opts = {}) => assert.rejects(
      verifyAccess(req('/', opts.raw ?? await jwt(opts.pair ?? K.pair, claims)), env, { fetchFn, now }));
    await bad(good, { raw: '' });
    const other = await keys();
    await bad(good, { pair: other.pair });                                   // signed by another key
    await bad({ ...good, exp: Math.floor(now / 1000) - 5 });                 // expired
    await bad({ ...good, aud: ['another-app'] });                            // another Access app
    await bad({ ...good, iss: 'https://evil.cloudflareaccess.com' });
    await bad({ ...good, email: 'someone@else.com' });                       // not in ADMIN_EMAILS
  });
});

describe('admin Worker', () => {
  const calls = [];
  const wenv = {
    ...env,
    ASSETS: { fetch: async () => new Response('<html>dash</html>', { headers: { 'content-type': 'text/html' } }) },
    GATEWAY: {
      fetch: async (r) => {
        calls.push({ url: r.url, method: r.method, auth: r.headers.get('authorization'), body: await r.text() });
        return Response.json({ ok: true });
      },
    },
  };
  const deps = { fetchFn, now };

  it('shows a login page without Access, and the dashboard with it', async () => {
    const no = await handleAdmin(req('/'), wenv, deps);
    assert.equal(no.status, 401);
    assert.match(await no.text(), /Log in with Cloudflare/);
    const yes = await handleAdmin(req('/', await jwt(K.pair, good)), wenv, deps);
    assert.equal(yes.status, 200);
    assert.equal(yes.headers.get('x-frame-options'), 'DENY');
  });

  it('forwards only known admin calls, adding the admin token itself', async () => {
    const t = await jwt(K.pair, good);
    const id = 'a'.repeat(32);
    assert.equal((await handleAdmin(req(`/api/devices/${id}/kick`, t, { method: 'POST', body: '{}' }), wenv, deps)).status, 200);
    assert.deepEqual(calls.at(-1), { url: `https://gateway/v1/admin/devices/${id}/kick`, method: 'POST', auth: `Bearer ${'t'.repeat(32)}`, body: '{}' });
    assert.equal((await handleAdmin(req('/api/devices/zz/kick', t, { method: 'POST' }), wenv, deps)).status, 404);
    assert.equal((await handleAdmin(req('/api/../v1/chat', t), wenv, deps)).status, 404);
    const n = calls.length;
    const cross = await handleAdmin(req(`/api/devices/${id}/block`, t, { method: 'POST', headers: { origin: 'https://evil.example' } }), wenv, deps);
    assert.equal(cross.status, 403);
    assert.equal(calls.length, n);
    const api401 = await handleAdmin(req('/api/overview'), wenv, deps);
    assert.equal(api401.status, 401);
  });
});
