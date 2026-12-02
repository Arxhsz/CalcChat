// Provider adapters. Each returns an async iterator of raw text deltas and
// throws GatewayError on failure. Only free-tier providers are wired up.

import { GatewayError } from './errors.js';
import { readSse } from './sse.js';

const OPENAI_COMPAT = {
  groq: { base: 'https://api.groq.com/openai/v1', key: 'GROQ_API_KEY', name: 'Groq' },
  gemini: {
    base: 'https://generativelanguage.googleapis.com/v1beta/openai',
    key: 'GEMINI_API_KEY',
    name: 'Gemini',
  },
};

// Groq (and other OpenAI-compatible APIs) report quota in response headers.
const int = (v) => (v === null || v === undefined || v === '' || !Number.isFinite(Number(v))
  ? null : Math.trunc(Number(v)));

export function rateLimitHeaders(headers, model) {
  const h = (k) => headers.get(`x-ratelimit-${k}`);
  const out = {
    model,
    limitRequests: int(h('limit-requests')),
    remainingRequests: int(h('remaining-requests')),
    resetRequests: h('reset-requests'),
    limitTokens: int(h('limit-tokens')),
    remainingTokens: int(h('remaining-tokens')),
    resetTokens: h('reset-tokens'),
  };
  const any = Object.entries(out).some(([k, v]) => k !== 'model' && v !== null);
  return any ? out : null;
}

function retryAfterSeconds(res) {
  const v = res.headers.get('retry-after');
  const n = Number(v);
  if (Number.isFinite(n) && n >= 0) return Math.ceil(n);
  return undefined;
}

async function httpError(res, providerName) {
  let detail = '';
  try {
    detail = (await res.text()).slice(0, 300);
  } catch { /* ignore */ }
  const s = res.status;
  if (s === 429) {
    const ra = retryAfterSeconds(res);
    return new GatewayError('quota',
      `${providerName} free quota used up.` + (ra ? ` Try again in ${ra}s.` : ' Try later.'),
      { retryAfter: ra, retryable: true });
  }
  if (s === 401 || s === 403) {
    return new GatewayError('provider_config', `${providerName} rejected the gateway key.`);
  }
  if (s === 400 || s === 404) {
    // Usually a retired or misspelled model id.
    console.warn(`${providerName} ${s}: ${detail}`);
    return new GatewayError('provider_config', `${providerName} rejected the request (check model id).`);
  }
  return new GatewayError('upstream', `${providerName} error ${s}.`, { retryable: s >= 500 });
}

async function* openAiCompat(kind, entry, messages, ctx) {
  const p = OPENAI_COMPAT[kind];
  const body = {
    model: entry.model,
    messages,
    stream: true,
    max_tokens: entry.maxTokens,
    temperature: 0.4,
    ...entry.extra,
  };
  // Ask for token counts in the final chunk (Groq supports this; other
  // OpenAI-compatible APIs may reject unknown options, so only Groq).
  if (kind === 'groq') body.stream_options = { include_usage: true };

  let res;
  // Call fetch unbound: workerd throws "Illegal invocation" when the
  // global fetch is called as a method of another object (ctx.fetch()).
  const doFetch = ctx.fetch;
  try {
    res = await doFetch(`${p.base}/chat/completions`, {
      method: 'POST',
      headers: {
        authorization: `Bearer ${ctx.env[p.key]}`,
        'content-type': 'application/json',
      },
      body: JSON.stringify(body),
      signal: ctx.signal,
    });
  } catch (e) {
    if (ctx.signal?.aborted) throw e;
    // Log the cause (never the key) so `wrangler tail` shows why.
    console.error(`${p.name} fetch failed: ${e?.name}: ${e?.message}`);
    throw new GatewayError('upstream', `Could not reach ${p.name}.`, { retryable: true });
  }
  ctx.limits = rateLimitHeaders(res.headers, entry.model);
  if (!res.ok) throw await httpError(res, p.name);
  if (!res.body) throw new GatewayError('upstream', `${p.name} sent no data.`, { retryable: true });

  for await (const data of readSse(res.body, ctx.signal)) {
    if (data === '[DONE]') return;
    let j;
    try {
      j = JSON.parse(data);
    } catch {
      continue;
    }
    if (j.error) {
      const msg = String(j.error.message || '').toLowerCase();
      if (msg.includes('rate') || msg.includes('quota')) {
        throw new GatewayError('quota', `${p.name} free quota used up. Try later.`);
      }
      throw new GatewayError('upstream', `${p.name} stream error.`);
    }
    const usage = j.usage || j.x_groq?.usage;
    if (usage) ctx.usage = usage;
    const choice = j.choices?.[0];
    const text = choice?.delta?.content;
    if (typeof text === 'string' && text) yield text;
    if (choice?.finish_reason === 'length') {
      ctx.finish = 'length';
    }
  }
}

async function* workersAi(entry, messages, ctx) {
  let stream;
  try {
    stream = await ctx.env.AI.run(entry.model, {
      messages,
      stream: true,
      max_tokens: entry.maxTokens,
      ...entry.extra,
    });
  } catch (e) {
    const msg = String(e?.message || e);
    // Free allocation exhausted (error 4006) or capacity limits.
    if (/4006|neuron|allocation|quota|rate/i.test(msg)) {
      throw new GatewayError('quota',
        'Workers AI free daily quota used up. Resets 00:00 UTC.', { retryable: true });
    }
    if (/not found|no such model|5007|paid/i.test(msg)) {
      throw new GatewayError('provider_config', 'Workers AI model unavailable on this plan.');
    }
    throw new GatewayError('upstream', 'Workers AI error.', { retryable: true });
  }

  for await (const data of readSse(stream, ctx.signal)) {
    if (data === '[DONE]') return;
    let j;
    try {
      j = JSON.parse(data);
    } catch {
      continue;
    }
    if (j.usage) ctx.usage = j.usage;
    // Classic format: {"response":"..."}; newer models: OpenAI-style.
    const text = typeof j.response === 'string' ? j.response
      : j.choices?.[0]?.delta?.content;
    if (typeof text === 'string' && text) yield text;
  }
}

// Local-only provider for ESP32 firmware development (MOCK_ENABLED=1).
async function* mock(entry, messages, ctx) {
  const last = messages[messages.length - 1]?.content || '';
  if (/\bquota\b/i.test(last)) {
    throw new GatewayError('quota', 'Mock quota used up. Try again in 30s.',
      { retryAfter: 30, retryable: true });
  }
  const reply = `Mock reply to "${last.slice(0, 80)}". ` +
    'This text streams in small pieces so the ESP32 and calculator can be ' +
    'tested without spending any provider quota. Unicode check: π ≈ 3.14, x² ≤ 4, café — done.';
  const delay = Number(ctx.env.MOCK_DELAY_MS ?? 30);
  for (let i = 0; i < reply.length; i += 12) {
    if (ctx.signal?.aborted) return;
    if (delay) await new Promise((r) => setTimeout(r, delay));
    yield reply.slice(i, i + 12);
  }
}

export function streamFrom(entry, messages, ctx) {
  switch (entry.provider) {
    case 'groq':
    case 'gemini':
      return openAiCompat(entry.provider, entry, messages, ctx);
    case 'workers-ai':
      return workersAi(entry, messages, ctx);
    case 'mock':
      return mock(entry, messages, ctx);
    default:
      throw new GatewayError('provider_config', 'Unknown provider.');
  }
}
