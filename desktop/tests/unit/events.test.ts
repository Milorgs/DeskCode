import { describe, expect, it } from 'vitest';
import type { SessionSnapshot, StreamEvent } from '../../src/shared/protocol';
import { applyEvents, emptySummary, emptyView, fromSnapshot, type SessionView, type TimelineItem } from '../../src/renderer/state/events';

const SID = 'sess-1';
let seq = 0;

function ev(event: string, data: Record<string, unknown>): StreamEvent {
  return { session: SID, id: ++seq, event, data: { session_id: SID, ...data } };
}
function update(update: Record<string, unknown>): StreamEvent {
  return ev('update', { update });
}
const chunk = (text: string) => update({ sessionUpdate: 'agent_message_chunk', content: { type: 'text', text } });
const thought = (text: string) => update({ sessionUpdate: 'agent_thought_chunk', content: { type: 'text', text } });

function snapshot(extra: Partial<SessionSnapshot> = {}): SessionSnapshot {
  return {
    ...emptySummary(SID, '/work'),
    transcript: [],
    subagents: [],
    event_id: 0,
    ...extra,
  } as SessionSnapshot;
}

function types(view: SessionView): string[] {
  return view.items.map((item) => item.type);
}

function last<T extends TimelineItem['type']>(view: SessionView, type: T): Extract<TimelineItem, { type: T }> {
  const found = [...view.items].reverse().find((item) => item.type === type);
  if (!found) throw new Error(`no ${type}`);
  return found as Extract<TimelineItem, { type: T }>;
}

function start(): SessionView {
  seq = 0;
  return fromSnapshot(snapshot(), 0);
}

describe('fromSnapshot', () => {
  it('rebuilds the transcript, queue, plan and approval', () => {
    const view = fromSnapshot(
      snapshot({
        running: true,
        queued: 1,
        transcript: [
          { role: 'user', text: 'first', turn_id: 't1' },
          { role: 'assistant', text: 'done' },
          { role: 'user', text: 'second', turn_id: 't2' },
          { role: 'tool', text: '▸ read_file', tool_call_id: 'c1', name: 'read_file', title: 'Read a.txt', kind: 'read', status: 'in_progress' },
          { role: 'user', text: 'third', turn_id: 't3' },
          { role: 'system', text: 'summary' },
        ],
        todos: [
          { content: 'a', status: 'completed' },
          { content: 'b', status: 'in_progress' },
        ],
        pending_approval: { request_id: 'perm-1' } as SessionSnapshot['pending_approval'],
        event_id: 42,
      }),
      1000,
    );
    expect(types(view)).toEqual(['user', 'assistant', 'user', 'tool', 'compaction']);
    expect(view.queue.map((item) => item.text)).toEqual(['third']);
    expect(view.running).toEqual(['t2']);
    expect(view.started.t2).toBe(1000);
    expect(view.plan.map((entry) => entry.status)).toEqual(['completed', 'in_progress']);
    expect(view.approval?.request_id).toBe('perm-1');
    expect(view.lastEventId).toBe(42);
    const tool = last(view, 'tool');
    expect(tool.call.tool).toBe('read_file');
    expect(tool.call.status).toBe('in_progress');
  });
});

describe('streaming', () => {
  it('joins chunks and closes the text when a tool starts', () => {
    let view = start();
    view = applyEvents(view, [ev('user_message', { text: 'hi', turn_id: 't1' }), chunk('Hel'), chunk('lo')], 100);
    expect(types(view)).toEqual(['user', 'assistant']);
    expect(last(view, 'assistant')).toMatchObject({ text: 'Hello', streaming: true });
    expect(view.running).toEqual(['t1']);
    view = applyEvents(
      view,
      [update({ sessionUpdate: 'tool_call', toolCallId: 'c1', title: 'Read a', kind: 'read', status: 'in_progress', rawInput: { path: 'a' }, _meta: { tool: 'read_file' } })],
      200,
    );
    expect(last(view, 'assistant').streaming).toBe(false);
    expect(last(view, 'tool').call).toMatchObject({ id: 'c1', tool: 'read_file', status: 'in_progress', input: { path: 'a' } });
    view = applyEvents(view, [chunk('More')], 300);
    expect(types(view)).toEqual(['user', 'assistant', 'tool', 'assistant']);
  });

  it('times a thought from its first chunk to the next block', () => {
    let view = start();
    view = applyEvents(view, [ev('user_message', { text: 'q', turn_id: 't1' }), thought('let me '), thought('see')], 1000);
    expect(last(view, 'thought')).toMatchObject({ text: 'let me see', streaming: true, startedAt: 1000 });
    view = applyEvents(view, [chunk('answer')], 4500);
    expect(last(view, 'thought')).toMatchObject({ streaming: false, endedAt: 4500 });
    expect(last(view, 'assistant').text).toBe('answer');
  });

  it('merges tool updates with diff content and meta', () => {
    let view = start();
    view = applyEvents(
      view,
      [
        ev('user_message', { text: 'edit', turn_id: 't1' }),
        update({ sessionUpdate: 'tool_call', toolCallId: 'c2', title: 'Write demo.py', kind: 'edit', status: 'in_progress', _meta: { tool: 'write_file' } }),
        update({
          sessionUpdate: 'tool_call_update',
          toolCallId: 'c2',
          status: 'completed',
          content: [{ type: 'diff', path: '/work/demo.py', oldText: null, newText: 'a\nb\n' }],
          _meta: { duration_ms: 12, added: 2, removed: 0 },
        }),
      ],
      0,
    );
    const call = last(view, 'tool').call;
    expect(call.status).toBe('completed');
    expect(call.meta).toMatchObject({ tool: 'write_file', duration_ms: 12, added: 2, removed: 0 });
    expect(call.content[0]).toMatchObject({ type: 'diff', oldText: null });
  });
});

describe('tool ids', () => {
  it('starts a new card when a later turn reuses a call id', () => {
    let view = start();
    const call = (status: string) => update({ sessionUpdate: 'tool_call', toolCallId: 'call_1', title: 'echo hi', kind: 'execute', status });
    const done = (exit: number) => update({ sessionUpdate: 'tool_call_update', toolCallId: 'call_1', status: 'completed', _meta: { exit_code: exit } });
    view = applyEvents(view, [ev('user_message', { text: 'a', turn_id: 't1' }), call('in_progress'), done(1), ev('turn_done', { turn_id: 't1', status: 'completed', tokens: 0 })], 0);
    view = applyEvents(view, [ev('user_message', { text: 'b', turn_id: 't2' }), call('in_progress'), done(0)], 0);
    const cards = view.items.filter((item) => item.type === 'tool');
    expect(cards).toHaveLength(2);
    expect(cards.map((item) => item.type === 'tool' && item.call.meta.exit_code)).toEqual([1, 0]);
  });
});

describe('turns and queue', () => {
  it('queues prompts sent while a turn runs and starts them in order', () => {
    let view = start();
    view = applyEvents(view, [ev('user_message', { text: 'one', turn_id: 't1' }), chunk('working')], 1000);
    view = applyEvents(view, [ev('user_message', { text: 'two', turn_id: 't2' })], 1500);
    expect(view.queue.map((item) => item.turnId)).toEqual(['t2']);
    expect(types(view)).toEqual(['user', 'assistant']);
    view = applyEvents(view, [ev('turn_done', { turn_id: 't1', status: 'completed', tokens: 99, state: '完成' })], 3000);
    expect(types(view)).toEqual(['user', 'assistant', 'turn_end', 'user']);
    expect(last(view, 'turn_end')).toMatchObject({ status: 'completed', tokens: 99, durationMs: 2000 });
    expect(view.queue).toEqual([]);
    expect(view.running).toEqual(['t2']);
    expect(view.started.t2).toBe(3000);
  });

  it('drops queued prompts on queue_cleared and fails open tools when a turn is cancelled', () => {
    let view = start();
    view = applyEvents(
      view,
      [
        ev('user_message', { text: 'one', turn_id: 't1' }),
        update({ sessionUpdate: 'tool_call', toolCallId: 'c1', title: 'sleep', kind: 'execute', status: 'in_progress' }),
        ev('user_message', { text: 'two', turn_id: 't2' }),
        ev('queue_cleared', { dropped: 1 }),
        ev('turn_done', { turn_id: 't1', status: 'cancelled', tokens: 0, state: '已取消' }),
      ],
      0,
    );
    expect(view.queue).toEqual([]);
    expect(view.running).toEqual([]);
    expect(last(view, 'tool').call.status).toBe('failed');
    expect(last(view, 'turn_end').status).toBe('cancelled');
  });

  it('shows and clears approvals', () => {
    let view = start();
    view = applyEvents(view, [ev('user_message', { text: 'x', turn_id: 't1' }), ev('permission_request', { request_id: 'perm-1', risk: 'execute', options: [] })], 0);
    expect(view.approval?.request_id).toBe('perm-1');
    view = applyEvents(view, [ev('permission_resolved', { request_id: 'perm-0', allow: true })], 0);
    expect(view.approval).not.toBeNull();
    view = applyEvents(view, [ev('permission_resolved', { request_id: 'perm-1', allow: false, option: 'reject' })], 0);
    expect(view.approval).toBeNull();
  });
});

describe('meta, plan, subagents and replays', () => {
  it('applies session_meta, mode updates and plans', () => {
    let view = start();
    view = applyEvents(
      view,
      [
        ev('session_meta', { title: 'Fix bug', model: 'm', context_percent: 37, saved: true }),
        update({ sessionUpdate: 'current_mode_update', currentModeId: 'edit' }),
        update({ sessionUpdate: 'plan', entries: [{ content: 'a', status: 'pending', priority: 'medium' }] }),
      ],
      0,
    );
    expect(view.summary).toMatchObject({ title: 'Fix bug', model: 'm', context_percent: 37, saved: true, mode: 'edit', id: SID });
    expect(view.plan).toHaveLength(1);
  });

  it('updates one subagent row through its lifecycle', () => {
    let view = start();
    view = applyEvents(
      view,
      [
        ev('subagent', { agent_id: 'a1', agent: 'coder', status: 'started', prompt: 'p' }),
        ev('subagent', { agent_id: 'a1', agent: 'coder', status: 'running', step: 2, tool: 'read_file' }),
        ev('subagent', { agent_id: 'a1', agent: 'coder', status: 'completed', summary: 'ok', tokens: 50 }),
      ],
      0,
    );
    expect(types(view)).toEqual(['subagent']);
    expect(last(view, 'subagent').agent).toMatchObject({ status: 'completed', prompt: 'p', summary: 'ok', step: 2 });
  });

  it('ignores events it has already applied and restarts from a snapshot', () => {
    let view = start();
    const message = ev('user_message', { text: 'x', turn_id: 't1' });
    const first = chunk('a');
    view = applyEvents(view, [message, first], 0);
    view = applyEvents(view, [first], 0);
    expect(last(view, 'assistant').text).toBe('a');
    view = applyEvents(view, [{ session: SID, id: 50, event: 'snapshot', data: snapshot({ transcript: [{ role: 'user', text: 'fresh', turn_id: 't9' }], event_id: 50 }) }], 0);
    expect(types(view)).toEqual(['user']);
    expect(view.lastEventId).toBe(50);
    expect(view.running).toEqual([]);
  });

  it('keeps the same object when a batch changes nothing', () => {
    const view = emptyView(emptySummary(SID));
    expect(applyEvents(view, [], 0)).toBe(view);
  });
});
