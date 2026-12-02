// Device-token auth. DEVICE_TOKENS secret: "name:token,name:token".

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

// Returns the device name, or null. Compares SHA-256 digests in constant
// time and checks every entry, so timing does not reveal which one matched.
export async function authenticate(request, env) {
  const header = request.headers.get('authorization') || '';
  const m = /^Bearer\s+(\S+)$/i.exec(header);
  if (!m) return null;

  const given = await sha256(m[1]);
  let found = null;
  for (const { name, token } of parseTokens(env.DEVICE_TOKENS)) {
    if (equalBytes(given, await sha256(token)) && !found) found = name;
  }
  return found;
}
