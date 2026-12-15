// REST calls to desk serve. Runs in the main process only: the token stays
// here, and requests carry no Origin header, so serve's origin check does not
// apply to them.
import type { ApiResult } from '../shared/ipc';

export class ServeClient {
  constructor(
    readonly baseUrl: string,
    private readonly token: string | null,
  ) {}

  headers(extra: Record<string, string> = {}): Record<string, string> {
    const headers: Record<string, string> = { Accept: 'application/json', ...extra };
    if (this.token) headers.Authorization = `Bearer ${this.token}`;
    return headers;
  }

  async request<T>(method: 'GET' | 'POST' | 'PATCH' | 'DELETE', path: string, body?: unknown, timeoutMs = 30_000): Promise<ApiResult<T>> {
    const init: RequestInit = {
      method,
      headers: this.headers(body === undefined ? {} : { 'Content-Type': 'application/json' }),
      signal: AbortSignal.timeout(timeoutMs),
    };
    if (body !== undefined) init.body = JSON.stringify(body);
    let response: Response;
    try {
      response = await fetch(this.baseUrl + path, init);
    } catch (error) {
      const timedOut = error instanceof Error && (error.name === 'TimeoutError' || error.name === 'AbortError');
      return { ok: false, status: 0, error: timedOut ? 'timeout' : 'unreachable' };
    }
    let data: unknown = null;
    try {
      const text = await response.text();
      data = text ? JSON.parse(text) : null;
    } catch {
      data = null;
    }
    if (!response.ok) {
      const message =
        data && typeof data === 'object' && typeof (data as { error?: unknown }).error === 'string'
          ? (data as { error: string }).error
          : `HTTP ${response.status}`;
      // A 409 for an already open conversation names the session to switch to.
      if (data && typeof data === 'object' && typeof (data as { session_id?: unknown }).session_id === 'string') {
        return { ok: false, status: response.status, error: message, sessionId: (data as { session_id: string }).session_id };
      }
      return { ok: false, status: response.status, error: message };
    }
    return { ok: true, data: data as T };
  }
}

export function encodePath(segment: string): string {
  return encodeURIComponent(segment);
}
