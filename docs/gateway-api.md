# CalcChat Gateway API v1 (ESP32 ↔ Cloudflare Worker)

The ESP32 never holds an AI provider key. Instead it holds a **device token**, and the gateway adds the provider key server-side.

The gateway is in `backend/`. Every response, including errors, is newline-delimited JSON (NDJSON), so the ESP32 needs one parser.

## Auth

Device endpoints need `Authorization: Bearer <device token>`. Paired calculators have tokens in D1 (stored as SHA-256). Static `DEVICE_TOKENS` entries still work for bench tools and show as `static:<name>`.

Exempt: `/v1/health`, `/v1/pair/*`, and `/admin` (the page; its API needs the admin token). Static tokens use the Worker secret `DEVICE_TOKENS` (`name:token,name:token`).

## Self-registration (no token yet)

Setup happens entirely on the calculator: Wi-Fi, then a name. The ESP32 then
registers itself and gets its own device token. Nothing is typed on a website.

`POST /v1/pair/register` `{"device_id": "<32 hex>", "name": "Desk CE", "key": "<64 hex>", "model": "...", "firmware": "x.y.z"}`
returns `{"token": "<64 hex>", "name": "Desk CE"}`. The token is stored hashed.

Proof that the ESP32 belongs to the owner, one of:

- `key`: the enrollment key (Worker secret `ENROLL_KEY`, kept in `backend/.enroll-key`).
  Firmware built and flashed from the owner's computer has it baked in and keeps
  it in NVS through factory resets and OTA updates. Public release images never
  contain it (`scripts/release.sh` builds them with `CALCCHAT_PUBLIC_BUILD=1` and
  checks).
- `pin`: the owner's 8-digit setup PIN (dashboard), for an ESP32 without the key.

Limits: wrong keys and wrong PINs count together, 5 per hour per address and 30
per hour overall; past either, registration answers 429 until the hour ends.
At most `MAX_DEVICES` active calculators. Setting up the same ESP32 again
replaces its token. The old code-approval endpoints (`/v1/pair/start`,
`/v1/pair/poll`, `/v1/admin/pair`) are gone.

## Firmware (device token)

- `GET /v1/firmware/latest?variant=calc|se|bench` returns `{"version", "size", "sha256", "path"}`, or 404 if none is published.
- `GET <path>` returns the image (`application/octet-stream`, with Content-Length).

Images are published with `npm run publish-fw -- <variant>` followed by `npm run deploy`.

## Admin (ADMIN_TOKEN)

- `GET /v1/admin/overview` returns devices, usage (7 days by day; today by device and by model), the last Groq rate-limit headers per model, Worker request counts, and the configured free-plan figures.
- `POST /v1/admin/devices/<id>/kick|block|unblock|rename|delete`. `rename` takes `{"name"}`.
  - `kick`: off the network. The calculator's next request gets 401 `removed`; the ESP32 drops its token and the calculator shows a Rejoin screen (it rejoins with its name).
  - `block`: off the network and its registration is refused (403 `blocked`) until `unblock`.
- `GET|POST /v1/admin/setup-pin`: show or replace the fallback setup PIN.
- Names are unique, ignoring case, among calculators that are on the server or blocked: registering or renaming to a used name answers 409 `name_taken`.

The owner dashboard is a separate Worker, `calcchat-admin` (`wrangler.admin.toml`, page in `admin-public/`),
behind Cloudflare Access: you log in with Cloudflare, and it also checks the Access token itself
(`src/access.js`, fails closed). It reaches this API over a Service Binding, adding the admin token itself.

## Usage accounting

Each chat adds one row update per device, model and UTC day: requests, errors, characters, and prompt/completion tokens (when the provider reports them).
For Groq, the gateway also records the `x-ratelimit-*` headers from every reply, which are the provider's own remaining-quota numbers.
`DEVICE_DAILY_LIMIT` caps AI requests per calculator per day (429 `quota`).

## `GET /v1/health`

`{"ok":true,"version":"0.1.0"}`

## `GET /v1/models`

```json
{"default":"fast","models":[{"id":"fast","label":"Groq fast"},{"id":"smart","label":"Groq smart"}]}
```

`label` is at most 20 characters and goes straight onto the calculator (`SETTING_GET MODEL_OPTIONS`).
Only models whose provider key is configured are listed.

## `POST /v1/chat`

Request body:

```json
{
  "model": "fast",
  "messages": [
    {"role": "user", "content": "what is a derivative"},
    {"role": "assistant", "content": "..."},
    {"role": "user", "content": "example?"}
  ],
  "max_chars": 4000
}
```

The fields are validated as follows:

- `model` is optional and defaults to `DEFAULT_MODEL`. An unknown id returns `bad_request`.
- `messages` must contain 1–60 messages. Roles are `user` or `assistant` only; the system prompt is server-side. The last message must be `user`. Each message is capped at 4000 characters.
- The oldest messages are dropped to stay within `MAX_CONTEXT_CHARS` (default 12000). This means the ESP32 can send a conversation's whole stored history.
- `max_chars` defaults to 4000 and is capped at 4000. That matches the calculator's 4096-byte response limit.

Response: `200 application/x-ndjson`, streamed as one JSON object per line:

```
{"type":"start","model":"fast"}
{"type":"delta","text":"A derivative measures "}
{"type":"delta","text":"how fast a function changes."}
{"type":"done","finish":"stop","chars":52}
```

Every `text` value is already **printable ASCII plus `\n`**. Unicode is transliterated (`π`→`pi`, `×`→`*`, `≤`→`<=`, `é`→`e`), Markdown emphasis, headings and code fences are removed, and anything else becomes `?`.

`finish` is one of:

| Value | Meaning |
|---|---|
| `stop` | normal end |
| `length` | hit `max_chars` or the token limit |
| `cancelled` | the client disconnected |

### Errors

Before the stream starts, the gateway returns an HTTP error status. Once the stream has started, it ends with an error line. Both carry the same object:

```
{"type":"error","code":"quota","message":"Free quota used up. Try again in 60s.","retry_after":60}
```

| `code` | HTTP | Meaning | Calculator `CC_ERR_*` |
|---|---|---|---|
| `auth` | 401 | Missing or unknown device token | `CC_ERR_AI` |
| `bad_request` | 400 | Invalid body | `CC_ERR_BAD_PAYLOAD` |
| `rate_limited` | 429 | Per-device limit (`RATE_PER_MIN`) exceeded | `CC_ERR_QUOTA` |
| `quota` | 429 | Provider's free quota exhausted (no paid fallback) | `CC_ERR_QUOTA` |
| `provider_config` | 502 | Provider rejected the gateway's key or model | `CC_ERR_AI` |
| `upstream` | 502 | Provider error or bad stream | `CC_ERR_AI` |
| `timeout` | 504 | No first token within 25 s, or no token for 25 s | `CC_ERR_AI` |

`message` is short, plain ASCII written for the calculator screen. The ESP32 can forward it unchanged as the protocol `ERROR` text or a `STREAM` error chunk.

## Cancellation

Closing the HTTP connection aborts the upstream request (this happens when the calculator sends `CANCEL`).
