// ESP32 firmware updates, served only to paired devices.
//
// Source 1 (normal): the latest GitHub Release of GITHUB_REPO. The release
// carries the images plus a "manifest.json" asset. The gateway reads it (cached
// ~10 min) and streams images from GitHub, so devices only ever talk TLS to
// this Worker and GitHub's anonymous rate limit is shared by all of them.
// Source 2 (fallback/dev): public/firmware/ static assets
// (scripts/publish-firmware.mjs).
//
// manifest.json: { "<variant>": { "version", "size", "sha256", "file" }, ... }
// variants: "calc" (TI-84 Plus CE), "se" (TI-84 Plus SE), "bench".

import { GatewayError } from './errors.js';

const VARIANT = /^[a-z0-9-]{1,16}$/;
const FILE = /^calcchat-[a-z0-9-]+-\d+\.\d+\.\d+\.bin$/;
const REPO = /^[A-Za-z0-9_.-]+\/[A-Za-z0-9_.-]+$/;
const CACHE_S = 600;

const ghHeaders = {
  'user-agent': 'calcchat-gateway',
  accept: 'application/vnd.github+json',
  'x-github-api-version': '2022-11-28',
};

async function githubRelease(env, fetchFn) {
  const repo = String(env.GITHUB_REPO || '');
  if (!REPO.test(repo)) return null;
  const res = await fetchFn(`https://api.github.com/repos/${repo}/releases/latest`, {
    headers: ghHeaders,
    cf: { cacheTtl: CACHE_S, cacheEverything: true },
  });
  if (!res.ok) {
    console.warn(`GitHub releases: HTTP ${res.status}`);
    return null;
  }
  const rel = await res.json();
  return Array.isArray(rel?.assets) ? rel : null;
}

const assetUrl = (rel, name) =>
  rel.assets.find((a) => a.name === name)?.browser_download_url ?? null;

async function manifest(env, fetchFn) {
  const rel = await githubRelease(env, fetchFn);
  if (rel) {
    const url = assetUrl(rel, 'manifest.json');
    if (url) {
      const res = await fetchFn(url, { cf: { cacheTtl: CACHE_S, cacheEverything: true } });
      if (res.ok) {
        try {
          return { m: await res.json(), source: 'github', tag: rel.tag_name };
        } catch { /* fall through */ }
      }
    }
  }
  if (env.ASSETS) {
    const res = await env.ASSETS.fetch('https://assets.local/firmware/manifest.json');
    if (res.ok) {
      try {
        return { m: await res.json(), source: 'assets' };
      } catch { /* none */ }
    }
  }
  return null;
}

export async function latest(env, variant, fetchFn = fetch) {
  if (!VARIANT.test(variant)) throw new GatewayError('bad_request', 'Bad variant.');
  const got = await manifest(env, fetchFn);
  const m = got?.m?.[variant];
  if (!m || !FILE.test(m.file || '') || !/^[0-9a-f]{64}$/.test(m.sha256 || '')) {
    throw new GatewayError('not_found', 'No firmware published for this board.');
  }
  return {
    variant,
    version: m.version,
    size: m.size,
    sha256: m.sha256,
    path: `/v1/firmware/image/${m.file}`,
    source: got.source,
  };
}

export async function image(env, file, fetchFn = fetch) {
  if (!FILE.test(file)) throw new GatewayError('not_found', 'Not found.');
  let res = null;
  const rel = await githubRelease(env, fetchFn);
  const url = rel && assetUrl(rel, file);
  if (url) res = await fetchFn(url, { redirect: 'follow' });
  if ((!res || !res.ok) && env.ASSETS) res = await env.ASSETS.fetch(`https://assets.local/firmware/${file}`);
  if (!res || !res.ok) throw new GatewayError('not_found', 'Not found.');
  const headers = new Headers({
    'content-type': 'application/octet-stream',
    'cache-control': 'no-store',
  });
  const len = res.headers.get('content-length');
  if (len) headers.set('content-length', len);
  return new Response(res.body, { headers });
}
