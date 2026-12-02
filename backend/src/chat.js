// POST /v1/chat: validate, trim context, stream NDJSON with fallback only
// between configured free models and only before any text was sent.

import { LIMITS } from './config.js';
import { GatewayError, errorResponse } from './errors.js';
import { streamFrom } from './providers.js';
import { StreamSanitizer } from './sanitize.js';

export function validateChat(body, cfg) {
  if (!body || typeof body !== 'object' || Array.isArray(body)) {
    throw new GatewayError('bad_request', 'Body must be a JSON object.');
  }
  const modelId = body.model ?? cfg.defaultModel;
  if (!modelId) {
    throw new GatewayError('provider_config', 'No AI provider is configured on the gateway.');
  }
  const entry = cfg.byId.get(modelId);
  if (!entry) throw new GatewayError('bad_request', `Unknown model "${String(modelId).slice(0, 20)}".`);

  const msgs = body.messages;
  if (!Array.isArray(msgs) || msgs.length < 1 || msgs.length > LIMITS.maxMessages) {
    throw new GatewayError('bad_request', `Send 1 to ${LIMITS.maxMessages} messages.`);
  }
  const clean = msgs.map((m, i) => {
    if (!m || (m.role !== 'user' && m.role !== 'assistant') || typeof m.content !== 'string') {
      throw new GatewayError('bad_request', `Message ${i + 1} is invalid.`);
    }
    return { role: m.role, content: m.content.slice(0, LIMITS.maxMessageChars) };
  });
  if (clean[clean.length - 1].role !== 'user') {
    throw new GatewayError('bad_request', 'Last message must be from the user.');
  }
  if (!clean[clean.length - 1].content.trim()) {
    throw new GatewayError('bad_request', 'Empty prompt.');
  }

  // Keep the newest messages within the context budget.
  let total = 0;
  let start = clean.length;
  while (start > 0 && total + clean[start - 1].content.length <= cfg.maxContextChars) {
    total += clean[--start].content.length;
  }
  if (start === clean.length) start = clean.length - 1; // always keep the prompt
  let kept = clean.slice(start);
  while (kept.length > 1 && kept[0].role !== 'user') kept = kept.slice(1);

  let maxChars = LIMITS.maxChars;
  if (body.max_chars !== undefined) {
    const n = Number(body.max_chars);
    if (!Number.isInteger(n) || n < 1) throw new GatewayError('bad_request', 'Bad max_chars.');
    maxChars = Math.min(n, LIMITS.maxChars);
  }
  return { entry, messages: kept, maxChars };
}

// Wraps an async iterator with first-token and idle timeouts.
async function* withTimeouts(iter, abort) {
  let first = true;
  const it = iter[Symbol.asyncIterator]();
  for (;;) {
    let timer;
    const timeout = new Promise((_, reject) => {
      timer = setTimeout(() => {
        abort();
        reject(new GatewayError('timeout',
          first ? 'AI took too long to answer.' : 'AI stopped responding.',
          { retryable: first }));
      }, first ? LIMITS.firstTokenMs : LIMITS.idleMs);
    });
    let r;
    try {
      r = await Promise.race([it.next(), timeout]);
    } finally {
      clearTimeout(timer);
    }
    if (r.done) return;
    first = false;
    yield r.value;
  }
}

// Runs the model chain. Resolves to an HTTP error Response if every attempt
// fails before any text, otherwise to a 200 NDJSON stream. This gives the
// ESP32 a real status code for quota/config errors.
export async function chatResponse({ entry, messages, maxChars }, cfg, deps, request) {
  const encoder = new TextEncoder();
  const chain = [entry, ...cfg.fallback.map((id) => cfg.byId.get(id))
    .filter((m) => m && m.id !== entry.id)];
  const providerMessages = [{ role: 'system', content: cfg.systemPrompt }, ...messages];

  const { readable, writable } = new TransformStream();
  const writer = writable.getWriter();

  let upstream = null; // AbortController of the current attempt
  let cancelled = false;
  const cancelAll = () => {
    cancelled = true;
    upstream?.abort();
  };
  request.signal?.addEventListener('abort', cancelAll);
  writer.closed.catch(cancelAll); // client went away

  const send = (obj) => {
    if (!cancelled) writer.write(encoder.encode(JSON.stringify(obj) + '\n')).catch(cancelAll);
  };

  let resolveFirst;
  const first = new Promise((r) => { resolveFirst = r; });

  (async () => {
    let chars = 0;
    let finish = 'stop';
    let committed = false; // a 200 stream has been promised to the client
    let lastErr = null;
    let lastModel = entry;
    let lastCtx = null;

    const commit = (modelId) => {
      if (committed) return;
      committed = true;
      send({ type: 'start', model: modelId });
      resolveFirst(null);
    };

    for (const model of chain) {
      if (cancelled) break;
      upstream = new AbortController();
      const attempt = upstream;
      const ctx = { env: deps.env, fetch: deps.fetch, signal: attempt.signal, finish: null,
        usage: null, limits: null };
      lastModel = model;
      lastCtx = ctx;
      const san = new StreamSanitizer();
      if (model !== entry) console.log(`fallback -> ${model.id}`);

      const emit = (text) => {
        if (!text) return false;
        if (chars + text.length > maxChars) {
          text = text.slice(0, maxChars - chars);
          finish = 'length';
        }
        if (text) {
          commit(model.id);
          send({ type: 'delta', text });
          chars += text.length;
        }
        return finish === 'length';
      };

      try {
        let stopped = false;
        for await (const raw of withTimeouts(streamFrom(model, providerMessages, ctx),
          () => attempt.abort())) {
          if (emit(san.push(raw))) {
            stopped = true;
            attempt.abort();
            break;
          }
        }
        if (!stopped) emit(san.flush());
        if (ctx.finish === 'length') finish = 'length';
        commit(model.id);
        send({ type: 'done', finish, chars });
        lastErr = null;
        break;
      } catch (e) {
        if (cancelled) break;
        lastErr = e instanceof GatewayError ? e
          : new GatewayError('upstream', 'AI request failed.', { retryable: true });
        if (committed || !lastErr.retryable) break;
      }
    }

    if (lastErr) {
      if (committed) send(lastErr.toJSON());
      else resolveFirst(lastErr);
    } else if (!committed) {
      resolveFirst(new GatewayError('upstream', 'Request cancelled.'));
    }
    writer.close().catch(() => {});

    // Usage accounting never affects the reply.
    try {
      deps.report?.({
        model: lastModel,
        ok: !lastErr,
        chars,
        usage: lastCtx?.usage ?? null,
        limits: lastCtx?.limits ?? null,
      });
    } catch (e) {
      console.error('usage report failed', e);
    }
  })();

  const err = await first;
  if (err) {
    writer.abort().catch(() => {});
    return errorResponse(err);
  }
  return new Response(readable, {
    headers: {
      'content-type': 'application/x-ndjson',
      'cache-control': 'no-store',
      'x-content-type-options': 'nosniff',
    },
  });
}
