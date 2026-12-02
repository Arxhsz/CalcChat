// Dashboard API (ADMIN_TOKEN). The page itself is public/admin.html.

import { approve } from './pairing.js';
import { GatewayError } from './errors.js';
import { loadConfig } from './config.js';

// Free-plan figures shown on the dashboard. They are configuration, not
// facts the gateway can measure: check them against your own accounts.
export function freeLimits(env) {
  try {
    const v = JSON.parse(env.FREE_LIMITS || '{}');
    return v && typeof v === 'object' ? v : {};
  } catch {
    return {};
  }
}

export async function overview(store, env, now = Date.now()) {
  const [devices, usage] = await Promise.all([store.devices(), store.overview(now)]);
  const cfg = loadConfig(env);
  return {
    now,
    devices,
    usage,
    models: cfg.models.map(({ id, label, provider, model }) => ({ id, label, provider, model })),
    free_limits: freeLimits(env),
    device_daily_limit: Number(env.DEVICE_DAILY_LIMIT) || 0,
  };
}

const ID = /^[0-9a-f]{32}$/;

export async function deviceAction(store, id, action, body, now = Date.now()) {
  if (!ID.test(id)) throw new GatewayError('bad_request', 'Bad device id.');
  const row = await store.device(id);
  if (!row) throw new GatewayError('not_found', 'No such device.');
  switch (action) {
    case 'approve':
      await approve(store, id, body?.name, now);
      break;
    case 'deny':
      // A paired device asking to re-pair keeps its current token.
      if (row.status === 'active') await store.collected(id);
      else await store.setStatus(id, 'denied');
      break;
    case 'revoke':
      await store.setStatus(id, 'revoked');
      break;
    case 'rename': {
      const name = String(body?.name ?? '').replace(/[^\x20-\x7e]/g, '').slice(0, 32).trim();
      if (!name) throw new GatewayError('bad_request', 'Name required.');
      await store.rename(id, name);
      break;
    }
    case 'delete':
      await store.remove(id);
      break;
    default:
      throw new GatewayError('not_found', 'Unknown action.');
  }
  return { ok: true };
}
