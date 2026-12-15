import { describe, expect, it } from 'vitest';
import type { SessionMember, SessionSnapshot, StreamEvent } from '../../src/shared/protocol';
import { applyEvents, emptySummary, fromSnapshot, type SessionView, type TimelineItem } from '../../src/renderer/state/events';
import { groupTimeline, speakerOf } from '../../src/renderer/state/timeline';
import { initial, memberHue, memberNameProblem } from '../../src/renderer/lib/members';

const SID = 'sess-m';
let seq = 0;

function ev(event: string, data: Record<string, unknown>): StreamEvent {
  return { session: SID, id: ++seq, event, data: { session_id: SID, ...data } };
}
function update(body: Record<string, unknown>): StreamEvent {
  return ev('update', { update: body });
}
/** A message chunk, from a member when author is given. */
function say(text: string, author?: string): StreamEvent {
  return update({ sessionUpdate: 'agent_message_chunk', content: { type: 'text', text }, ...(author ? { _meta: { author } } : {}) });
}

const REVIEWER: SessionMember = { id: 'm1', name: 'Reviewer', persona: '', profile: 'p', permission: 'read', join: true };
const TESTER: SessionMember = { id: 'm2', name: '测试', persona: '', profile: 'p', permission: 'chat', join: false };

function snapshot(extra: Partial<SessionSnapshot> = {}): SessionSnapshot {
  return { ...emptySummary(SID, '/work'), transcript: [], subagents: [], event_id: 0, ...extra } as SessionSnapshot;
}

function start(members: SessionMember[] = [REVIEWER, TESTER]): SessionView {
  seq = 0;
  return fromSnapshot(snapshot({ members }), 0);
}

function only<T extends TimelineItem['type']>(view: SessionView, type: T): Extract<TimelineItem, { type: T }>[] {
  return view.items.filter((item): item is Extract<TimelineItem, { type: T }> => item.type === type);
}

describe('member updates', () => {
  it('keeps each speaker in its own message, in order', () => {
    let view = start();
    view = applyEvents(
      view,
      [
        ev('user_message', { text: 'q', turn_id: 't1' }),
        say('main answer'),
        say('looks ', 'm1'),
        say('fine', 'm1'),
        say('agreed', 'm2'),
        ev('member_turn', { turn_id: 't1', member_id: 'm2', name: '测试', status: 'done' }),
        ev('turn_done', { turn_id: 't1', status: 'completed', tokens: 3 }),
      ],
      0,
    );
    const messages = only(view, 'assistant');
    expect(messages.map((item) => [item.author ?? '', item.authorName ?? '', item.text, item.streaming])).toEqual([
      ['', '', 'main answer', false],
      ['m1', 'Reviewer', 'looks fine', false],
      ['m2', '测试', 'agreed', false],
    ]);
    expect(view.items.map((item) => item.type)).toEqual(['user', 'assistant', 'assistant', 'assistant', 'turn_end']);
  });

  it('does not mix up tool calls that share an id across speakers', () => {
    let view = start();
    view = applyEvents(
      view,
      [
        ev('user_message', { text: 'q', turn_id: 't1' }),
        update({ sessionUpdate: 'tool_call', toolCallId: 'call_0', title: 'Read a', kind: 'read', status: 'completed', _meta: { tool: 'read_file' } }),
        update({ sessionUpdate: 'tool_call', toolCallId: 'call_0', title: 'Read b', kind: 'read', status: 'in_progress', _meta: { tool: 'read_file', author: 'm1' } }),
        update({ sessionUpdate: 'tool_call_update', toolCallId: 'call_0', status: 'failed', _meta: { author: 'm1' } }),
      ],
      0,
    );
    const tools = only(view, 'tool');
    expect(tools.map((item) => [item.author ?? '', item.call.title, item.call.status])).toEqual([
      ['', 'Read a', 'completed'],
      ['m1', 'Read b', 'failed'],
    ]);
  });

  it('notes a member that failed or was skipped', () => {
    let view = start();
    view = applyEvents(
      view,
      [
        ev('user_message', { text: 'q', turn_id: 't1' }),
        say('partial', 'm1'),
        ev('member_turn', { turn_id: 't1', member_id: 'm1', name: 'Reviewer', status: 'skipped' }),
        ev('member_turn', { turn_id: 't1', member_id: 'gone', name: 'Old name', status: 'failed', error: 'The member model request failed.' }),
      ],
      0,
    );
    expect(only(view, 'assistant')[0].streaming).toBe(false);
    expect(only(view, 'member_note').map((item) => [item.author, item.authorName, item.status, item.error])).toEqual([
      ['m1', 'Reviewer', 'skipped', ''],
      ['gone', 'Old name', 'failed', 'The member model request failed.'],
    ]);
  });

  it('takes member names from session_meta as they change', () => {
    let view = start([]);
    view = applyEvents(view, [ev('session_meta', { members: [{ ...REVIEWER, name: 'Critic' }], round: { speaker: 'm1', queue: ['m2'] } })], 0);
    view = applyEvents(view, [ev('user_message', { text: 'q', turn_id: 't1' }), say('hi', 'm1')], 0);
    expect(only(view, 'assistant')[0].authorName).toBe('Critic');
    expect(view.summary.round).toEqual({ speaker: 'm1', queue: ['m2'] });
  });

  it('rebuilds members\' words from a snapshot', () => {
    const view = fromSnapshot(
      snapshot({
        members: [{ ...REVIEWER, name: 'Renamed' }],
        transcript: [
          { role: 'user', text: 'q', turn_id: 't1' },
          { role: 'assistant', text: 'main' },
          { role: 'tool', text: 'x', tool_call_id: 'c1', name: 'read_file', title: 'Read a', kind: 'read', status: 'completed', author: 'm1' },
          { role: 'assistant', text: 'note', author: 'm1', author_name: 'Reviewer' },
          { role: 'assistant', text: 'bye', author: 'm9', author_name: 'Left' },
        ],
      }),
      0,
    );
    expect(view.items.map((item) => [item.type, speakerOf(item), 'authorName' in item ? (item.authorName ?? '') : ''])).toEqual([
      ['user', null, ''],
      ['assistant', '', ''],
      ['tool', 'm1', 'Renamed'],
      ['assistant', 'm1', 'Renamed'],
      ['assistant', 'm9', 'Left'],
    ]);
  });
});

describe('grouping by speaker', () => {
  let n = 0;
  const read = (author?: string): TimelineItem => {
    const id = `c${++n}`;
    return {
      type: 'tool',
      key: id,
      ...(author ? { author } : {}),
      call: { id, tool: 'read_file', title: '', kind: 'read', status: 'completed', input: null, locations: [], content: [], meta: {} },
    };
  };

  it('keeps one speaker\'s exploring apart from the next', () => {
    const blocks = groupTimeline([read(), read(), read('m1'), read('m1'), read('m2')]);
    expect(blocks.map((block) => [block.type, block.type === 'explore' ? block.items.length : 1])).toEqual([
      ['explore', 2],
      ['explore', 2],
      ['item', 1],
    ]);
  });
});

describe('member names and looks', () => {
  const others = [REVIEWER, TESTER];

  it('follows serve\'s rules for names', () => {
    expect(memberNameProblem('Architect', others)).toBeNull();
    expect(memberNameProblem('架构师', others)).toBeNull();
    expect(memberNameProblem('qa-2_x', others)).toBeNull();
    expect(memberNameProblem('  ', others)).toBe('members.nameRequired');
    expect(memberNameProblem('two words', others)).toBe('members.nameChars');
    expect(memberNameProblem('a@b', others)).toBe('members.nameChars');
    expect(memberNameProblem('评审，二', others)).toBe('members.nameChars');
    expect(memberNameProblem('x'.repeat(25), others)).toBe('members.nameTooLong');
    expect(memberNameProblem('十'.repeat(24), others)).toBeNull();
    expect(memberNameProblem('deskcode', others)).toBe('members.nameReserved');
    expect(memberNameProblem('reviewer', others)).toBe('members.nameTaken');
    expect(memberNameProblem('Reviewer', [TESTER])).toBeNull();
  });

  it('gives each member a stable colour and initial', () => {
    expect(memberHue('评审')).toBe(memberHue('评审'));
    for (const roles of [['架构师', '评审', '测试', '产品'], ['Architect', 'Reviewer', 'Tester', 'Product']]) expect(new Set(roles.map(memberHue)).size).toBe(4);
    expect(initial('reviewer')).toBe('R');
    expect(initial('测试')).toBe('测');
    expect(initial('😀ok')).toBe('😀');
  });
});
