# Shared by setup.sh and upgrade.sh (sourced, not run).
# Makes sure the D1 database exists, its id is in wrangler.toml, the schema
# is applied, and an admin token exists in backend/.admin-token.

ensure_database() {
  say "Database (Cloudflare D1, free tier)"
  local id
  id="$(npx wrangler d1 list --json 2>/dev/null | node -e '
    let s = ""; process.stdin.on("data", (d) => s += d).on("end", () => {
      try { const db = JSON.parse(s).find((d) => d.name === "calcchat");
            process.stdout.write(db ? db.uuid : ""); } catch { process.stdout.write(""); } });')"
  if [ -z "$id" ]; then
    echo "Creating database 'calcchat'..."
    id="$(npx wrangler d1 create calcchat 2>&1 | grep -Eo '[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}' | head -1)"
    [ -n "$id" ] || fail "Could not create the D1 database."
  else
    echo "Using existing database 'calcchat'."
  fi
  # Put the id into the production [[d1_databases]] block (the first one).
  node -e '
    const fs = require("fs"); const f = "wrangler.toml";
    let t = fs.readFileSync(f, "utf8");
    const i = t.indexOf("database_name = \"calcchat\"");
    const j = t.indexOf("database_id = ", i);
    const k = t.indexOf("\n", j);
    t = t.slice(0, j) + `database_id = "${process.argv[1]}"` + t.slice(k);
    fs.writeFileSync(f, t);' "$id"
  echo "Applying schema..."
  CI=1 npx wrangler d1 migrations apply calcchat --remote --env="" >/dev/null \
    || fail "Schema migration failed."
  echo "Database ready."
}

ensure_admin_token() {
  if [ -s .admin-token ]; then
    ADMIN_TOKEN="$(cat .admin-token)"
    echo "Reusing admin token in backend/.admin-token"
  else
    ADMIN_TOKEN="$(node -e 'process.stdout.write(require("crypto").randomBytes(32).toString("base64url"))')"
    printf '%s\n' "$ADMIN_TOKEN" > .admin-token
    chmod 600 .admin-token
    echo "Dashboard admin token saved to backend/.admin-token (git-ignored)."
  fi
}

put_admin_secret() {
  printf '%s' "$ADMIN_TOKEN" | npx wrangler secret put ADMIN_TOKEN --env="" >/dev/null
  echo "ADMIN_TOKEN stored."
}

# Enrollment key: lets the owner's ESP32s register with just Wi-Fi + a name.
# Baked into firmware you flash from this Mac (firmware/tools/enroll_key.py),
# never committed and never put in public release images.
ensure_enroll_key() {
  if [ -s .enroll-key ]; then
    ENROLL_KEY="$(cat .enroll-key)"
    echo "Reusing enrollment key in backend/.enroll-key"
  else
    ENROLL_KEY="$(node -e 'process.stdout.write(require("crypto").randomBytes(32).toString("hex"))')"
    printf '%s\n' "$ENROLL_KEY" > .enroll-key
    chmod 600 .enroll-key
    echo "Enrollment key saved to backend/.enroll-key (git-ignored)."
  fi
}

put_enroll_secret() {
  printf '%s' "$ENROLL_KEY" | npx wrangler secret put ENROLL_KEY --env="" >/dev/null
  echo "ENROLL_KEY stored."
}
