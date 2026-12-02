// CalcChat AI gateway (Cloudflare Worker).
// The ESP32 authenticates with a device token; provider keys never leave
// the Worker. See docs/gateway-api.md.

import { authenticate } from './auth.js';
import { chatResponse, validateChat } from './chat.js';
import { LIMITS, VERSION, loadConfig } from './config.js';
import { GatewayError, errorResponse } from './errors.js';
import { allow } from './ratelimit.js';

const json = (obj, status = 200) => new Response(JSON.stringify(obj) + '\n', {
  status,
  headers: { 'content-type': 'application/json' },
});

async function readJson(request) {
  const len = Number(request.headers.get('content-length') || 0);
  if (len > LIMITS.maxBodyBytes) throw new GatewayError('bad_request', 'Request too large.');
  const text = await request.text();
  if (text.length > LIMITS.maxBodyBytes) throw new GatewayError('bad_request', 'Request too large.');
  try {
    return JSON.parse(text);
  } catch {
    throw new GatewayError('bad_request', 'Body is not valid JSON.');
  }
}

export async function handle(request, env, deps = {}) {
  const url = new URL(request.url);
  const fetchFn = deps.fetch ?? ((input, init) => fetch(input, init));

  try {
    if (url.pathname === '/v1/health' && request.method === 'GET') {
      return json({ ok: true, version: VERSION });
    }

    const known = ['/v1/models', '/v1/chat'];
    if (!known.includes(url.pathname)) throw new GatewayError('not_found', 'Not found.');

    const device = await authenticate(request, env);
    if (!device) throw new GatewayError('auth', 'Device not authorised. Check its token.');

    const cfg = loadConfig(env);

    if (url.pathname === '/v1/models' && request.method === 'GET') {
      return json({
        default: cfg.defaultModel ?? null,
        models: cfg.models.map(({ id, label }) => ({ id, label })),
      });
    }

    if (url.pathname === '/v1/chat' && request.method === 'POST') {
      const body = await readJson(request);
      const plan = validateChat(body, cfg);

      const rl = allow(device, cfg.ratePerMin);
      if (!rl.ok) {
        throw new GatewayError('rate_limited',
          `Too many requests. Wait ${rl.retryAfter}s.`, { retryAfter: rl.retryAfter });
      }

      return await chatResponse(plan, cfg, { env, fetch: fetchFn }, request);
    }

    throw new GatewayError('not_found', 'Not found.');
  } catch (e) {
    if (!(e instanceof GatewayError)) console.error(e);
    return errorResponse(e);
  }
}

export default {
  fetch(request, env) {
    return handle(request, env);
  },
};
