// Browser -> oam-gui-bff calls (ADR-0422..0425). Same origin only. The terminal's client
// certificate authenticates the TLS connection, the HttpOnly session cookie identifies the
// operator, and the custom header is the BFF's CSRF gate. The browser never decides access: every
// call is authorized (and audited) by the BFF.

export interface ApiResult {
  status: number;
  ok: boolean;
  body: unknown; // parsed JSON, or the raw text if the body is not JSON
}

export async function call(
  method: 'GET' | 'POST',
  path: string,
  body?: unknown,
  extraHeaders: Record<string, string> = {},
): Promise<ApiResult> {
  const headers: Record<string, string> = { accept: 'application/json', ...extraHeaders };
  let payload: string | undefined;
  if (method === 'POST') {
    headers['content-type'] = 'application/json';
    headers['x-requested-by'] = 'oam-gui';
    payload = JSON.stringify(body ?? {});
  }
  const ask = async () => {
    const resp = await fetch(path, { method, headers, body: payload, credentials: 'same-origin', cache: 'no-store' });
    return { resp, text: await resp.text() };
  };
  let answer: Awaited<ReturnType<typeof ask>>;
  try {
    // A browser drops its open requests when the computer's network changes. Reading again is harmless.
    answer = await ask().catch((e: unknown) => {
      if (method !== 'GET') throw e;
      return new Promise((r) => setTimeout(r, 500)).then(ask);
    });
  } catch {
    const detail =
      method === 'GET'
        ? 'The console gets no answer. Check the connection to it.'
        : 'No answer came back, but it may have been carried out. Look under Approvals or refresh the page before you send it again.';
    return { status: 0, ok: false, body: { title: 'No answer', detail } };
  } finally {
    payload = undefined; // drop our reference to a body that may carry SIM keys
  }
  const { resp, text } = answer;
  let parsed: unknown = text;
  try {
    parsed = text === '' ? null : JSON.parse(text);
  } catch {
    /* keep the text */
  }
  return { status: resp.status, ok: resp.ok, body: parsed };
}

export interface Me {
  userId: string;
  username: string;
  displayName: string;
  orgUnit: string;
  terminal: string;
  permissions: string[];
}
