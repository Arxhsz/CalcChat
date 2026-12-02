# CalcChat Gateway API v1 (ESP32 ↔ Cloudflare Worker)

The ESP32 never holds an AI provider key. Instead it holds a **device token**, and the gateway adds the provider key server-side.

The gateway is in `backend/`. Every response, including errors, is newline-delimited JSON (NDJSON), so the ESP32 needs one parser.

## Auth

`Authorization: Bearer <device token>` is required on everything except `/v1/health`.
Tokens are stored as the Worker secret `DEVICE_TOKENS`, formatted as `name:token,name:token`.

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
