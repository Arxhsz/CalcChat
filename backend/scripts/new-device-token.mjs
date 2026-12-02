// Generate a device token for one ESP32.
// Usage: npm run token -- <device-name>
import { randomBytes } from 'node:crypto';

const name = (process.argv[2] || 'calc1').replace(/[^a-zA-Z0-9_-]/g, '');
const token = randomBytes(32).toString('base64url');

console.log(`Device:  ${name}`);
console.log(`Token:   ${token}`);
console.log('');
console.log('Add it to the gateway (comma-separate several devices):');
console.log(`  DEVICE_TOKENS entry  ${name}:${token}`);
console.log('  npx wrangler secret put DEVICE_TOKENS');
console.log('');
console.log('Store the token on the ESP32 only. Do not commit it.');
