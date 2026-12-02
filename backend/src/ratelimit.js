// Best-effort per-device limiter (sliding 60 s window, per Worker isolate).
// It protects the free provider quota from a runaway device; it is not a
// global guarantee, because Cloudflare may run several isolates.

const windows = new Map();

export function allow(device, perMin, now = Date.now()) {
  const cutoff = now - 60000;
  let w = windows.get(device);
  if (!w) {
    w = [];
    windows.set(device, w);
  }
  while (w.length && w[0] <= cutoff) w.shift();
  if (w.length >= perMin) {
    return { ok: false, retryAfter: Math.max(1, Math.ceil((w[0] - cutoff) / 1000)) };
  }
  w.push(now);
  if (windows.size > 1000) windows.delete(windows.keys().next().value);
  return { ok: true };
}

export function resetLimits() {
  windows.clear();
}
