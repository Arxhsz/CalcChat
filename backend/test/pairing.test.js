// Self-registration, multi-device auth, usage accounting, admin API and firmware.
import assert from 'node:assert/strict';
import { beforeEach, describe, it } from 'node:test';

import { handle } from '../src/index.js';
import { rateLimitHeaders } from '../src/providers.js';
import { resetLimits } from '../src/ratelimit.js';
import { FakeD1 } from './helpers/d1.js';

const ADMIN = 'admin-token-0123456789abcdefghijklmnop';
const DEV_A = 'a'.repeat(32);
const DEV_B = 'b'.repeat(32);
const ENROLL = '5e'.repeat(32);

function makeEnv(extra = {}) {
  return {
    DB: new FakeD1(),
    ADMIN_TOKEN: ADMIN,
    MOCK_ENABLED: '1',
    MOCK_DELAY_MS: '0',
    MODELS: JSON.stringify([{ id: 'mock', label: 'Mock', provider: 'mock' }]),
    DEFAULT_MODEL: 'mock',
    RATE_PER_MIN: '100',
    FREE_LIMITS: '{"workers_requests_per_day": 100000}',
    ENROLL_KEY: ENROLL,
    ...extra,
  };
}

function call(env, path, { method = 'GET', body, token, now } = {}) {
  const headers = { 'content-type': 'application/json' };
  if (token) headers.authorization = `Bearer ${token}`;
  const req = new Request(`https://gw.test${path}`, {
    method,
    headers,
    body: body === undefined ? undefined : JSON.stringify(body),
  });
  const waits = [];
  const ctx = { waitUntil: (p) => waits.push(p) };
  return handle(req, env, { ctx, now }).then(async (res) => ({ res, waits }));
}

async function jsonOf(p) {
  const { res, waits } = await p;
  const text = await res.text();
  await Promise.all(waits);
  return { status: res.status, body: text ? JSON.parse(text.trim().split('\n').pop()) : null, text };
}

// Register a calculator the normal way: name + the ESP32's enrollment key.
async function pair(env, id, name) {
  const r = await jsonOf(call(env, '/v1/pair/register', {
    method: 'POST', body: { device_id: id, name, key: ENROLL, model: 'esp32-s3', firmware: '0.2.2' },
  }));
  assert.equal(r.status, 200, r.text);
  assert.equal(r.body.name, name);
  assert.equal(r.body.token.length, 64);
  return r.body.token;
}

describe('registration and multiple calculators', () => {
  beforeEach(() => resetLimits());

  it('pairs a device, which can then chat; usage is counted per device', async () => {
    const env = makeEnv();
    const tokA = await pair(env, DEV_A, 'Kitchen CE');
    const tokB = await pair(env, DEV_B, 'School SE');
    assert.notEqual(tokA, tokB);

    for (const [tok, n] of [[tokA, 2], [tokB, 1]]) {
      for (let i = 0; i < n; i++) {
        const r = await jsonOf(call(env, '/v1/chat', {
          method: 'POST', token: tok, body: { messages: [{ role: 'user', content: 'hi' }] },
        }));
        assert.equal(r.status, 200);
        assert.match(r.text, /"type":"done"/);
      }
    }
    const ov = await jsonOf(call(env, '/v1/admin/overview', { token: ADMIN }));
    assert.equal(ov.status, 200);
    const per = Object.fromEntries(ov.body.usage.byDevice.map((r) => [r.device, r.requests]));
    assert.deepEqual(per, { [DEV_A]: 2, [DEV_B]: 1 });
    assert.equal(ov.body.devices.find((d) => d.id === DEV_A).name, 'Kitchen CE');
    assert.ok(ov.body.devices.find((d) => d.id === DEV_A).last_seen > 0);
    assert.ok(ov.body.usage.worker[0].count >= 3);
  });

  it('never stores device tokens in plaintext after collection', async () => {
    const env = makeEnv();
    const tok = await pair(env, DEV_A, 'x');
    const row = env.DB.db.prepare('SELECT * FROM devices WHERE id = ?').get(DEV_A);
    assert.equal(row.token_once, null);
    assert.notEqual(row.token_hash, tok);
    assert.equal(row.token_hash.length, 64);
  });

  it('revoke stops a registered device; the old code-approval endpoints are gone', async () => {
    const env = makeEnv();
    for (const p of ['/v1/pair/start', '/v1/pair/poll']) {
      assert.equal((await jsonOf(call(env, p, { method: 'POST', body: { device_id: DEV_B } }))).status, 404);
    }
    assert.equal((await jsonOf(call(env, '/v1/admin/pair', { method: 'POST', token: ADMIN, body: { code: 'AAA-AAA' } }))).status, 404);

    const tok = await pair(env, DEV_A, 'a');
    assert.equal((await jsonOf(call(env, '/v1/models', { token: tok }))).status, 200);
    await jsonOf(call(env, `/v1/admin/devices/${DEV_A}/revoke`, { method: 'POST', token: ADMIN }));
    assert.equal((await jsonOf(call(env, '/v1/models', { token: tok }))).status, 401);
  });

  it('setting up again replaces the old token', async () => {
    const env = makeEnv();
    const t1 = await pair(env, DEV_A, 'a');
    const t2 = await pair(env, DEV_A, 'a2');
    assert.equal((await jsonOf(call(env, '/v1/models', { token: t1 }))).status, 401);
    assert.equal((await jsonOf(call(env, '/v1/models', { token: t2 }))).status, 200);
  });

  it('enforces the per-device daily limit', async () => {
    const env = makeEnv({ DEVICE_DAILY_LIMIT: '2' });
    const tok = await pair(env, DEV_A, 'a');
    const send = () => jsonOf(call(env, '/v1/chat', {
      method: 'POST', token: tok, body: { messages: [{ role: 'user', content: 'hi' }] },
    }));
    assert.equal((await send()).status, 200);
    assert.equal((await send()).status, 200);
    const third = await send();
    assert.equal(third.status, 429);
    assert.match(third.body.message, /Daily limit/);
  });

  it('admin API needs the admin token', async () => {
    const env = makeEnv();
    assert.equal((await jsonOf(call(env, '/v1/admin/overview'))).status, 401);
    assert.equal((await jsonOf(call(env, '/v1/admin/overview', { token: 'x'.repeat(40) }))).status, 401);
    const weak = makeEnv({ ADMIN_TOKEN: 'short' });
    assert.equal((await jsonOf(call(weak, '/v1/admin/overview', { token: 'short' }))).status, 401);
  });

  it('static DEVICE_TOKENS still work alongside registered devices', async () => {
    const env = makeEnv({ DEVICE_TOKENS: 'bench:bench-token-0123456789' });
    const r = await jsonOf(call(env, '/v1/chat', {
      method: 'POST', token: 'bench-token-0123456789',
      body: { messages: [{ role: 'user', content: 'hi' }] },
    }));
    assert.equal(r.status, 200);
    const ov = await jsonOf(call(env, '/v1/admin/overview', { token: ADMIN }));
    assert.equal(ov.body.usage.byDevice[0].device, 'static:bench');
  });
});

describe('provider limits', () => {
  it('reads Groq-style rate limit headers', () => {
    const h = new Headers({
      'x-ratelimit-limit-requests': '1000',
      'x-ratelimit-remaining-requests': '998',
      'x-ratelimit-reset-requests': '2m52s',
      'x-ratelimit-limit-tokens': '8000',
      'x-ratelimit-remaining-tokens': '7400',
      'x-ratelimit-reset-tokens': '4.5s',
    });
    assert.deepEqual(rateLimitHeaders(h, 'm'), {
      model: 'm', limitRequests: 1000, remainingRequests: 998, resetRequests: '2m52s',
      limitTokens: 8000, remainingTokens: 7400, resetTokens: '4.5s',
    });
    assert.equal(rateLimitHeaders(new Headers(), 'm'), null);
  });

  it('records limits and token usage from a streamed Groq reply', async () => {
    resetLimits();
    const env = makeEnv({
      GROQ_API_KEY: 'gsk_test',
      MODELS: JSON.stringify([{ id: 'fast', label: 'Groq', provider: 'groq', model: 'g-small' }]),
      DEFAULT_MODEL: 'fast',
      DEVICE_TOKENS: 'bench:bench-token-0123456789',
    });
    let sentBody = null;
    const fetchFn = async (url, init) => {
      sentBody = JSON.parse(init.body);
      const sse = [
        { choices: [{ delta: { content: 'Hi' } }] },
        { choices: [{ delta: {}, finish_reason: 'stop' }], x_groq: { usage: { prompt_tokens: 12, completion_tokens: 3 } } },
      ].map((e) => `data: ${JSON.stringify(e)}\n\n`).join('') + 'data: [DONE]\n\n';
      return new Response(sse, {
        headers: {
          'content-type': 'text/event-stream',
          'x-ratelimit-limit-requests': '1000', 'x-ratelimit-remaining-requests': '999',
          'x-ratelimit-limit-tokens': '8000', 'x-ratelimit-remaining-tokens': '7985',
        },
      });
    };
    const req = new Request('https://gw.test/v1/chat', {
      method: 'POST',
      headers: { authorization: 'Bearer bench-token-0123456789', 'content-type': 'application/json' },
      body: JSON.stringify({ messages: [{ role: 'user', content: 'hi' }] }),
    });
    const waits = [];
    const res = await handle(req, env, { fetch: fetchFn, ctx: { waitUntil: (p) => waits.push(p) } });
    assert.match(await res.text(), /"done"/);
    await Promise.all(waits);
    assert.deepEqual(sentBody.stream_options, { include_usage: true });
    const lim = env.DB.db.prepare('SELECT * FROM provider_limits').get();
    assert.equal(lim.remaining_requests, 999);
    assert.equal(lim.limit_tokens, 8000);
    const u = env.DB.db.prepare('SELECT * FROM usage').get();
    assert.equal(u.prompt_tokens, 12);
    assert.equal(u.completion_tokens, 3);
  });
});

describe('firmware', () => {
  const manifest = {
    calc: { version: '0.2.0', size: 4, sha256: 'ab'.repeat(32), file: 'calcchat-calc-0.2.0.bin' },
  };
  const assets = {
    fetch: async (u) => {
      const p = new URL(typeof u === 'string' ? u : u.url).pathname;
      if (p === '/firmware/manifest.json') return Response.json(manifest);
      if (p === '/firmware/calcchat-calc-0.2.0.bin') {
        return new Response(new Uint8Array([1, 2, 3, 4]), { headers: { 'content-length': '4' } });
      }
      return new Response('nf', { status: 404 });
    },
  };

  it('serves the manifest and image only to authenticated devices', async () => {
    resetLimits();
    const env = makeEnv({ ASSETS: assets, DEVICE_TOKENS: 'bench:bench-token-0123456789' });
    assert.equal((await jsonOf(call(env, '/v1/firmware/latest?variant=calc'))).status, 401);
    const m = await jsonOf(call(env, '/v1/firmware/latest?variant=calc', { token: 'bench-token-0123456789' }));
    assert.equal(m.status, 200);
    assert.equal(m.body.path, '/v1/firmware/image/calcchat-calc-0.2.0.bin');
    const none = await jsonOf(call(env, '/v1/firmware/latest?variant=se', { token: 'bench-token-0123456789' }));
    assert.equal(none.status, 404);
    const { res } = await call(env, m.body.path, { token: 'bench-token-0123456789' });
    assert.equal(res.status, 200);
    assert.deepEqual([...new Uint8Array(await res.arrayBuffer())], [1, 2, 3, 4]);
    const evil = await jsonOf(call(env, '/v1/firmware/image/..%2Fadmin.html', { token: 'bench-token-0123456789' }));
    assert.equal(evil.status, 404);
  });
});

describe('CORS and GitHub releases', () => {
  it('answers CORS preflight only for allowed origins', async () => {
    const env = makeEnv({ ALLOWED_ORIGINS: 'https://arxhsz.github.io' });
    const pre = await handle(new Request('https://gw.test/v1/admin/overview', {
      method: 'OPTIONS', headers: { origin: 'https://arxhsz.github.io' },
    }), env, {});
    assert.equal(pre.status, 204);
    assert.equal(pre.headers.get('access-control-allow-origin'), 'https://arxhsz.github.io');
    const evil = await handle(new Request('https://gw.test/v1/admin/overview', {
      method: 'OPTIONS', headers: { origin: 'https://evil.example' },
    }), env, {});
    assert.equal(evil.headers.get('access-control-allow-origin'), null);
  });

  it('serves firmware from the latest GitHub release', async () => {
    resetLimits();
    const sha = 'cd'.repeat(32);
    const calls = [];
    const fetchFn = async (url) => {
      calls.push(String(url));
      if (String(url) === 'https://api.github.com/repos/Arxhsz/CalcChat/releases/latest') {
        return Response.json({ tag_name: 'v0.2.1', assets: [
          { name: 'manifest.json', browser_download_url: 'https://dl.test/manifest.json' },
          { name: 'calcchat-calc-0.2.1.bin', browser_download_url: 'https://dl.test/calc.bin' },
        ] });
      }
      if (String(url) === 'https://dl.test/manifest.json') {
        return Response.json({ calc: { version: '0.2.1', size: 3, sha256: sha, file: 'calcchat-calc-0.2.1.bin' } });
      }
      if (String(url) === 'https://dl.test/calc.bin') {
        return new Response(new Uint8Array([7, 8, 9]), { headers: { 'content-length': '3' } });
      }
      return new Response('nf', { status: 404 });
    };
    const env = makeEnv({ GITHUB_REPO: 'Arxhsz/CalcChat', DEVICE_TOKENS: 'bench:bench-token-0123456789' });
    const get = (p) => handle(new Request(`https://gw.test${p}`, {
      headers: { authorization: 'Bearer bench-token-0123456789' },
    }), env, { fetch: fetchFn });
    const m = await (await get('/v1/firmware/latest?variant=calc')).json();
    assert.equal(m.version, '0.2.1');
    assert.equal(m.source, 'github');
    const img = await get(m.path);
    assert.equal(img.status, 200);
    assert.equal(img.headers.get('content-length'), '3');
    assert.deepEqual([...new Uint8Array(await img.arrayBuffer())], [7, 8, 9]);
    assert.ok(calls.every((u) => u.startsWith('https://api.github.com/') || u.startsWith('https://dl.test/')));
  });
});

describe('self-registration: name + enrollment key, or setup PIN', () => {
  async function pin(env) {
    return (await jsonOf(call(env, '/v1/admin/setup-pin', { token: ADMIN }))).body.pin;
  }
  const reg = (env, body, ip = '1.2.3.4') => {
    const req = new Request('https://gw.test/v1/pair/register', {
      method: 'POST',
      headers: { 'content-type': 'application/json', 'cf-connecting-ip': ip },
      body: JSON.stringify(body),
    });
    return handle(req, env, {}).then(async (res) => ({ status: res.status, body: JSON.parse((await res.text()).trim()) }));
  };

  it('registers with the right PIN and the token works', async () => {
    resetLimits();
    const env = makeEnv();
    const p = await pin(env);
    assert.match(p, /^\d{8}$/);
    const r = await reg(env, { device_id: DEV_A, name: 'Kitchen CE', pin: p, model: 'esp32-s3', firmware: '0.2.2' });
    assert.equal(r.status, 200);
    assert.equal(r.body.name, 'Kitchen CE');
    assert.equal((await jsonOf(call(env, '/v1/models', { token: r.body.token }))).status, 200);
    const ov = await jsonOf(call(env, '/v1/admin/overview', { token: ADMIN }));
    assert.equal(ov.body.devices[0].name, 'Kitchen CE');
    // The PIN is never stored next to a plaintext token.
    const row = env.DB.db.prepare('SELECT token_once FROM devices').get();
    assert.equal(row.token_once, null);
  });

  it('locks an address after 5 wrong PINs, even for the right one', async () => {
    resetLimits();
    const env = makeEnv();
    const p = await pin(env);
    for (let i = 0; i < 5; i++) {
      const r = await reg(env, { device_id: DEV_A, name: 'x', pin: '00000000' });
      assert.equal(r.status, 401);
    }
    const locked = await reg(env, { device_id: DEV_A, name: 'x', pin: p });
    assert.equal(locked.status, 429);
    // Another address is unaffected.
    assert.equal((await reg(env, { device_id: DEV_B, name: 'y', pin: p }, '5.6.7.8')).status, 200);
  });

  it('locks everyone after 30 wrong PINs in an hour', async () => {
    resetLimits();
    const env = makeEnv();
    const p = await pin(env);
    for (let i = 0; i < 30; i++) await reg(env, { device_id: DEV_A, name: 'x', pin: '11111111' }, `10.0.${i}.1`);
    assert.equal((await reg(env, { device_id: DEV_B, name: 'y', pin: p }, '9.9.9.9')).status, 429);
  });

  it('caps the number of calculators and lets the owner change the PIN', async () => {
    resetLimits();
    const env = makeEnv({ MAX_DEVICES: '1' });
    const p = await pin(env);
    assert.equal((await reg(env, { device_id: DEV_A, name: 'a', pin: p })).status, 200);
    assert.equal((await reg(env, { device_id: DEV_A, name: 'a again', pin: p })).status, 200); // re-setup
    assert.equal((await reg(env, { device_id: DEV_B, name: 'b', pin: p }, '2.2.2.2')).status, 429);
    const np = (await jsonOf(call(env, '/v1/admin/setup-pin', { method: 'POST', token: ADMIN }))).body.pin;
    assert.notEqual(np, p);
    assert.equal((await reg(env, { device_id: DEV_A, name: 'a', pin: p }, '3.3.3.3')).status, 401);
    assert.equal((await jsonOf(call(env, '/v1/admin/setup-pin', { token: 'nope-nope-nope-nope' }))).status, 401);
  });

  it('needs a name and a valid device id', async () => {
    resetLimits();
    const env = makeEnv();
    const p = await pin(env);
    assert.equal((await reg(env, { device_id: DEV_A, name: '', pin: p })).status, 400);
    assert.equal((await reg(env, { device_id: 'zz', name: 'a', pin: p })).status, 400);
  });

  it('registers with just a name when the ESP32 has the enrollment key', async () => {
    resetLimits();
    const KEY = 'ab'.repeat(32);
    const env = makeEnv({ ENROLL_KEY: KEY });
    const r = await reg(env, { device_id: DEV_A, name: 'Auto CE', key: KEY });
    assert.equal(r.status, 200);
    assert.equal(r.body.name, 'Auto CE');
    assert.equal((await jsonOf(call(env, '/v1/models', { token: r.body.token }))).status, 200);
  });

  it('refuses a wrong or missing key and counts it like a wrong PIN', async () => {
    resetLimits();
    const KEY = 'cd'.repeat(32);
    const env = makeEnv({ ENROLL_KEY: KEY });
    assert.equal((await reg(env, { device_id: DEV_A, name: 'x' })).status, 401);          // no key, no PIN
    for (let i = 0; i < 5; i++) {
      const r = await reg(env, { device_id: DEV_A, name: 'x', key: 'ef'.repeat(32) });
      assert.equal(r.status, 401);
      assert.match(JSON.stringify(r.body), /server key/);
    }
    assert.equal((await reg(env, { device_id: DEV_A, name: 'x', key: KEY })).status, 429); // locked out
    // A server without ENROLL_KEY never accepts a key.
    resetLimits();
    const bare = makeEnv({ ENROLL_KEY: '' });
    assert.equal((await reg(bare, { device_id: DEV_A, name: 'x', key: '' + KEY })).status, 401);
  });

  it('names are unique (ignoring case), at setup and on rename', async () => {
    resetLimits();
    const env = makeEnv();
    assert.equal((await reg(env, { device_id: DEV_A, name: 'Desk CE', key: ENROLL })).status, 200);
    const dup = await reg(env, { device_id: DEV_B, name: 'desk ce', key: ENROLL }, '2.2.2.2');
    assert.equal(dup.status, 409);
    assert.equal(dup.body.code, 'name_taken');
    assert.equal((await reg(env, { device_id: DEV_B, name: 'Desk SE', key: ENROLL }, '2.2.2.2')).status, 200);
    // The same calculator may keep its own name when it sets up again.
    assert.equal((await reg(env, { device_id: DEV_A, name: 'DESK CE', key: ENROLL })).status, 200);
    const ren = await jsonOf(call(env, `/v1/admin/devices/${DEV_B}/rename`, { method: 'POST', token: ADMIN, body: { name: 'Desk CE' } }));
    assert.equal(ren.status, 409);
  });
});

describe('kick and block', () => {
  const reg = (env, body, ip = '1.2.3.4') => jsonOf(call(env, '/v1/pair/register', { method: 'POST', body }));
  const chat = (env, tok) => jsonOf(call(env, '/v1/chat', {
    method: 'POST', token: tok, body: { messages: [{ role: 'user', content: 'hi' }] },
  }));
  const act = (env, id, a) => jsonOf(call(env, `/v1/admin/devices/${id}/${a}`, { method: 'POST', token: ADMIN }));

  it('a kicked calculator is told so, and can rejoin', async () => {
    resetLimits();
    const env = makeEnv();
    const tok = await pair(env, DEV_A, 'Kicked CE');
    assert.equal((await act(env, DEV_A, 'kick')).status, 200);
    const r = await chat(env, tok);
    assert.equal(r.status, 401);
    assert.equal(r.body.code, 'removed');
    const back = await reg(env, { device_id: DEV_A, name: 'Kicked CE', key: ENROLL });
    assert.equal(back.status, 200);
    assert.equal((await chat(env, back.body.token)).status, 200);
    assert.equal((await chat(env, tok)).status, 401);          // the old token stays dead
  });

  it('a blocked calculator cannot rejoin until unblocked; its name stays reserved', async () => {
    resetLimits();
    const env = makeEnv();
    const tok = await pair(env, DEV_A, 'Bad CE');
    await act(env, DEV_A, 'block');
    const r = await chat(env, tok);
    assert.equal(r.status, 403);
    assert.equal(r.body.code, 'blocked');
    const again = await reg(env, { device_id: DEV_A, name: 'Bad CE', key: ENROLL });
    assert.equal(again.status, 403);
    assert.equal((await reg(env, { device_id: DEV_B, name: 'bad ce', key: ENROLL })).status, 409);
    await act(env, DEV_A, 'unblock');
    assert.equal((await reg(env, { device_id: DEV_A, name: 'Bad CE', key: ENROLL })).status, 200);
  });
});
