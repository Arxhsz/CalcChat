// Check that the model ids in wrangler.toml still exist at each provider.
// Usage: GROQ_API_KEY=... GEMINI_API_KEY=... npm run check-models
// Keys are read from the environment or .dev.vars; nothing is printed.
import { readFileSync, existsSync } from 'node:fs';

function devVars() {
  if (!existsSync('.dev.vars')) return {};
  const out = {};
  for (const line of readFileSync('.dev.vars', 'utf8').split('\n')) {
    const m = /^\s*([A-Z0-9_]+)\s*=\s*(.*)\s*$/.exec(line);
    if (m) out[m[1]] = m[2].replace(/^"|"$/g, '');
  }
  return out;
}

const env = { ...devVars(), ...process.env };
const toml = readFileSync('wrangler.toml', 'utf8');
const block = /\[vars\][\s\S]*?MODELS\s*=\s*'''([\s\S]*?)'''/.exec(toml);
if (!block) {
  console.error('Could not find MODELS in [vars] of wrangler.toml');
  process.exit(1);
}
const models = JSON.parse(block[1]);

const providers = {
  groq: { key: 'GROQ_API_KEY', url: 'https://api.groq.com/openai/v1/models' },
  gemini: {
    key: 'GEMINI_API_KEY',
    url: 'https://generativelanguage.googleapis.com/v1beta/openai/models',
  },
};

let bad = 0;
for (const [name, p] of Object.entries(providers)) {
  const wanted = models.filter((m) => m.provider === name);
  if (!wanted.length) continue;
  if (!env[p.key]) {
    console.log(`${name}: skipped (${p.key} not set)`);
    continue;
  }
  const res = await fetch(p.url, { headers: { authorization: `Bearer ${env[p.key]}` } });
  if (!res.ok) {
    console.log(`${name}: HTTP ${res.status} listing models`);
    bad++;
    continue;
  }
  const ids = new Set((await res.json()).data.map((m) => m.id.replace(/^models\//, '')));
  for (const m of wanted) {
    const ok = ids.has(m.model);
    if (!ok) bad++;
    console.log(`${name}: ${m.id.padEnd(10)} ${m.model.padEnd(28)} ${ok ? 'OK' : 'NOT FOUND'}`);
  }
}
for (const m of models.filter((x) => x.provider === 'workers-ai')) {
  console.log(`workers-ai: ${m.id.padEnd(10)} ${m.model}  (check in the Cloudflare dashboard: AI > Models)`);
}
process.exit(bad ? 1 : 0);
