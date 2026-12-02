# CalcChat hand-off log

One shared file for every agent (Claude Code, Codex, anything else) working
in this repo, so the next one can pick up where the last one stopped.

**Start of a session:** read "Current state" and the newest log entries.
**End of a session (or before you stop mid-task):** update "Current state" if
it changed, and add a log entry at the top of "Log". Keep entries short.
Never put secrets here (tokens, keys, PINs): name the file or secret instead.

## Current state

- **Gateway Worker** `calcchat-gateway`: https://calcchat-gateway.<your-subdomain>.workers.dev
  (`backend/wrangler.toml`, deploy from `backend/` with `npx wrangler deploy`).
- **Owner dashboard Worker** `calcchat-admin`: https://calcchat-admin.<your-subdomain>.workers.dev
  (`backend/wrangler.admin.toml`, deploy with `npx wrangler deploy -c wrangler.admin.toml`).
  - Protected by Cloudflare Access (Zero Trust Free, team `<your-team>`),
    scope "All traffic", policy "Cloudflare account members".
  - Secrets set: `ACCESS_TEAM`, `ACCESS_AUD`, `ADMIN_TOKEN`. `ADMIN_EMAILS` (optional) not set.
- **Uncommitted work:** a large set of changes on `main` is not committed yet
  (see `git status`). Last commit: 7b028f9.
- **Live vs repo:** as of 2026-12-02 the repo matches what is deployed for both Workers.
  Deploy from this repo only, not from copies elsewhere, or the next deploy undoes work.
- **Firmware:** `firmware/src/ai/gateway.cpp` now registers the ESP32 as
  `ti84-plus-ce` / `ti84-plus-se` (from the last calculator app it saw).
  Not yet built or flashed to a real ESP32.

## Open items

- Usage limits on the dashboard keep showing the old count after the reset
  time passes (with an "awaiting new usage data" note); showing 0 would be clearer.
- Calculators registered before the model-name change show "Unknown calculator"
  until they register again.
- Dashboard device actions show "failed: auth" when the Access login expired;
  a "sign in again" message would be clearer.

## Log

Newest first. Format: `### YYYY-MM-DD — agent — short title`, then a few bullets:
what changed, what is deployed, what is left.

### 2026-12-02 — Claude Code — Access, dashboard heatmap, hand-off file
- Turned on Cloudflare Access for `calcchat-admin`; stored `ACCESS_TEAM` / `ACCESS_AUD`.
- Dashboard: usage limits and "Today by model" use labels ("Groq fast/smart");
  activity chart has a Heatmap (last year) / Bars (7 days) toggle.
  Gateway `overview` now returns 371 days of history (`backend/src/admin.js`).
- Brought the Codex copy's changes into the repo (they had been deployed from
  `~/Documents/Codex/2026-12-02/new-chat-2/calcchat-dashboard-update/`):
  reset times on limits, readable calculator model names, dialog for device
  actions, firmware + virtual ESP32 sending the calculator model.
- Backend tests: 65 pass. Nothing committed. Firmware not compiled.
- Started this file.
