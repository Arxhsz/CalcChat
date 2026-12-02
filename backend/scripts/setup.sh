#!/usr/bin/env bash
# One-shot CalcChat gateway setup:
#   asks for your Groq key (hidden), saves it to .dev.vars, checks the
#   models, creates the D1 database, deploys the Worker, stores
#   GROQ_API_KEY, DEVICE_TOKENS (bench tools) and ADMIN_TOKEN (dashboard) as
#   Cloudflare secrets, then sends one live test prompt.
# Calculators do not use DEVICE_TOKENS: they pair from the calculator and
# get their own token, approved on the dashboard (/admin).
# Run from anywhere:  bash ~/CalcChat/backend/scripts/setup.sh
set -euo pipefail

cd "$(dirname "$0")/.."
export PATH="$HOME/CE-UART/node/bin:$PATH"
export WRANGLER_SEND_METRICS=false
umask 077

say()  { printf '\n\033[1;36m==> %s\033[0m\n' "$*"; }
fail() { printf '\n\033[1;31mERROR: %s\033[0m\n' "$*" >&2; exit 1; }
# shellcheck source=lib-db.sh
. scripts/lib-db.sh

command -v node >/dev/null || fail "node not found (expected in ~/CE-UART/node/bin)"
[ -d node_modules/wrangler ] || { say "Installing dependencies"; npm install --no-fund --no-audit; }

say "Checking Cloudflare login"
WHO="$(npx wrangler whoami 2>&1 || true)"
[[ "$WHO" == *"You are logged in"* ]] || fail "Not logged in. Run: npx wrangler login"
echo "Logged in."

# ---- Groq key (hidden input, never printed) -------------------------------
say "Groq API key"
printf 'Paste your NEW Groq key (input hidden), then press Enter: '
IFS= read -rs GROQ_KEY; echo
GROQ_KEY="$(printf '%s' "$GROQ_KEY" | tr -d '[:space:]')"
[[ "$GROQ_KEY" == gsk_* && ${#GROQ_KEY} -ge 40 ]] \
  || fail "That doesn't look like a Groq key (should start with gsk_)."

say "Verifying the key and model ids with Groq"
if ! GROQ_API_KEY="$GROQ_KEY" npm run -s check-models; then
  printf 'Some models were not found (or the key was rejected). Continue anyway? [y/N] '
  read -r ans; [[ "$ans" =~ ^[Yy]$ ]] || fail "Stopped. Fix MODELS in wrangler.toml or the key."
fi

# ---- local files ----------------------------------------------------------
say "Saving key to .dev.vars (git-ignored)"
touch .dev.vars
grep -v '^GROQ_API_KEY=' .dev.vars > .dev.vars.tmp || true
printf 'GROQ_API_KEY=%s\n' "$GROQ_KEY" >> .dev.vars.tmp
mv .dev.vars.tmp .dev.vars
chmod 600 .dev.vars

say "Bench device token (for npm run chat / calcsim; calculators pair instead)"
if [ -s .device-token ]; then
  DEVICE_LINE="$(cat .device-token)"
  echo "Reusing existing token in backend/.device-token"
else
  DEVICE_LINE="calc-ce:$(node -e 'process.stdout.write(require("crypto").randomBytes(32).toString("base64url"))')"
  printf '%s\n' "$DEVICE_LINE" > .device-token
  chmod 600 .device-token
  echo "Saved to backend/.device-token (git-ignored)."
fi
DEVICE_TOKEN="${DEVICE_LINE#*:}"

ensure_database
say "Dashboard admin token"
ensure_admin_token
ensure_enroll_key

# ---- deploy + secrets -----------------------------------------------------
say "Deploying the Worker"
# Output is shown live so any wrangler prompt (e.g. registering a
# workers.dev subdomain on a new account) is visible and answerable.
DEPLOY_LOG="$(mktemp)"
npx wrangler deploy --env="" 2>&1 | tee "$DEPLOY_LOG" \
  || { rm -f "$DEPLOY_LOG"; fail "Deploy failed."; }
URL="$(grep -Eo 'https://[a-zA-Z0-9.-]+\.workers\.dev' "$DEPLOY_LOG" | head -1)"
rm -f "$DEPLOY_LOG"
[ -n "$URL" ] || fail "Could not find the workers.dev URL in the deploy output."

say "Storing secrets on Cloudflare"
printf '%s' "$GROQ_KEY"    | npx wrangler secret put GROQ_API_KEY --env=""  >/dev/null
printf '%s' "$DEVICE_LINE" | npx wrangler secret put DEVICE_TOKENS --env="" >/dev/null
echo "GROQ_API_KEY and DEVICE_TOKENS stored."
put_admin_secret
put_enroll_secret
unset GROQ_KEY
printf 'GATEWAY_URL=%s\n' "$URL" > .gateway-url

# ---- live test ------------------------------------------------------------
say "Live test against $URL"
ok=0
# A new workers.dev subdomain can take a few minutes to get DNS + TLS.
for i in $(seq 1 18); do
  code="$(curl -s -o /dev/null -w '%{http_code}' -H "authorization: Bearer $DEVICE_TOKEN" "$URL/v1/models" || true)"
  if [ "$code" = "200" ]; then ok=1; break; fi
  if [ "$code" = "000" ]; then why="DNS/TLS for the new subdomain not ready"
  else why="secrets propagating"; fi
  echo "Waiting: $why (HTTP $code, try $i/18)..."; sleep 10
done
[ "$ok" = 1 ] || fail "Gateway not reachable/accepting the token yet. Re-run this script in a few minutes (it reuses the same token)."

curl -s -H "authorization: Bearer $DEVICE_TOKEN" "$URL/v1/models"; echo
CALCCHAT_TOKEN="$DEVICE_TOKEN" npm run -s try -- \
  "In two sentences, what is the derivative of x^3?" --url "$URL"

say "Done"
echo "Gateway URL:  $URL   (also saved in backend/.gateway-url)"
echo "Dashboard:    $URL/admin   (admin token: backend/.admin-token)"
echo "Bench token:  backend/.device-token  (keep private)"
echo "Calculators:  Settings > Pair calculator, then approve the code on the dashboard."
