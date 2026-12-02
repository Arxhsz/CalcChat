# CalcChat Gateway (Cloudflare Worker)

This Worker sits between the ESP32 and free AI providers:

```
ESP32 --HTTPS, device token--> Worker --provider key--> Groq / Gemini / Workers AI
```

The ESP32 holds only a revocable **device token**. Provider keys exist only as Worker secrets.
Replies come back as NDJSON, already cleaned to ASCII for the calculator.
The API contract is in [docs/gateway-api.md](../docs/gateway-api.md).

## Status

| Part | State |
|---|---|
| Unit/integration tests (mocked providers) | ✅ 35 pass (`npm test`) |
| Local run in the Workers runtime (`wrangler dev`) | ✅ verified with the mock provider and real Groq |
| Deployed to Cloudflare (`calcchat-gateway.<your-subdomain>.workers.dev`) | ✅ live 2026-12-01: auth, `/v1/models`, Groq `fast` and `smart` streaming (first text ~330-430 ms) |
| Gemini, Workers AI live calls | ❌ not tested (Gemini has no key; `cf-llama` is listed but has not been called) |

**Upgrading an existing gateway to 0.2.0** (pairing, dashboard, firmware updates): `bash scripts/upgrade.sh`. It creates the free D1 database, applies the schema, makes `backend/.admin-token`, deploys and checks `/v1/health`. The Groq key and existing secrets are left as they are.

- **Dashboard (only you, log in with Cloudflare):** the `calcchat-admin` Worker. It lists every calculator with
  requests and tokens (today and all time), usage-limit bars (per-calculator daily limit, Groq requests and tokens,
  Cloudflare Workers requests), and Kick / Block / Unblock / Rename / Delete. Set it up once:
  1. `npx wrangler deploy -c wrangler.admin.toml`, then `npx wrangler secret put ADMIN_TOKEN -c wrangler.admin.toml` (paste `backend/.admin-token`).
  2. Cloudflare dashboard: Workers & Pages › calcchat-admin › Settings › Domains & Routes › workers.dev › enable **Cloudflare Access**. Note the team name and the application's **AUD** tag.
  3. `npx wrangler secret put ACCESS_TEAM -c wrangler.admin.toml`, `... ACCESS_AUD ...`, and `... ADMIN_EMAILS ...` (your email).
  Until step 3 the dashboard refuses everyone.
- **Several calculators:** each one pairs and gets its own token and usage row. Their chats live on each calculator's own ESP32, so nothing is shared. `DEVICE_DAILY_LIMIT` (default 300) stops one calculator from using up the shared free quota.
- **ESP32 firmware:** `npm run publish-fw -- calc` stages `firmware/.pio/build/calc/firmware.bin`, then `npm run deploy` uploads it. Paired devices can download it.

One-shot setup or redeploy: `bash scripts/setup.sh`. It asks for the Groq key (hidden), then saves, deploys, stores secrets, and runs a live test.

## Free-tier safety

The gateway never adds a paid provider. Only the models listed in `MODELS` can be used, and fallback is **off** unless `FALLBACK` lists model ids.
When a free quota runs out, the device gets a `quota` error (HTTP 429) with a readable message.

You still control billing on each account:

| Provider | Free tier (Dec 2026, verify in console) | How you could get billed | Keep it free |
|---|---|---|---|
| Groq | Free tier, no card; per-model limits such as ~30 req/min and ~1,000 req/day for gpt-oss-120b | Upgrading to a paid tier | Don't add a payment method |
| Gemini API | Free tier, no card; tight, frequently changed limits | Enabling billing on the Google Cloud project | Use a project with no billing. Note that free-tier prompts may be used by Google to improve its products. |
| Workers AI | 10,000 neurons/day; on the Workers **Free** plan, usage beyond that fails | On the Workers **Paid** plan, overage is billed | Stay on the Free plan, or delete the `[ai]` block from `wrangler.toml` |
| Workers (hosting) | Free plan: 100k requests/day | Paid plan | Stay on the Free plan |

The limits above come from third-party summaries and change often. The provider consoles are authoritative.

## Local development (no keys, no account)

```bash
export PATH="$HOME/CE-UART/node/bin:$PATH"
cd backend
npm install
cp .dev.vars.example .dev.vars && npm run token -- bench   # paste the token into .dev.vars
npm run dev                                               # http://127.0.0.1:8790, mock provider
npm run try -- "what is a derivative"                     # stand-in for the ESP32
npm test
```

Port 8790 is used because 8787 is taken by another local server on this machine.
The mock provider streams a fixed reply. Including the word `quota` in the prompt triggers a simulated quota error, which is useful while writing ESP32 firmware.
To try Groq locally, add `GROQ_API_KEY=...` to `.dev.vars` and run `npm run try -- "hi" --model fast`.

## Deploy

1. **Get a Groq key.** Create an account at console.groq.com, then go to API Keys. Don't add billing.
   Gemini is optional: a key from aistudio.google.com on a project without billing.
2. **Check that the configured model ids still exist:**
   ```bash
   GROQ_API_KEY=... npm run check-models
   ```
   Edit `MODELS` in `wrangler.toml` if any show `NOT FOUND`. Labels go onto the calculator, so keep them to 20 characters or fewer.
3. **Log in to Cloudflare.** This opens a browser; use a Workers Free account.
   ```bash
   npx wrangler login
   ```
4. **Set secrets.** Each command prompts for the value, so nothing lands in your shell history or in git.
   ```bash
   npx wrangler secret put GROQ_API_KEY
   npx wrangler secret put GEMINI_API_KEY      # optional
   npm run token -- calc-ce                     # then:
   npx wrangler secret put DEVICE_TOKENS        # e.g. calc-ce:<token>
   ```
5. **Deploy and smoke-test:**
   ```bash
   npm run deploy
   CALCCHAT_TOKEN=<token> npm run try -- "hello" --url https://calcchat-gateway.<your-subdomain>.workers.dev
   ```

To revoke a device, remove its entry and run `wrangler secret put DEVICE_TOKENS` again.

## Configuration (`wrangler.toml` `[vars]`)

| Var | Default | Meaning |
|---|---|---|
| `MODELS` | Groq fast/smart, Gemini Flash, CF Llama 8B | JSON list of `{id, label, provider, model, max_tokens, extra}`. `provider` is `groq`, `gemini`, `workers-ai` or `mock`. |
| `DEFAULT_MODEL` | `fast` | Used when the request has no `model` |
| `FALLBACK` | empty (off) | Comma-separated model ids to try on quota, timeout or 5xx **before any text was sent** |
| `RATE_PER_MIN` | `10` | Per-device requests per minute. Best-effort, per isolate. |
| `MAX_CONTEXT_CHARS` | `12000` | Oldest messages are dropped beyond this |
| `SYSTEM_PROMPT` | built-in | Overrides the calculator-tuned prompt in `src/config.js` |

## Layout

```
src/index.js      routes, auth, rate limit
src/chat.js       validation, context trim, model chain, NDJSON stream, timeouts
src/providers.js  Groq + Gemini (OpenAI-compatible), Workers AI binding, mock
src/sanitize.js   streaming Unicode->ASCII + Markdown/LaTeX cleanup
src/sse.js        SSE reader      src/auth.js  device tokens (constant-time)
scripts/          token generator, model checker, CLI client
test/             node:test suite with mocked providers
```

## Known limitations

- The rate limit is per isolate, not global. It protects against a runaway device, not a determined attacker with a stolen token. Revoke tokens if a device is lost.
- Groq's `gpt-oss` models may spend part of `max_tokens` on hidden reasoning. `reasoning_effort: low` keeps that small.
- Workers AI model availability on the Free plan changed in July 2026. Confirm `@cf/meta/llama-3.1-8b-instruct` in the dashboard before relying on it.
- Chat history is stored on the ESP32 (LittleFS), not in the gateway. The gateway keeps no conversation data.
