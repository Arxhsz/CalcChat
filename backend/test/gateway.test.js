// Gateway tests with mocked providers. Run: npm test
import assert from 'node:assert/strict';
import { beforeEach, describe, it } from 'node:test';

import { handle } from '../src/index.js';
import { resetLimits } from '../src/ratelimit.js';
import { StreamSanitizer, toAscii } from '../src/sanitize.js';
import { readSse } from '../src/sse.js';

const TOKEN = 'test-token-0123456789abcdef';

const MODELS = JSON.stringify([
  { id: 'fast', label: 'Groq fast', provider: 'groq', model: 'g-small' },
  { id: 'gem', label: 'Gemini', provider: 'gemini', model: 'gem-flash' },
  { id: 'cf', label: 'CF', provider: 'workers-ai', model: '@cf/x' },
  { id: 'mock', label: 'Mock', provider: 'mock' },
]);

function env(extra = {}) {
  return {
    DEVICE_TOKENS: `calc1:${TOKEN},calc2:another-token-abcdefghij`,
    GROQ_API_KEY: 'gsk_test',
    MODELS,
    DEFAULT_MODEL: 'fast',
    RATE_PER_MIN: '100',
    ...extra,
  };
}

function req(path, { method = 'GET', body, token = TOKEN, signal } = {}) {
  const headers = { 'content-type': 'application/json' };
  if (token) headers.authorization = `Bearer ${token}`;
  return new Request(`https://gw.test${path}`, {
    method,
    headers,
    body: body === undefined ? undefined : JSON.stringify(body),
    signal,
  });
}

const chat = (content, extra = {}) => req('/v1/chat', {
  method: 'POST',
  body: { messages: [{ role: 'user', content }], ...extra },
});

// SSE body that delivers `events` split at awkward byte boundaries.
function sseBody(events, { split = 7, done = true } = {}) {
  let text = events.map((e) => `data: ${JSON.stringify(e)}\n\n`).join('');
  if (done) text += 'data: [DONE]\n\n';
  const bytes = new TextEncoder().encode(text);
  let i = 0;
  return new ReadableStream({
    pull(c) {
      if (i >= bytes.length) return c.close();
      c.enqueue(bytes.slice(i, i + split));
      i += split;
    },
  });
}

const deltas = (parts) => parts.map((t) => ({ choices: [{ delta: { content: t } }] }));

function fakeFetch(handler) {
  const calls = [];
  const f = async (url, init) => {
    calls.push({ url, init, body: JSON.parse(init.body) });
    return handler(url, init, calls.length);
  };
  f.calls = calls;
  return f;
}

async function readEvents(res) {
  const text = await res.text();
  return text.trim().split('\n').filter(Boolean).map((l) => JSON.parse(l));
}

const textOf = (events) => events.filter((e) => e.type === 'delta').map((e) => e.text).join('');

beforeEach(() => resetLimits());

describe('sanitizer', () => {
  it('transliterates unicode to ASCII', () => {
    assert.equal(toAscii('π ≈ 3.14, x² ≤ 4, café — “ok”'),
      'pi ~= 3.14, x^2 <= 4, cafe - "ok"');
    assert.equal(toAscii('\u{1F600}中'), '??');
  });

  it('strips markdown split across chunks without eating multiplication', () => {
    const s = new StreamSanitizer();
    const chunks = ['# Ti', 'tle\n**bo', 'ld** and `co', 'de`\n* item\n2 ', '* 3 = 6\n\n\n\nend'];
    const out = chunks.map((c) => s.push(c)).join('') + s.flush();
    assert.equal(out, 'Title\nbold and code\n- item\n2 * 3 = 6\n\nend');
  });

  it('keeps dollar signs and simple LaTeX becomes calculator notation', () => {
    const s = new StreamSanitizer();
    const out = s.push('Costs $5. \\(\\frac{a}{b} \\cdot \\sqrt{x}\\)') + s.flush();
    assert.equal(out, 'Costs $5. a/b*sqrt(x)');
  });

  const LATEX = [
    ['$\\lim_{x \\to 2} \\frac{x^2-4}{x-2} = 4$', 'lim(x->2) (x^2-4)/(x-2) = 4'],
    ['\\sum_{k=1}^{n} k = \\frac{n(n+1)}{2}', 'sum(k=1 to n) k = (n(n+1))/2'],
    ['\\int_0^1 x^{2}\\,dx = \\frac{1}{3}', 'integral(0 to 1) x^2 dx = 1/3'],
    ['a_{n+1} = 2a_n, e^{2x}, x_{1}', 'a_(n+1) = 2a_n, e^(2x), x_1'],
    ['\\frac{\\sqrt{x}}{2} and \\sin(\\theta) \\cdot 3', '(sqrt(x))/2 and sin(theta)*3'],
    ['x = \\frac{-b \\pm \\sqrt{b^2-4ac}}{2a}', 'x = (-b +/- sqrt(b^2-4ac))/(2a)'],
    ['Price $5 and $10, total $15.', 'Price $5 and $10, total $15.'],
    ['Plain x^2 and snake_case words.', 'Plain x^2 and snake_case words.'],
  ];

  it('turns LaTeX limits, sums, integrals and sub/superscripts into calculator text', () => {
    for (const [inp, want] of LATEX) {
      const s = new StreamSanitizer();
      assert.equal(s.push(inp) + s.flush(), want, inp);
    }
  });

  it('gives the same result however the stream is chunked', () => {
    for (const [inp, want] of LATEX) {
      for (const n of [1, 2, 3, 5, 8, 13]) {
        const s = new StreamSanitizer();
        let out = '';
        for (let i = 0; i < inp.length; i += n) out += s.push(inp.slice(i, i + n));
        assert.equal(out + s.flush(), want, `${inp} in ${n}-char chunks`);
      }
    }
  });

  it('only ever emits printable ASCII and newlines', () => {
    const s = new StreamSanitizer();
    let out = '';
    for (let i = 0; i < 2000; i++) out += s.push(String.fromCodePoint((i * 7919) % 0x2FFF));
    out += s.flush();
    assert.match(out, /^[\x20-\x7E\n]*$/);
  });
});

describe('sse reader', () => {
  it('handles split chunks, CRLF and multi-line data', async () => {
    const raw = 'data: a\r\ndata: b\r\n\r\n: comment\n\ndata:c\n\ndata: tail';
    const bytes = new TextEncoder().encode(raw);
    const body = new ReadableStream({
      start(c) {
        for (let i = 0; i < bytes.length; i += 3) c.enqueue(bytes.slice(i, i + 3));
        c.close();
      },
    });
    const got = [];
    for await (const d of readSse(body)) got.push(d);
    assert.deepEqual(got, ['a\nb', 'c', 'tail']);
  });
});

describe('routing and auth', () => {
  it('health needs no token', async () => {
    const res = await handle(req('/v1/health', { token: null }), env());
    assert.equal(res.status, 200);
    assert.equal((await res.json()).ok, true);
  });

  it('rejects missing and wrong tokens', async () => {
    for (const token of [null, 'nope', `${TOKEN}x`]) {
      const res = await handle(req('/v1/models', { token }), env());
      assert.equal(res.status, 401);
      assert.equal((await readEvents(res))[0].code, 'auth');
    }
  });

  it('ignores weak (short) configured tokens', async () => {
    const res = await handle(req('/v1/models', { token: 'short' }),
      env({ DEVICE_TOKENS: 'x:short' }));
    assert.equal(res.status, 401);
  });

  it('lists only models whose provider is configured', async () => {
    const res = await handle(req('/v1/models'), env());
    const j = await res.json();
    assert.equal(j.default, 'fast');
    assert.deepEqual(j.models.map((m) => m.id), ['fast']);

    const all = await (await handle(req('/v1/models'),
      env({ GEMINI_API_KEY: 'k', AI: {}, MOCK_ENABLED: '1' }))).json();
    assert.deepEqual(all.models.map((m) => m.id), ['fast', 'gem', 'cf', 'mock']);
  });

  it('unknown path is 404', async () => {
    const res = await handle(req('/v1/nope'), env());
    assert.equal(res.status, 404);
  });
});

describe('chat validation', () => {
  const bad = [
    ['not an object', []],
    ['no messages', { messages: [] }],
    ['bad role', { messages: [{ role: 'system', content: 'x' }] }],
    ['last not user', { messages: [{ role: 'user', content: 'a' }, { role: 'assistant', content: 'b' }] }],
    ['empty prompt', { messages: [{ role: 'user', content: '   ' }] }],
    ['unknown model', { model: 'gpt-paid', messages: [{ role: 'user', content: 'a' }] }],
    ['bad max_chars', { max_chars: -1, messages: [{ role: 'user', content: 'a' }] }],
  ];
  for (const [name, body] of bad) {
    it(`rejects ${name}`, async () => {
      const res = await handle(req('/v1/chat', { method: 'POST', body }), env(),
        { fetch: () => assert.fail('provider must not be called') });
      assert.equal(res.status, 400);
      assert.equal((await readEvents(res))[0].code, 'bad_request');
    });
  }

  it('rejects invalid JSON', async () => {
    const r = new Request('https://gw.test/v1/chat', {
      method: 'POST',
      headers: { authorization: `Bearer ${TOKEN}` },
      body: '{nope',
    });
    assert.equal((await handle(r, env())).status, 400);
  });

  it('reports a gateway with no providers clearly', async () => {
    const res = await handle(chat('hi'), env({ GROQ_API_KEY: '' }));
    assert.equal(res.status, 502);
    assert.equal((await readEvents(res))[0].code, 'provider_config');
  });
});

describe('chat streaming', () => {
  it('streams a Groq reply as sanitized NDJSON', async () => {
    const f = fakeFetch(() => new Response(sseBody(deltas(['**Deriv', 'ative** of x', '³ is 3x', '².']))));
    const res = await handle(chat('d/dx x^3?'), env(), { fetch: f });
    assert.equal(res.status, 200);
    assert.equal(res.headers.get('content-type'), 'application/x-ndjson');
    const ev = await readEvents(res);
    assert.deepEqual(ev[0], { type: 'start', model: 'fast' });
    assert.equal(textOf(ev), 'Derivative of x^3 is 3x^2.');
    assert.deepEqual(ev.at(-1), { type: 'done', finish: 'stop', chars: 26 });

    // Provider request: key in header, system prompt first, stream on.
    const call = f.calls[0];
    assert.equal(call.url, 'https://api.groq.com/openai/v1/chat/completions');
    assert.equal(call.init.headers.authorization, 'Bearer gsk_test');
    assert.equal(call.body.model, 'g-small');
    assert.equal(call.body.stream, true);
    assert.equal(call.body.messages[0].role, 'system');
    assert.equal(call.body.messages.at(-1).content, 'd/dx x^3?');
  });

  it('calls fetch unbound, like workerd requires', async () => {
    // workerd throws "Illegal invocation" if fetch is called as obj.fetch().
    const strictFetch = function (url) {
      if (this !== undefined && this !== globalThis) {
        throw new TypeError('Illegal invocation: function called with incorrect `this` reference');
      }
      return Promise.resolve(new Response(sseBody(deltas([`ok ${url.includes('groq')}`]))));
    };
    const res = await handle(chat('hi'), env(), { fetch: strictFetch });
    assert.equal(res.status, 200);
    assert.equal(textOf(await readEvents(res)), 'ok true');
  });

  it('never leaks the provider key or device token in output', async () => {
    const f = fakeFetch(() => new Response(sseBody(deltas(['ok']))));
    const res = await handle(chat('hi'), env(), { fetch: f });
    const text = await res.text();
    assert.ok(!text.includes('gsk_test') && !text.includes(TOKEN));
  });

  it('enforces max_chars and reports finish=length', async () => {
    const f = fakeFetch(() => new Response(sseBody(deltas(['abcdefghij', 'klmnopqrst', 'uvwxyz']))));
    const ev = await readEvents(await handle(chat('x', { max_chars: 15 }), env(), { fetch: f }));
    assert.equal(textOf(ev), 'abcdefghijklmno');
    assert.deepEqual(ev.at(-1), { type: 'done', finish: 'length', chars: 15 });
  });

  it('trims old context to the budget but keeps the prompt', async () => {
    const f = fakeFetch(() => new Response(sseBody(deltas(['ok']))));
    const messages = [];
    for (let i = 0; i < 20; i++) {
      messages.push({ role: 'user', content: `q${i} ` + 'x'.repeat(900) });
      messages.push({ role: 'assistant', content: `a${i} ` + 'y'.repeat(900) });
    }
    messages.push({ role: 'user', content: 'final question' });
    await (await handle(req('/v1/chat', { method: 'POST', body: { messages } }),
      env({ MAX_CONTEXT_CHARS: '5000' }), { fetch: f })).text();
    const sent = f.calls[0].body.messages;
    const chars = sent.slice(1).reduce((n, m) => n + m.content.length, 0);
    assert.ok(chars <= 5000, `context ${chars} chars`);
    assert.equal(sent[1].role, 'user');
    assert.equal(sent.at(-1).content, 'final question');
  });

  it('maps provider 429 to an HTTP quota error with retry_after', async () => {
    const f = fakeFetch(() => new Response('{"error":{"message":"rate limit"}}',
      { status: 429, headers: { 'retry-after': '42' } }));
    const res = await handle(chat('hi'), env(), { fetch: f });
    assert.equal(res.status, 429);
    assert.equal(res.headers.get('retry-after'), '42');
    const [e] = await readEvents(res);
    assert.equal(e.code, 'quota');
    assert.equal(e.retry_after, 42);
    assert.match(e.message, /^[\x20-\x7E]+$/);
  });

  it('maps a rejected key to provider_config without retrying', async () => {
    const f = fakeFetch(() => new Response('bad key', { status: 401 }));
    const res = await handle(chat('hi'), env({ GEMINI_API_KEY: 'k', FALLBACK: 'gem' }), { fetch: f });
    assert.equal(res.status, 502);
    assert.equal((await readEvents(res))[0].code, 'provider_config');
    assert.equal(f.calls.length, 1);
  });

  it('does not fall back unless FALLBACK is set', async () => {
    const f = fakeFetch(() => new Response('', { status: 429 }));
    const res = await handle(chat('hi'), env({ GEMINI_API_KEY: 'k' }), { fetch: f });
    assert.equal(res.status, 429);
    assert.equal(f.calls.length, 1);
  });

  it('falls back to a configured free model on quota before any text', async () => {
    const f = fakeFetch((url) => url.includes('groq')
      ? new Response('', { status: 429 })
      : new Response(sseBody(deltas(['from gemini']))));
    const res = await handle(chat('hi'), env({ GEMINI_API_KEY: 'k', FALLBACK: 'gem' }), { fetch: f });
    assert.equal(res.status, 200);
    const ev = await readEvents(res);
    assert.deepEqual(ev[0], { type: 'start', model: 'gem' });
    assert.equal(textOf(ev), 'from gemini');
    assert.equal(f.calls[1].url, 'https://generativelanguage.googleapis.com/v1beta/openai/chat/completions');
  });

  it('ends the stream with an error line if the provider fails mid-reply', async () => {
    const enc = new TextEncoder();
    const body = new ReadableStream({
      start(c) {
        c.enqueue(enc.encode(`data: ${JSON.stringify(deltas(['partial'])[0])}\n\n`));
        c.enqueue(enc.encode('data: {"error":{"message":"server overloaded"}}\n\n'));
        c.close();
      },
    });
    const f = fakeFetch(() => new Response(body));
    const res = await handle(chat('hi'), env({ GEMINI_API_KEY: 'k', FALLBACK: 'gem' }), { fetch: f });
    assert.equal(res.status, 200);
    const ev = await readEvents(res);
    assert.equal(textOf(ev), 'partial');
    assert.equal(ev.at(-1).type, 'error');
    assert.equal(f.calls.length, 1, 'no fallback after text was sent');
  });

  it('turns an unreachable provider into upstream error', async () => {
    const f = fakeFetch(() => { throw new TypeError('network down'); });
    const res = await handle(chat('hi'), env(), { fetch: f });
    assert.equal(res.status, 502);
    assert.equal((await readEvents(res))[0].code, 'upstream');
  });

  it('streams Workers AI in both output formats', async () => {
    for (const evs of [
      [{ response: 'Hello ' }, { response: 'there' }],
      deltas(['Hello ', 'there']),
    ]) {
      const AI = { run: async (model, opts) => {
        assert.equal(model, '@cf/x');
        assert.equal(opts.stream, true);
        return sseBody(evs);
      } };
      const res = await handle(chat('hi', { model: 'cf' }), env({ AI }));
      assert.equal(textOf(await readEvents(res)), 'Hello there');
    }
  });

  it('maps Workers AI free-allocation errors to quota', async () => {
    const AI = { run: async () => { throw new Error('4006: you have used up your daily free allocation of 10,000 neurons'); } };
    const res = await handle(chat('hi', { model: 'cf' }), env({ AI }));
    assert.equal(res.status, 429);
    assert.equal((await readEvents(res))[0].code, 'quota');
  });

  it('mock provider works without any keys', async () => {
    const res = await handle(chat('ping', { model: 'mock' }),
      env({ GROQ_API_KEY: '', MOCK_ENABLED: '1', MOCK_DELAY_MS: '0' }));
    const ev = await readEvents(res);
    assert.match(textOf(ev), /^Mock reply to "ping"[\x20-\x7E\n]*pi ~= 3\.14/);
    assert.equal(ev.at(-1).type, 'done');
  });

  it('rate limits each device separately', async () => {
    const f = fakeFetch(() => new Response(sseBody(deltas(['ok']))));
    const e = env({ RATE_PER_MIN: '2' });
    for (let i = 0; i < 2; i++) {
      assert.equal((await handle(chat('hi'), e, { fetch: f })).status, 200);
    }
    const limited = await handle(chat('hi'), e, { fetch: f });
    assert.equal(limited.status, 429);
    assert.equal((await readEvents(limited))[0].code, 'rate_limited');

    const other = new Request('https://gw.test/v1/chat', {
      method: 'POST',
      headers: { authorization: 'Bearer another-token-abcdefghij' },
      body: JSON.stringify({ messages: [{ role: 'user', content: 'hi' }] }),
    });
    assert.equal((await handle(other, e, { fetch: f })).status, 200);
  });

  it('client cancel aborts the upstream request', async () => {
    let upstreamSignal;
    const f = fakeFetch((url, init) => {
      upstreamSignal = init.signal;
      const enc = new TextEncoder();
      return new Response(new ReadableStream({
        async pull(c) {
          await new Promise((r) => setTimeout(r, 5));
          c.enqueue(enc.encode(`data: ${JSON.stringify(deltas(['x'])[0])}\n\n`));
        },
      }));
    });
    const ac = new AbortController();
    const res = await handle(req('/v1/chat', {
      method: 'POST', body: { messages: [{ role: 'user', content: 'go' }] }, signal: ac.signal,
    }), env(), { fetch: f });
    const reader = res.body.getReader();
    await reader.read();
    ac.abort();
    await reader.cancel();
    await new Promise((r) => setTimeout(r, 30));
    assert.equal(upstreamSignal.aborted, true);
  });
});
