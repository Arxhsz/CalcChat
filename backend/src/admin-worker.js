// Owner dashboard: a separate Worker, only for the server owner.
//
// Cloudflare Access protects its whole workers.dev address (log in with
// Cloudflare), and every request is checked again here (access.js). The
// dashboard's data comes from the gateway's admin API over a Service
// Binding, with the admin token added here, so it never reaches a browser.

import { verifyAccess } from './access.js';
import { GatewayError } from './errors.js';

const API = /^\/api\/(overview|setup-pin|devices\/[0-9a-f]{32}\/(kick|block|unblock|rename|delete))$/;

function page(status, title, text) {
  const esc = (s) => s.replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
  return new Response(`<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width">
<meta name="robots" content="noindex"><title>CalcChat Admin</title>
<style>body{font:16px/1.5 -apple-system,system-ui,sans-serif;max-width:560px;margin:15vh auto;padding:0 16px;color:#101416;background:#f4f7f8}
@media(prefers-color-scheme:dark){body{color:#f1f5f9;background:#101416}}</style>
<h1>${esc(title)}</h1><p>${esc(text)}</p>`, { status, headers: { 'content-type': 'text/html; charset=utf-8' } });
}

export async function handleAdmin(request, env, deps = {}) {
  const url = new URL(request.url);
  let who;
  try {
    who = await verifyAccess(request, env, deps);
  } catch (e) {
    const msg = e instanceof GatewayError ? e.message : 'Access check failed.';
    if (url.pathname.startsWith('/api/')) {
      return Response.json({ code: 'auth', message: msg }, { status: 401 });
    }
    return page(401, 'Log in with Cloudflare', `${msg} This dashboard is only for the server owner.`);
  }

  if (request.method === 'GET' && (url.pathname === '/' || url.pathname === '/index.html')) {
    const res = await env.ASSETS.fetch(new Request(new URL('/index.html', url)));
    const out = new Response(res.body, res);
    out.headers.set('cache-control', 'no-store');
    out.headers.set('x-frame-options', 'DENY');
    out.headers.set('content-security-policy',
      "default-src 'self'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; frame-ancestors 'none'");
    return out;
  }
  if (url.pathname === '/api/me') return Response.json({ email: who.email });

  const m = API.exec(url.pathname);
  if (!m) return page(404, 'Not found', 'Nothing here.');
  if (request.method === 'POST') {
    // Same-origin only (the Access cookie is SameSite=Lax as well).
    const origin = request.headers.get('origin');
    if (origin && origin !== url.origin) return Response.json({ message: 'Forbidden.' }, { status: 403 });
  } else if (request.method !== 'GET') {
    return Response.json({ message: 'Method not allowed.' }, { status: 405 });
  }
  const res = await env.GATEWAY.fetch(new Request(`https://gateway/v1/admin/${m[1]}`, {
    method: request.method,
    headers: { authorization: `Bearer ${env.ADMIN_TOKEN}`, 'content-type': 'application/json' },
    body: request.method === 'POST' ? await request.text() : undefined,
  }));
  return new Response(res.body, { status: res.status, headers: { 'content-type': 'application/json', 'cache-control': 'no-store' } });
}

export default {
  fetch(request, env) {
    return handleAdmin(request, env);
  },
};
