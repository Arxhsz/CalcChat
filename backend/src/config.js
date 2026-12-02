// Gateway configuration from Worker vars/secrets. Model ids live in config
// (wrangler.toml MODELS) because provider catalogues change often.

export const VERSION = '0.1.0';

export const LIMITS = {
  maxMessages: 60,
  maxMessageChars: 4000,
  maxChars: 4000,          // calculator CC_MAX_RESPONSE is 4096 bytes
  maxBodyBytes: 256 * 1024,
  firstTokenMs: 25000,
  idleMs: 25000,
};

export const DEFAULT_SYSTEM_PROMPT = [
  'You are CalcChat, an assistant running on a TI-84 Plus CE graphing',
  'calculator with a small 320x240 screen (about 38 characters per line).',
  'Rules: reply in plain text only, never Markdown, tables, LaTeX or emoji.',
  'Use ASCII characters only. Write math in calculator notation, for',
  'example x^2, sqrt(x), pi, (a+b)/(2c), sin(x), 3*10^8.',
  'Be concise: prefer short paragraphs and short lines; use "1." or "-"',
  'for lists. Answer directly, then add detail only if it helps.',
  'Keep replies under about 250 words unless the user asks for more.',
].join(' ');

const PROVIDERS = new Set(['groq', 'gemini', 'workers-ai', 'mock']);

export function loadConfig(env) {
  let models;
  try {
    models = JSON.parse(env.MODELS || '[]');
  } catch {
    throw new Error('MODELS is not valid JSON');
  }
  if (!Array.isArray(models)) throw new Error('MODELS must be an array');

  const available = models.filter((m) => {
    if (!m || typeof m.id !== 'string' || !PROVIDERS.has(m.provider)) return false;
    if (typeof m.model !== 'string' && m.provider !== 'mock') return false;
    if (m.provider === 'groq') return !!env.GROQ_API_KEY;
    if (m.provider === 'gemini') return !!env.GEMINI_API_KEY;
    if (m.provider === 'workers-ai') return !!env.AI;
    if (m.provider === 'mock') return env.MOCK_ENABLED === '1';
    return false;
  }).map((m) => ({
    id: m.id,
    label: String(m.label || m.id).slice(0, 20),
    provider: m.provider,
    model: m.model,
    maxTokens: Number(m.max_tokens) || 1200,
    extra: m.extra && typeof m.extra === 'object' ? m.extra : {},
  }));

  const byId = new Map(available.map((m) => [m.id, m]));
  const def = byId.has(env.DEFAULT_MODEL) ? env.DEFAULT_MODEL : available[0]?.id;

  // Fallback is OFF unless FALLBACK lists model ids. Only configured
  // models can appear, so no paid service is ever added implicitly.
  const fallback = String(env.FALLBACK || '')
    .split(',').map((s) => s.trim()).filter((id) => byId.has(id));

  return {
    models: available,
    byId,
    defaultModel: def,
    fallback,
    ratePerMin: Math.max(1, Number(env.RATE_PER_MIN) || 10),
    maxContextChars: Math.max(1000, Number(env.MAX_CONTEXT_CHARS) || 12000),
    systemPrompt: env.SYSTEM_PROMPT || DEFAULT_SYSTEM_PROMPT,
  };
}
