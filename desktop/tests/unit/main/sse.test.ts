import { describe, expect, it, vi } from 'vitest';
import { EventBatcher, SseParser } from '../../../src/main/sse';

describe('SseParser', () => {
  it('splits events across chunks and joins data lines', () => {
    const seen: [string, string, string | null][] = [];
    const parser = new SseParser((event, data, id) => seen.push([event, data, id]));
    parser.push('id: 1\nevent: upd');
    parser.push('ate\ndata: {"a":1}\n\n: ping\n\n');
    parser.push('id: 2\r\nevent: x\r\ndata: line1\r\ndata: line2\r\n\r\n');
    parser.push('data: no event\n\n');
    expect(seen).toEqual([
      ['update', '{"a":1}', '1'],
      ['x', 'line1\nline2', '2'],
      ['message', 'no event', null],
    ]);
  });

  it('keeps multi-byte text intact when chunks are strings', () => {
    const seen: string[] = [];
    const parser = new SseParser((_event, data) => seen.push(data));
    parser.push('data: 你');
    parser.push('好\n\n');
    expect(seen).toEqual(['你好']);
  });
});

describe('EventBatcher', () => {
  it('delivers events together after a short delay', async () => {
    vi.useFakeTimers();
    const batches: number[][] = [];
    const batcher = new EventBatcher((events) => batches.push(events.map((event) => event.id ?? 0)), 16);
    for (let id = 1; id <= 3; id++) batcher.push({ session: 's', id, event: 'update', data: {} });
    expect(batches).toEqual([]);
    vi.advanceTimersByTime(20);
    expect(batches).toEqual([[1, 2, 3]]);
    vi.useRealTimers();
  });
});
