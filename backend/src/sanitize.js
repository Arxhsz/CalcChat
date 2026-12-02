// Streaming text cleaner: turns model output into printable ASCII for a
// 320x240 (or 96x64) calculator screen. Safe across chunk boundaries.

const MAP = new Map(Object.entries({
  '‘': "'", '’': "'", '‚': "'", '‛': "'",
  '“': '"', '”': '"', '„': '"', '′': "'", '″': '"',
  '–': '-', '—': '-', '―': '-', '−': '-', '‐': '-',
  '‑': '-', '…': '...', ' ': ' ', ' ': ' ', ' ': ' ',
  '​': '', '﻿': '',
  '×': '*', '⋅': '*', '·': '*', '÷': '/', '∕': '/',
  '±': '+/-', '∓': '-/+', '≤': '<=', '≥': '>=',
  '≠': '!=', '≈': '~=', '≡': '==', '∞': 'inf',
  '√': 'sqrt', '∛': 'cbrt', 'π': 'pi', 'Π': 'Pi',
  '°': ' deg', '∠': 'angle ', '∑': 'sum', '∏': 'prod',
  '∫': 'integral ', '∂': 'd', '∇': 'grad ', 'Δ': 'delta ',
  'δ': 'delta', 'θ': 'theta', 'α': 'alpha', 'β': 'beta',
  'γ': 'gamma', 'λ': 'lambda', 'μ': 'u', 'µ': 'u',
  'σ': 'sigma', 'Σ': 'Sigma', 'ω': 'omega', 'Ω': 'Ohm',
  'φ': 'phi', 'ε': 'epsilon', 'ρ': 'rho', 'τ': 'tau',
  '→': '->', '←': '<-', '↔': '<->', '⇒': '=>', '⇔': '<=>',
  '∈': ' in ', '∩': ' and ', '∪': ' or ', '∀': 'for all ',
  '∃': 'exists ', '∴': 'therefore ',
  '•': '-', '●': '-', '◦': '-', '‣': '-', '⁃': '-',
  '²': '^2', '³': '^3', '¹': '^1', '⁰': '^0', '⁴': '^4',
  '⁵': '^5', '⁶': '^6', '⁷': '^7', '⁸': '^8', '⁹': '^9',
  'ⁿ': '^n', '½': '1/2', '¼': '1/4', '¾': '3/4',
  '⅓': '1/3', '⅔': '2/3', '€': 'EUR', '£': 'GBP',
  '©': '(c)', '®': '(R)', '™': '(TM)', '✓': 'v', '✔': 'v',
  '✗': 'x', '✘': 'x',
  '₀': '0', '₁': '1', '₂': '2', '₃': '3', '₄': '4',
  '₅': '5', '₆': '6', '₇': '7', '₈': '8', '₉': '9',
}));

// Big operators with limits: \lim_{x \to 2} -> "lim(x->2) ",
// \sum_{k=1}^{n} -> "sum(k=1 to n) ", \int_{0}^{1} -> "integral(0 to 1) ".
const BIG_OPS = { lim: 'lim', sum: 'sum', prod: 'prod', int: 'integral' };
function bigOperators(s) {
  return s.replace(
    /\\(lim|sum|prod|int)\s*(?:_\{([^{}]*)\}|_([A-Za-z0-9]))?\s*(?:\^\{([^{}]*)\}|\^([A-Za-z0-9]))?\s*/g,
    (_, op, lo1, lo2, hi1, hi2) => {
      const lo = lo1 ?? lo2;
      const hi = hi1 ?? hi2;
      const name = BIG_OPS[op];
      if (lo === undefined && hi === undefined) return `${name} `;
      return `${name}(${lo ?? ''}${hi !== undefined ? ` to ${hi}` : ''}) `;
    },
  );
}

// Parenthesise a fraction part unless it is a single number or name.
const group = (t) => (/^\s*(?:\d+(?:\.\d+)?|[A-Za-z]+)\s*$/.test(t) ? t.trim() : `(${t.trim()})`);

const SIMPLE_LATEX = [
  [/\\(?:,|;|:|!|quad|qquad)\s*/g, ' '],
  [/\s*\\to\b\s*/g, '->'],
  [/\\(?:rightarrow|Rightarrow|implies)\b\s*/g, '=>'],
  [/\\(sin|cos|tan|sec|csc|cot|arcsin|arccos|arctan|sinh|cosh|tanh|ln|log|exp|max|min|det|gcd)\b/g, '$1'],
  [/\\(?:d|t)frac\{/g, '\\frac{'],
  [/\\[()[\]]/g, ''],
  [/\s*\\(?:cdot|times)\b\s*/g, '*'],
  [/\\div\b\s*/g, '/'],
  [/\s*\\pm\b\s*/g, ' +/- '],
  [/\\(?:le|leq)\b\s*/g, '<='],
  [/\\(?:ge|geq)\b\s*/g, '>='],
  [/\\neq?\b\s*/g, '!='],
  [/\\approx\b\s*/g, '~='],
  [/\\infty\b/g, 'inf'],
  [/\\pi\b/g, 'pi'],
  [/\\theta\b/g, 'theta'],
  [/\\sqrt\{([^{}]*)\}/g, 'sqrt($1)'],
  [/\\frac\{([^{}]*)\}\{([^{}]*)\}/g, (_, a, b) => `${group(a)}/${group(b)}`],
  [/\\sqrt\[([^\]]*)\]\{([^{}]*)\}/g, 'root($1, $2)'],
  // x_{n+1} -> x_(n+1), x_{1} -> x_1, e^{2x} -> e^(2x), x^{2} -> x^2
  [/([_^])\{(\d+(?:\.\d+)?|[A-Za-z])\}/g, '$1$2'],
  [/([_^])\{([^{}]*)\}/g, '$1($2)'],
  [/\\(?:left|right)\b/g, ''],
  [/\\(?:text|mathrm|mathbf)\{([^{}]*)\}/g, '$1'],
];

function asciiChar(ch) {
  if (MAP.has(ch)) return MAP.get(ch);
  // Accented letters: decompose and drop the marks (é -> e).
  const base = ch.normalize('NFKD').replace(/[̀-ͯ]/g, '');
  if (base && /^[\x20-\x7E]+$/.test(base)) return base;
  return '?';
}

export function toAscii(s) {
  let out = '';
  for (const ch of s) {
    const c = ch.codePointAt(0);
    if (ch === '\n' || (c >= 0x20 && c <= 0x7e)) out += ch;
    else if (ch === '\t') out += ' ';
    else if (ch === '\r') continue;
    else out += asciiChar(ch);
  }
  return out;
}

// Markdown + light LaTeX cleanup on a complete piece of text.
function cleanMarkup(s) {
  // $...$ / $$...$$ around math (contains \ ^ _ { }); prices like $5 stay.
  s = s.replace(/\$\$?([^$\n]*[\\^_{}][^$\n]*?)\$\$?/g, '$1');
  s = bigOperators(s);
  // Twice, so one level of nesting (\frac{\sqrt{x}}{2}) resolves.
  for (let pass = 0; pass < 2; pass++) {
    for (const [re, rep] of SIMPLE_LATEX) s = s.replace(re, rep);
  }
  return s
    .replace(/```[a-zA-Z0-9_+-]*\n?/g, '')   // code fences
    .replace(/`/g, '')                       // inline code ticks
    .replace(/\*\*|__/g, '')                 // bold
    .replace(/^[ \t]*#{1,6}[ \t]+/gm, '')    // headings
    .replace(/^([ \t]*)[*+][ \t]+/gm, '$1- ') // bullets
    .replace(/^[ \t]*(?:-{3,}|\*{3,}|_{3,})[ \t]*$/gm, ''); // rules
}

function latexStart(line) {
  const m = /\s*(?:\\(?:[a-zA-Z]|$)|[_^](?:\{|$))/.exec(line);
  return m ? m.index : -1;
}

function latexOpen(line) {
  let depth = 0;
  for (const ch of line) {
    if (ch === '{') depth++;
    else if (ch === '}' && depth > 0) depth--;
  }
  return depth > 0 || /(?:\\[a-zA-Z]*|[\\_^]|[_^][A-Za-z0-9]|\}|\]|\s)$/.test(line);
}

export class StreamSanitizer {
  constructor() {
    this.carry = '';
    this.blankRun = 0;   // newlines already emitted in a row
    this.atLineStart = true;
  }

  // Process a chunk; returns text that is safe to emit now.
  push(chunk) {
    return this.#run(this.carry + chunk, false);
  }

  flush() {
    return this.#run(this.carry, true);
  }

  #run(text, final) {
    let keep = '';
    if (!final) {
      // Hold back anything that could be the start of a markup token or a
      // LaTeX command split across chunks.
      const lastNl = text.lastIndexOf('\n');
      const tail = text.slice(lastNl + 1);
      let cut = text.length;
      const m = /(?:[*_`\\]+|\\[a-zA-Z{}]*|\{[^}]*)$/.exec(text);
      if (m) cut = Math.min(cut, m.index);
      // A LaTeX expression on this line that may still be growing (open
      // brace, trailing command, sub/superscript, or a group that another
      // {..}/^/_ could follow): hold it from its start so it converts whole.
      const start = latexStart(tail);
      if (start >= 0 && latexOpen(tail)) cut = Math.min(cut, lastNl + 1 + start);
      // Trailing spaces may belong to a following " \cdot" etc.
      const ws = /[ \t]+$/.exec(text);
      if (ws) cut = Math.min(cut, ws.index);
      // An unclosed $ on this line may open inline math: wait for its pair.
      const dollars = tail.split('$').length - 1;
      if (dollars % 2 === 1) cut = Math.min(cut, lastNl + 1 + tail.lastIndexOf('$'));
      // Line start: may still become a heading/bullet/fence.
      if (/^[ \t]*[#*+`\-_]*[ \t]*$/.test(tail) && tail.length < 8) {
        cut = Math.min(cut, lastNl + 1);
      }
      // Never hold more than 64 chars (bounded latency).
      if (text.length - cut > 64) cut = text.length - 64;
      keep = text.slice(cut);
      text = text.slice(0, cut);
    }
    this.carry = keep;

    // A sentinel stops line-start rules (bullets, headings) matching when
    // this segment begins in the middle of a line, e.g. "2 " + "* 3".
    const SENT = '\u0001';
    let cleaned = cleanMarkup(this.atLineStart ? text : SENT + text);
    if (!this.atLineStart) cleaned = cleaned.replace(SENT, '');
    let out = toAscii(cleaned);
    // Collapse 3+ newlines to 2, across chunk boundaries.
    let res = '';
    for (const ch of out) {
      if (ch === '\n') {
        if (this.blankRun < 2) res += ch;
        this.blankRun++;
      } else {
        res += ch;
        this.blankRun = 0;
      }
    }
    if (res) this.atLineStart = res.endsWith('\n');
    return res;
  }
}
