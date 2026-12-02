// CalcChat AI gateway (Cloudflare Worker).
// Calculators authenticate with their own device token (from pairing);
// provider keys never leave the Worker. See docs/gateway-api.md.

import { approveByCode, deviceAction, overview } from './admin.js';
import { authenticate, isAdmin } from './auth.js';
import { chatResponse, validateChat } from './chat.js';
import { LIMITS, VERSION, loadConfig } from './config.js';
import { GatewayError, errorResponse } from './errors.js';
import * as firmware from './firmware.js';
import { pairPoll, pairStart } from './pairing.js';
import { newPin, register, setupPin } from './register.js';
import { allow } from './ratelimit.js';
import { Store } from './store.js';

const json = (obj, status = 200) => new Response(JSON.stringify(obj) + '\n', {
  status,
  headers: { 'content-type': 'application/json', 'cache-control': 'no-store' },
});

async function readJson(request, { optional = false } = {}) {
  const len = Number(request.headers.get('content-length') || 0);
  if (len > LIMITS.maxBodyBytes) throw new GatewayError('bad_request', 'Request too large.');
  const text = await request.text();
  if (text.length > LIMITS.maxBodyBytes) throw new GatewayError('bad_request', 'Request too large.');
  if (optional && !text.trim()) return {};
  try {
    return JSON.parse(text);
  } catch {
    throw new GatewayError('bad_request', 'Body is not valid JSON.');
  }
}

function needStore(store) {
  if (!store) throw new GatewayError('provider_config', 'Gateway database (DB) is not configured.');
  return store;
}

const later = (ctx, p) => {
  const safe = Promise.resolve(p).catch((e) => console.error('background write failed', e));
  if (ctx?.waitUntil) ctx.waitUntil(safe);
  return safe;
};

// Browsers on these origins (e.g. the GitHub Pages site) may call the admin
// API. They still need the admin token; CORS only lets the page ask.
function corsHeaders(request, env) {
  const origin = request.headers.get('origin');
  const allowed = String(env.ALLOWED_ORIGINS || '').split(',').map((s) => s.trim()).filter(Boolean);
  if (!origin || !allowed.includes(origin)) return null;
  return {
    'access-control-allow-origin': origin,
    'access-control-allow-methods': 'GET, POST, OPTIONS',
    'access-control-allow-headers': 'authorization, content-type',
    'access-control-max-age': '600',
    vary: 'Origin',
  };
}

export async function handle(request, env, deps = {}) {
  const cors = new URL(request.url).pathname.startsWith('/v1/admin/') ? corsHeaders(request, env) : null;
  if (request.method === 'OPTIONS') {
    return new Response(null, { status: cors ? 204 : 404, headers: cors ?? {} });
  }
  const res = await route(request, env, deps);
  if (!cors) return res;
  const out = new Response(res.body, res);
  for (const [k, v] of Object.entries(cors)) out.headers.set(k, v);
  return out;
}

async function route(request, env, deps) {
  const url = new URL(request.url);
  const path = url.pathname;
  const fetchFn = deps.fetch ?? ((input, init) => fetch(input, init));
  const ctx = deps.ctx;
  const now = deps.now ?? Date.now();
  const store = env.DB ? new Store(env.DB) : null;

  try {
    if (store && path.startsWith('/v1/')) later(ctx, store.countWorkerRequest(now));

    if (path === '/v1/health' && request.method === 'GET') {
      return json({ ok: true, version: VERSION, db: !!store });
    }

    // Dashboard page (static asset). Its data needs the admin token.
    if ((path === '/' || path === '/admin') && request.method === 'GET') {
      if (!env.ASSETS) throw new GatewayError('not_found', 'Dashboard not deployed.');
      return await env.ASSETS.fetch(new Request(new URL('/admin.html', url), request));
    }

    // --- self-registration (name + setup PIN, no token yet) --------------
    if (path === '/v1/pair/register') {
      if (request.method !== 'POST') throw new GatewayError('not_found', 'Not found.');
      const ip = request.headers.get('cf-connecting-ip') || 'local';
      const rl = allow(`reg:${ip}`, 10, now);
      if (!rl.ok) {
        throw new GatewayError('rate_limited', `Too many requests. Wait ${rl.retryAfter}s.`,
          { retryAfter: rl.retryAfter });
      }
      return json(await register(await readJson(request), needStore(store), env, ip, now));
    }

    // --- pairing (no token yet) ------------------------------------------
    if (path === '/v1/pair/start' || path === '/v1/pair/poll') {
      if (request.method !== 'POST') throw new GatewayError('not_found', 'Not found.');
      const ip = request.headers.get('cf-connecting-ip') || 'local';
      const rl = allow(`pair:${ip}`, path.endsWith('start') ? 5 : 40, now);
      if (!rl.ok) {
        throw new GatewayError('rate_limited', `Too many requests. Wait ${rl.retryAfter}s.`,
          { retryAfter: rl.retryAfter });
      }
      const body = await readJson(request);
      const s = needStore(store);
      return json(path.endsWith('start') ? await pairStart(body, s, now) : await pairPoll(body, s, now));
    }

    // --- admin -----------------------------------------------------------
    if (path.startsWith('/v1/admin/')) {
      if (!(await isAdmin(request, env))) throw new GatewayError('auth', 'Admin token required.');
      const s = needStore(store);
      if (path === '/v1/admin/overview' && request.method === 'GET') {
        return json(await overview(s, env, now));
      }
      if (path === '/v1/admin/setup-pin' && request.method === 'GET') {
        return json({ pin: await setupPin(s) });
      }
      if (path === '/v1/admin/setup-pin' && request.method === 'POST') {
        const pin = newPin();
        await s.putSetting('setup_pin', pin);
        return json({ pin });
      }
      if (path === '/v1/admin/pair' && request.method === 'POST') {
        return json(await approveByCode(s, await readJson(request), now));
      }
      const m = /^\/v1\/admin\/devices\/([0-9a-f]{32})\/([a-z]+)$/.exec(path);
      if (m && request.method === 'POST') {
        const body = await readJson(request, { optional: true });
        return json(await deviceAction(s, m[1], m[2], body, now));
      }
      throw new GatewayError('not_found', 'Not found.');
    }

    // --- device API ------------------------------------------------------
    const known = path === '/v1/models' || path === '/v1/chat' ||
      path === '/v1/firmware/latest' || path.startsWith('/v1/firmware/image/');
    if (!known) throw new GatewayError('not_found', 'Not found.');

    const device = await authenticate(request, env, store);
    if (!device) throw new GatewayError('auth', 'Device not authorised. Pair it again.');

    if (path === '/v1/firmware/latest' && request.method === 'GET') {
      return json(await firmware.latest(env, url.searchParams.get('variant') || 'calc', fetchFn));
    }
    if (path.startsWith('/v1/firmware/image/') && request.method === 'GET') {
      return await firmware.image(env, path.slice('/v1/firmware/image/'.length), fetchFn);
    }

    const cfg = loadConfig(env);

    if (path === '/v1/models' && request.method === 'GET') {
      return json({
        default: cfg.defaultModel ?? null,
        models: cfg.models.map(({ id, label }) => ({ id, label })),
      });
    }

    if (path === '/v1/chat' && request.method === 'POST') {
      const body = await readJson(request);
      const plan = validateChat(body, cfg);

      const rl = allow(device.id, cfg.ratePerMin, now);
      if (!rl.ok) {
        throw new GatewayError('rate_limited',
          `Too many requests. Wait ${rl.retryAfter}s.`, { retryAfter: rl.retryAfter });
      }
      const daily = Number(env.DEVICE_DAILY_LIMIT) || 0;
      if (daily && store && (await store.deviceRequestsToday(device.id, now)) >= daily) {
        throw new GatewayError('quota',
          `Daily limit for this calculator (${daily}) reached. Resets 00:00 UTC.`);
      }

      const report = store ? (r) => later(ctx, store.recordChat({
        device: device.id,
        model: r.model.id,
        provider: r.model.provider,
        ok: r.ok,
        chars: r.chars,
        promptTokens: r.usage?.prompt_tokens,
        completionTokens: r.usage?.completion_tokens,
        limits: r.limits,
        now: Date.now(),
      })) : undefined;

      return await chatResponse(plan, cfg, { env, fetch: fetchFn, report }, request);
    }

    throw new GatewayError('not_found', 'Not found.');
  } catch (e) {
    if (!(e instanceof GatewayError)) console.error(e);
    return errorResponse(e);
  }
}

export default {
  fetch(request, env, ctx) {
    return handle(request, env, { ctx });
  },
};
