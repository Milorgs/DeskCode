// Event stream of one desk serve session. Reconnects with Last-Event-ID, so
// serve replays what was missed (or sends a fresh snapshot when it cannot).
import http from 'node:http';
import https from 'node:https';
import type { StreamEvent } from '../shared/protocol';
import type { ServeClient } from './serve-client';

/** Incremental parser for text/event-stream bodies. */
export class SseParser {
  private buffer = '';
  private event = '';
  private data: string[] = [];
  private id: string | null = null;

  constructor(private readonly emit: (event: string, data: string, id: string | null) => void) {}

  push(chunk: string): void {
    this.buffer += chunk;
    let start = 0;
    for (;;) {
      const newline = this.buffer.indexOf('\n', start);
      if (newline < 0) break;
      let line = this.buffer.slice(start, newline);
      start = newline + 1;
      if (line.endsWith('\r')) line = line.slice(0, -1);
      this.line(line);
    }
    this.buffer = this.buffer.slice(start);
  }

  private line(line: string): void {
    if (line === '') {
      if (this.data.length > 0) this.emit(this.event || 'message', this.data.join('\n'), this.id);
      this.event = '';
      this.data = [];
      this.id = null;
      return;
    }
    if (line.startsWith(':')) return;
    const colon = line.indexOf(':');
    const field = colon < 0 ? line : line.slice(0, colon);
    let value = colon < 0 ? '' : line.slice(colon + 1);
    if (value.startsWith(' ')) value = value.slice(1);
    if (field === 'event') this.event = value;
    else if (field === 'data') this.data.push(value);
    else if (field === 'id') this.id = value;
  }
}

/** Events that repeat what an `update` event already says (protocol 1). */
const LEGACY_EVENTS = new Set(['chunk', 'assistant_text', 'tool_start', 'tool_end']);

const BACKOFF_MS = [300, 1000, 2000, 4000, 8000];
const IDLE_TIMEOUT_MS = 45_000;

export class SessionStream {
  private request: http.ClientRequest | null = null;
  private lastId: number | null = null;
  private stopped = false;
  private failures = 0;
  private timer: NodeJS.Timeout | null = null;

  constructor(
    private readonly client: ServeClient,
    readonly session: string,
    private readonly onEvent: (event: StreamEvent) => void,
    private readonly onState: (state: 'connected' | 'reconnecting' | 'closed') => void,
    /** Replay from after this event instead of starting with a snapshot. */
    afterEventId: number | null = null,
  ) {
    this.lastId = afterEventId;
  }

  start(): void {
    this.connect();
  }

  stop(): void {
    this.stopped = true;
    if (this.timer) clearTimeout(this.timer);
    this.timer = null;
    this.request?.destroy();
    this.request = null;
  }

  private connect(): void {
    if (this.stopped) return;
    const url = new URL(`/api/sessions/${encodeURIComponent(this.session)}/events`, this.client.baseUrl);
    const headers = this.client.headers({ Accept: 'text/event-stream', 'Cache-Control': 'no-cache' });
    if (this.lastId !== null) headers['Last-Event-ID'] = String(this.lastId);
    const transport = url.protocol === 'https:' ? https : http;
    const request = transport.request(url, { method: 'GET', headers, agent: false });
    this.request = request;
    // Callbacks of a request that was replaced must not touch the new one.
    const current = () => this.request === request && !this.stopped;
    // serve sends a comment every 15 s; a silent connection is dead.
    request.setTimeout(IDLE_TIMEOUT_MS, () => request.destroy());
    request.on('response', (response) => {
      if (!current()) {
        response.resume();
        return;
      }
      if (response.statusCode === 404) {
        // The session is gone (closed elsewhere, or serve restarted).
        response.resume();
        this.finish();
        return;
      }
      if (response.statusCode !== 200) {
        response.resume();
        this.retry(request);
        return;
      }
      this.onState('connected');
      response.setEncoding('utf8');
      const parser = new SseParser((event, data, id) => {
        if (current()) this.dispatch(event, data, id);
      });
      response.on('data', (chunk: string) => {
        if (!current()) return;
        this.failures = 0;
        parser.push(chunk);
      });
      response.on('end', () => this.retry(request));
      response.on('error', () => this.retry(request));
      response.on('close', () => this.retry(request));
    });
    request.on('error', () => this.retry(request));
    request.on('close', () => this.retry(request));
    request.end();
  }

  private dispatch(event: string, data: string, id: string | null): void {
    const numeric = id !== null && /^\d+$/.test(id) ? Number(id) : null;
    if (numeric !== null) this.lastId = numeric;
    if (LEGACY_EVENTS.has(event)) return;
    let payload: unknown;
    try {
      payload = JSON.parse(data);
    } catch {
      return;
    }
    if (event === 'snapshot' && payload && typeof payload === 'object') {
      const eventId = (payload as { event_id?: unknown }).event_id;
      if (typeof eventId === 'number') this.lastId = eventId;
    }
    this.onEvent({ session: this.session, id: numeric, event, data: payload });
    if (event === 'session_closed') this.finish();
  }

  private finish(): void {
    if (this.stopped) return;
    this.stop();
    this.onState('closed');
  }

  private retry(request: http.ClientRequest): void {
    if (this.stopped || this.request !== request || this.timer) return;
    request.destroy();
    this.request = null;
    this.onState('reconnecting');
    const delay = BACKOFF_MS[Math.min(this.failures, BACKOFF_MS.length - 1)];
    this.failures++;
    this.timer = setTimeout(() => {
      this.timer = null;
      this.connect();
    }, delay);
  }
}

/** Collects events from every stream and hands them over in batches. */
export class EventBatcher {
  private queue: StreamEvent[] = [];
  private timer: NodeJS.Timeout | null = null;

  constructor(
    private readonly flush: (events: StreamEvent[]) => void,
    private readonly delayMs = 16,
  ) {}

  push(event: StreamEvent): void {
    this.queue.push(event);
    if (!this.timer) {
      this.timer = setTimeout(() => {
        this.timer = null;
        const events = this.queue;
        this.queue = [];
        if (events.length > 0) this.flush(events);
      }, this.delayMs);
    }
  }
}
