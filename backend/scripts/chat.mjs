#!/usr/bin/env node
// CalcChat terminal client: chat with the gateway and watch replies stream.
//
//   npm run chat                     uses .gateway-url and .device-token
//   npm run chat -- --url http://127.0.0.1:8790 --model mock
//
// Commands: /help /models /model <id> /new /calc /stats /history /quit
import { existsSync, readFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { createInterface } from 'node:readline';
import { fileURLToPath } from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');
const readIf = (f) => (existsSync(join(root, f)) ? readFileSync(join(root, f), 'utf8').trim() : '');

const args = process.argv.slice(2);
const opt = (name) => {
  const i = args.indexOf(`--${name}`);
  return i >= 0 ? args[i + 1] : undefined;
};

let url = opt('url') || process.env.CALCCHAT_URL || readIf('.gateway-url').replace(/^GATEWAY_URL=/, '');
let token = process.env.CALCCHAT_TOKEN || readIf('.device-token').split(':').slice(1).join(':');
if (!token && existsSync(join(root, '.dev.vars'))) {
  token = /^DEVICE_TOKENS\s*=\s*[^:,\s]+:([^,\s]+)/m.exec(readIf('.dev.vars'))?.[1] || '';
}
let model = opt('model');
let calcWidth = args.includes('--calc') ? 38 : 0;

const tty = process.stdout.isTTY;
const c = (code) => (s) => (tty ? `\x1b[${code}m${s}\x1b[0m` : s);
const dim = c('2'), green = c('32'), cyan = c('36'), red = c('31'), yellow = c('33'), bold = c('1');

if (!url || !token) {
  console.error(red('Missing gateway URL or device token.'));
  console.error('Run scripts/setup.sh first, or pass --url and set CALCCHAT_TOKEN.');
  process.exit(1);
}
url = url.replace(/\/+$/, '');

const history = [];          // {role, content}
const totals = { requests: 0, chars: 0, ms: 0, firstMs: [] };
let busy = null;             // AbortController of the in-flight request

async function api(path, init = {}) {
  return fetch(`${url}${path}`, {
    ...init,
    headers: { authorization: `Bearer ${token}`, 'content-type': 'application/json', ...init.headers },
  });
}

async function listModels() {
  const res = await api('/v1/models');
  if (!res.ok) throw new Error(`HTTP ${res.status}: ${(await res.text()).trim()}`);
  return res.json();
}

// Word-wrap like the calculator screen does (wrap_next in the CE app).
function makeWrapper(width) {
  let col = 0;
  let word = '';
  const out = [];
  const flushWord = () => {
    while (word.length) {
      if (col + word.length <= width) {
        out.push(word);
        col += word.length;
        word = '';
      } else if (col === 0) {
        out.push(word.slice(0, width) + '\n');
        word = word.slice(width);
      } else {
        out.push('\n');
        col = 0;
        if (word.startsWith(' ')) word = word.slice(1);
      }
    }
  };
  return {
    push(text) {
      for (const ch of text) {
        if (ch === '\n') {
          flushWord();
          out.push('\n');
          col = 0;
        } else if (ch === ' ') {
          flushWord();
          if (col < width) { out.push(' '); col++; } else { out.push('\n'); col = 0; }
        } else {
          word += ch;
        }
      }
      return out.splice(0).join('');
    },
    end() { flushWord(); return out.splice(0).join(''); },
  };
}

async function send(prompt) {
  history.push({ role: 'user', content: prompt });
  const ac = new AbortController();
  busy = ac;
  const t0 = performance.now();
  let first = 0;
  let text = '';
  let chunks = 0;
  let finish = '';
  const wrap = calcWidth ? makeWrapper(calcWidth) : null;
  const write = (s) => process.stdout.write(s);

  try {
    const res = await api('/v1/chat', {
      method: 'POST',
      body: JSON.stringify({ model, messages: history }),
      signal: ac.signal,
    });
    const decoder = new TextDecoder();
    let buf = '';
    if (calcWidth) write(dim('+' + '-'.repeat(calcWidth) + '+\n'));
    for await (const piece of res.body) {
      buf += decoder.decode(piece, { stream: true });
      let nl;
      while ((nl = buf.indexOf('\n')) >= 0) {
        const line = buf.slice(0, nl);
        buf = buf.slice(nl + 1);
        if (!line) continue;
        const ev = JSON.parse(line);
        if (ev.type === 'start') {
          write(dim(`[${ev.model}] `) + (calcWidth ? '\n' : ''));
        } else if (ev.type === 'delta') {
          if (!first) first = performance.now();
          chunks++;
          text += ev.text;
          write(green(wrap ? wrap.push(ev.text) : ev.text));
        } else if (ev.type === 'done') {
          finish = ev.finish;
        } else if (ev.type === 'error') {
          const ra = ev.retry_after ? ` (retry in ${ev.retry_after}s)` : '';
          write(red(`\n[error ${ev.code}] ${ev.message}${ra}`));
          finish = 'error';
        }
      }
    }
    if (wrap) write(green(wrap.end()));
  } catch (e) {
    if (ac.signal.aborted) {
      write(yellow('\n[stopped]'));
      finish = 'cancelled';
    } else {
      write(red(`\n[network] ${e.cause?.code || e.message}`));
      finish = 'error';
    }
  } finally {
    busy = null;
  }

  const ms = performance.now() - t0;
  if (calcWidth) write(dim('\n+' + '-'.repeat(calcWidth) + '+'));
  if (text) {
    history.push({ role: 'assistant', content: text + (finish === 'cancelled' ? ' [stopped]' : '') });
    totals.requests++;
    totals.chars += text.length;
    totals.ms += ms;
    if (first) totals.firstMs.push(first - t0);
  } else {
    history.pop(); // keep history valid (must end with a user message to resend)
  }
  const streamMs = first ? ms - (first - t0) : 0;
  const rate = streamMs > 0 ? `${Math.round(text.length / (streamMs / 1000))} chars/s` : '-';
  console.log(dim(`\n  first text ${first ? Math.round(first - t0) + ' ms' : '-'} | ` +
    `${text.length} chars in ${chunks} chunks | ${Math.round(ms)} ms total | ${rate}` +
    (finish && finish !== 'stop' ? ` | finish=${finish}` : '') +
    (text.length > 4096 ? ' | ' + yellow('over calculator limit') : '')));
}

function help() {
  console.log(`${bold('Commands')}
  /models        list models the gateway offers
  /model <id>    switch model (e.g. /model smart)
  /new           start a new conversation
  /calc          toggle 38-column calculator preview
  /history       show this conversation
  /stats         latency / throughput summary
  /quit          exit            Ctrl+C stops a streaming reply`);
}

async function main() {
  console.log(bold('CalcChat terminal') + dim(`  ${url}`));
  try {
    const m = await listModels();
    model = model || m.default;
    console.log(dim(`models: ${m.models.map((x) => (x.id === model ? cyan(x.id) : x.id)).join(', ')}` +
      `   (type /help)`));
  } catch (e) {
    console.error(red(`Cannot reach gateway: ${e.cause?.code || e.message}`));
    process.exit(1);
  }

  const rl = createInterface({ input: process.stdin, output: process.stdout, terminal: tty });
  const prompt = () => {
    rl.setPrompt(cyan(`${model}${calcWidth ? ' [calc]' : ''}> `));
    rl.prompt();
  };

  rl.on('SIGINT', () => {
    if (busy) busy.abort();
    else { console.log(); rl.close(); }
  });

  const queue = [];
  let running = false;
  const pump = async () => {
    if (running) return;
    running = true;
    while (queue.length) {
      const line = queue.shift().trim();
      if (!line) { if (tty) prompt(); continue; }
      if (line.startsWith('/')) {
        const [cmd, ...rest] = line.slice(1).split(/\s+/);
        switch (cmd) {
          case 'quit': case 'exit': case 'q':
            rl.close();
            running = false;
            return;
          case 'help': help(); break;
          case 'new': history.length = 0; console.log(dim('new conversation')); break;
          case 'calc':
            calcWidth = calcWidth ? 0 : 38;
            console.log(dim(`calculator preview ${calcWidth ? 'on (38 columns)' : 'off'}`));
            break;
          case 'model':
            if (rest[0]) { model = rest[0]; console.log(dim(`model -> ${model}`)); }
            else console.log(dim(`model: ${model}`));
            break;
          case 'models':
            try {
              const m = await listModels();
              for (const x of m.models) console.log(`  ${x.id === model ? cyan('*') : ' '} ${x.id.padEnd(10)} ${dim(x.label)}`);
            } catch (e) { console.log(red(e.message)); }
            break;
          case 'history':
            for (const h of history) console.log(`${h.role === 'user' ? cyan('you') : green('ai ')} ${h.content}`);
            if (!history.length) console.log(dim('(empty)'));
            break;
          case 'stats': {
            const f = totals.firstMs.slice().sort((a, b) => a - b);
            const med = f.length ? Math.round(f[Math.floor(f.length / 2)]) : '-';
            console.log(dim(`${totals.requests} replies, ${totals.chars} chars, median first text ${med} ms, ` +
              `avg total ${totals.requests ? Math.round(totals.ms / totals.requests) : '-'} ms`));
            break;
          }
          default: console.log(red(`unknown command /${cmd}`)); help();
        }
      } else {
        await send(line);
      }
      if (tty) prompt();
    }
    running = false;
  };

  rl.on('line', (l) => { queue.push(l); pump(); });
  rl.on('close', async () => {
    while (running || queue.length) await new Promise((r) => setTimeout(r, 50));
    process.exit(0);
  });
  prompt();
}

main();
