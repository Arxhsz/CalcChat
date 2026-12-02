// Errors carry a gateway error code that maps 1:1 to docs/gateway-api.md.

export const STATUS = {
  auth: 401,
  removed: 401,      // the owner removed this calculator; it can rejoin
  blocked: 403,      // the owner blocked this calculator
  name_taken: 409,
  bad_request: 400,
  not_found: 404,
  rate_limited: 429,
  quota: 429,
  provider_config: 502,
  upstream: 502,
  timeout: 504,
};

export class GatewayError extends Error {
  constructor(code, message, { retryAfter, retryable = false } = {}) {
    super(message);
    this.code = code;
    this.retryAfter = retryAfter;
    // retryable: another configured (free) model may succeed.
    this.retryable = retryable;
  }

  toJSON() {
    const o = { type: 'error', code: this.code, message: this.message };
    if (this.retryAfter !== undefined) o.retry_after = this.retryAfter;
    return o;
  }
}

export function errorResponse(err) {
  const e = err instanceof GatewayError
    ? err
    : new GatewayError('upstream', 'Gateway error.');
  const headers = { 'content-type': 'application/x-ndjson' };
  if (e.retryAfter !== undefined) headers['retry-after'] = String(e.retryAfter);
  return new Response(JSON.stringify(e.toJSON()) + '\n', {
    status: STATUS[e.code] ?? 500,
    headers,
  });
}
