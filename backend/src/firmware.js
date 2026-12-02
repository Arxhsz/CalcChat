// ESP32 firmware updates. Images and public/firmware/manifest.json are
// published with the Worker's static assets (scripts/publish-firmware.mjs)
// and served only to authenticated devices.
//
// manifest.json: { "<variant>": { "version", "size", "sha256", "file" } }
// variants: "calc" (TI-84 Plus CE UART), "se" (TI-84 Plus SE link port),
// "bench" (USB protocol test build).

import { GatewayError } from './errors.js';

const VARIANT = /^[a-z0-9-]{1,16}$/;
const FILE = /^calcchat-[a-z0-9-]+-\d+\.\d+\.\d+\.bin$/;

async function manifest(env) {
  if (!env.ASSETS) return null;
  const res = await env.ASSETS.fetch('https://assets.local/firmware/manifest.json');
  if (!res.ok) return null;
  try {
    return await res.json();
  } catch {
    return null;
  }
}

export async function latest(env, variant) {
  if (!VARIANT.test(variant)) throw new GatewayError('bad_request', 'Bad variant.');
  const m = (await manifest(env))?.[variant];
  if (!m || !FILE.test(m.file || '')) {
    throw new GatewayError('not_found', 'No firmware published for this board.');
  }
  return {
    variant,
    version: m.version,
    size: m.size,
    sha256: m.sha256,
    path: `/v1/firmware/image/${m.file}`,
  };
}

export async function image(env, file) {
  if (!FILE.test(file)) throw new GatewayError('not_found', 'Not found.');
  const res = env.ASSETS ? await env.ASSETS.fetch(`https://assets.local/firmware/${file}`) : null;
  if (!res || !res.ok) throw new GatewayError('not_found', 'Not found.');
  const headers = new Headers({
    'content-type': 'application/octet-stream',
    'cache-control': 'no-store',
  });
  const len = res.headers.get('content-length');
  if (len) headers.set('content-length', len);
  return new Response(res.body, { headers });
}
