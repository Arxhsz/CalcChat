// Stand-in for the ESP32: send one prompt and print the streamed reply.
// Usage: npm run try -- "your prompt" [--url http://127.0.0.1:8790] [--model mock]
// Token from CALCCHAT_TOKEN or the first entry of DEVICE_TOKENS in .dev.vars.
import { readFileSync, existsSync } from 'node:fs';

const args = process.argv.slice(2);
const opt = (name, def) => {
  const i = args.indexOf(`--${name}`);
  if (i < 0) return def;
  const v = args[i + 1];
  args.splice(i, 2);
  return v;
};
const url = opt('url', 'http://127.0.0.1:8790');
const model = opt('model', undefined);
const prompt = args.join(' ') || 'What is the derivative of x^3?';

let token = process.env.CALCCHAT_TOKEN;
if (!token && existsSync('.dev.vars')) {
  const m = /^DEVICE_TOKENS\s*=\s*[^:,\s]+:([^,\s]+)/m.exec(readFileSync('.dev.vars', 'utf8'));
  token = m?.[1];
}
if (!token) {
  console.error('Set CALCCHAT_TOKEN or DEVICE_TOKENS in .dev.vars');
  process.exit(1);
}

const t0 = Date.now();
const res = await fetch(`${url}/v1/chat`, {
  method: 'POST',
  headers: { authorization: `Bearer ${token}`, 'content-type': 'application/json' },
  body: JSON.stringify({ model, messages: [{ role: 'user', content: prompt }] }),
});
console.log(`HTTP ${res.status}`);

const decoder = new TextDecoder();
let buf = '';
let firstAt = 0;
for await (const chunk of res.body) {
  buf += decoder.decode(chunk, { stream: true });
  let nl;
  while ((nl = buf.indexOf('\n')) >= 0) {
    const line = buf.slice(0, nl);
    buf = buf.slice(nl + 1);
    if (!line) continue;
    const ev = JSON.parse(line);
    if (ev.type === 'delta') {
      if (!firstAt) firstAt = Date.now();
      process.stdout.write(ev.text);
    } else {
      process.stdout.write(`\n[${ev.type}] ${JSON.stringify(ev)}\n`);
    }
  }
}
console.log(`first text after ${firstAt ? firstAt - t0 : '-'} ms, total ${Date.now() - t0} ms`);
