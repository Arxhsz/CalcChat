#!/usr/bin/env bash
# Upgrade an existing CalcChat gateway (already set up with setup.sh) to the
# version with pairing, the usage dashboard and firmware updates:
#   creates the D1 database (free tier) if needed, applies the schema,
#   makes a dashboard admin token, deploys, and checks /v1/health.
# Your Groq key and existing secrets are left as they are.
# Run:  bash ~/CalcChat/backend/scripts/upgrade.sh
set -euo pipefail

cd "$(dirname "$0")/.."
export PATH="$HOME/CE-UART/node/bin:$PATH"
export WRANGLER_SEND_METRICS=false
umask 077

say()  { printf '\n\033[1;36m==> %s\033[0m\n' "$*"; }
fail() { printf '\n\033[1;31mERROR: %s\033[0m\n' "$*" >&2; exit 1; }
# shellcheck source=lib-db.sh
. scripts/lib-db.sh

[ -d node_modules/wrangler ] || { say "Installing dependencies"; npm install --no-fund --no-audit; }
say "Checking Cloudflare login"
[[ "$(npx wrangler whoami 2>&1 || true)" == *"You are logged in"* ]] || fail "Not logged in. Run: npx wrangler login"

say "Running tests"
npm test --silent >/dev/null || fail "Tests failed; not deploying."
echo "Tests passed."

ensure_database
say "Dashboard admin token"
ensure_admin_token
ensure_enroll_key

say "Deploying"
npx wrangler deploy --env="" 2>&1 | tail -n 12
put_admin_secret
put_enroll_secret

URL="$(sed -n 's/^GATEWAY_URL=//p' .gateway-url 2>/dev/null || true)"
[ -n "$URL" ] || fail "backend/.gateway-url missing; run setup.sh instead."
say "Checking $URL"
for i in $(seq 1 12); do
  if curl -fsS "$URL/v1/health" | grep -q '"db":true'; then ok=1; break; fi
  sleep 5
done
[ "${ok:-0}" = 1 ] || fail "Gateway did not report a database yet. Wait a minute and open $URL/admin"

say "Setup PIN"
PIN="$(curl -fsS -H "authorization: Bearer $ADMIN_TOKEN" "$URL/v1/admin/setup-pin" | node -pe 'JSON.parse(require("fs").readFileSync(0)).pin' 2>/dev/null || true)"
[ -n "$PIN" ] && echo "Setup PIN for new calculators: ${PIN:0:4} ${PIN:4:4}  (also on the dashboard)"

say "Done"
echo "Dashboard:   the calcchat-admin Worker (npx wrangler deploy -c wrangler.admin.toml; Cloudflare Access)"
echo "Admin token: backend/.admin-token  (paste it on the dashboard; keep private)"
echo "New calculator: Welcome -> Wi-Fi -> name, all on the calculator (setup PIN only for an ESP32 without the key)."
