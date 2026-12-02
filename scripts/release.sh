#!/usr/bin/env bash
# Build everything and publish a GitHub Release.
#   bash scripts/release.sh 0.2.1
# FW_VERSION (firmware/include/config.h) must equal the release version:
# that is what devices compare against. Needs: gh (logged in), PlatformIO,
# CEdev, SDCC + rabbitsign (SE app), Node, Swift.
set -euo pipefail
cd "$(dirname "$0")/.."
VER="${1:?usage: release.sh X.Y.Z}"
[[ "$VER" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || { echo "Version must be X.Y.Z"; exit 1; }
TAG="v$VER"

say() { printf '\n\033[1;36m==> %s\033[0m\n' "$*"; }
fail() { printf '\n\033[1;31mERROR: %s\033[0m\n' "$*" >&2; exit 1; }

[ -z "$(git status --porcelain)" ] || fail "Commit or stash changes first."
grep -q "#define FW_VERSION        \"$VER\"" firmware/include/config.h \
  || fail "firmware/include/config.h FW_VERSION is not $VER."
git rev-parse "$TAG" >/dev/null 2>&1 && fail "Tag $TAG already exists."
PIO="$HOME/.platformio/penv/bin/pio"
export PATH="$HOME/CE-UART/CEdev/bin:$HOME/CE-UART/node/bin:$PATH"

say "Tests"
(cd backend && npm test --silent >/dev/null) || fail "gateway tests"
make -s -C calculator-ce/tests test >/dev/null || fail "CE host tests"
make -s -C firmware/test/host test >/dev/null || fail "firmware host tests"
python3 firmware/tools/calcsim.py --selftest >/dev/null || fail "calcsim"
(cd mac-bridge && swift test >/dev/null 2>&1) || fail "Mac app tests"
echo "All tests passed."

DIST="dist/$TAG"
rm -rf "$DIST" && mkdir -p "$DIST"

say "ESP32 firmware"
VARIANTS=(calc bench)
grep -q '^\[env:se\]' firmware/platformio.ini && VARIANTS+=(se)
# Release images are public: build them WITHOUT the enrollment key, and
# make sure it really isn't in there.
for v in "${VARIANTS[@]}"; do
  (cd firmware && CALCCHAT_PUBLIC_BUILD=1 "$PIO" run -e "$v" >/dev/null) || fail "firmware build $v"
  cp "firmware/.pio/build/$v/firmware.bin" "$DIST/calcchat-$v-$VER.bin"
  if [ -s backend/.enroll-key ] && grep -q "$(cat backend/.enroll-key)" "$DIST/calcchat-$v-$VER.bin"; then
    fail "enrollment key found in the $v release image"
  fi
done


say "Calculator apps"
make -s -C calculator-ce >/dev/null || fail "CE app build"
cp calculator-ce/bin/CALCHAT.8xp "$DIST/CALCHAT-CE.8xp"
if [ -f calculator-se/makefile ]; then
  make -s -C calculator-se >/dev/null || fail "SE app build"
  cp calculator-se/bin/CALCHAT.8xk "$DIST/CALCHAT-SE.8xk"
fi

say "Mac app"
bash mac-bridge/scripts/make-app.sh >/dev/null
(cd mac-bridge/build && ditto -c -k --keepParent "CalcChat Bridge.app" "../../$DIST/CalcChat-Bridge-macOS.zip")

say "Manifest"
node -e '
  const fs = require("fs"), crypto = require("crypto");
  const [dir, ver, ...variants] = process.argv.slice(1);
  const m = {};
  for (const v of variants) {
    const file = `calcchat-${v}-${ver}.bin`;
    const b = fs.readFileSync(`${dir}/${file}`);
    if (b[0] !== 0xe9) throw new Error(`${file} is not an ESP32 image`);
    m[v] = { version: ver, size: b.length, sha256: crypto.createHash("sha256").update(b).digest("hex"), file };
  }
  fs.writeFileSync(`${dir}/manifest.json`, JSON.stringify(m, null, 2) + "\n");
' "$DIST" "$VER" "${VARIANTS[@]}"
(cd "$DIST" && shasum -a 256 * > SHA256SUMS)
ls -l "$DIST"

say "Publishing $TAG"
git tag -a "$TAG" -m "CalcChat $VER"
git push origin "$TAG"
gh release create "$TAG" "$DIST"/* --title "CalcChat $VER" --notes "$(cat <<NOTES
**ESP32 firmware $VER.** Paired calculators find it within about 10 minutes. It downloads in the background, then the calculator menu shows *ESP32 update ready*.

| File | For |
|---|---|
| \`CALCHAT-CE.8xp\` | TI-84 Plus CE app (also needs the CE C libraries) |
| \`CALCHAT-SE.8xk\` | TI-84 Plus SE / Silver Edition app (if present) |
| \`calcchat-*-$VER.bin\` + \`manifest.json\` | ESP32 firmware (read by your gateway) |
| \`CalcChat-Bridge-macOS.zip\` | CalcChat Bridge for Mac (ad-hoc signed: right-click › Open the first time) |
| \`SHA256SUMS\` | checksums |
NOTES
)"
echo "Released $TAG"
