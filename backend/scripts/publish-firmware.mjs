// Stage an ESP32 firmware build for over-the-air updates.
//
//   npm run publish-fw -- calc        (or: se, bench)
//   npm run deploy                    (uploads it with the Worker)
//
// Copies firmware/.pio/build/<variant>/firmware.bin to
// public/firmware/calcchat-<variant>-<version>.bin, records its size and
// SHA-256 in public/firmware/manifest.json, and removes older images of the
// same variant. Calculators see the update under Settings > ESP32 update.
// The version comes from firmware/include/config.h (FW_VERSION): bump it
// first, or devices will report "up to date".
import { createHash } from 'node:crypto';
import { copyFileSync, existsSync, mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const backend = join(here, '..');
const firmware = join(backend, '..', 'firmware');
const variant = process.argv[2] || 'calc';

if (!/^[a-z0-9-]{1,16}$/.test(variant)) {
  console.error('Variant must be like calc, se or bench.');
  process.exit(1);
}
const bin = join(firmware, '.pio', 'build', variant, 'firmware.bin');
if (!existsSync(bin)) {
  console.error(`No build at ${bin}\nBuild it first:  cd firmware && ~/.platformio/penv/bin/pio run -e ${variant}`);
  process.exit(1);
}
const cfg = readFileSync(join(firmware, 'include', 'config.h'), 'utf8');
const version = /#define\s+FW_VERSION\s+"(\d+\.\d+\.\d+)"/.exec(cfg)?.[1];
if (!version) {
  console.error('Could not read FW_VERSION from firmware/include/config.h');
  process.exit(1);
}

const image = readFileSync(bin);
// ESP32 app images start with magic byte 0xE9.
if (image[0] !== 0xe9 || image.length < 64 * 1024) {
  console.error('That does not look like an ESP32 app image.');
  process.exit(1);
}
const outDir = join(backend, 'public', 'firmware');
mkdirSync(outDir, { recursive: true });
const file = `calcchat-${variant}-${version}.bin`;

for (const f of readdirSync(outDir)) {
  if (f.startsWith(`calcchat-${variant}-`) && f !== file) rmSync(join(outDir, f));
}
copyFileSync(bin, join(outDir, file));

const manifestPath = join(outDir, 'manifest.json');
const manifest = existsSync(manifestPath) ? JSON.parse(readFileSync(manifestPath, 'utf8')) : {};
manifest[variant] = {
  version,
  size: image.length,
  sha256: createHash('sha256').update(image).digest('hex'),
  file,
};
writeFileSync(manifestPath, JSON.stringify(manifest, null, 2) + '\n');

console.log(`Staged ${file} (${(image.length / 1024).toFixed(0)} KB, sha256 ${manifest[variant].sha256.slice(0, 16)}...)`);
console.log('Now run:  npm run deploy');
