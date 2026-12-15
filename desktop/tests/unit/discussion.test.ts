import { describe, expect, it } from 'vitest';
import type { SavedMember } from '../../src/shared/ipc';
import { MAIN_SEAT, type SessionMember, type SessionSnapshot, type StreamEvent } from '../../src/shared/protocol';
import { translate, type Translate } from '../../src/renderer/i18n';
import { noticeFor } from '../../src/renderer/lib/notify';
import { opensAsReview, withoutVerdict } from '../../src/renderer/lib/review';
import { newSeat, nextProfile, proposeSeats } from '../../src/renderer/lib/seats';
import { applyEvents, emptySummary, emptyView, fromSnapshot, type Discussion, type SessionView } from '../../src/renderer/state/events';

const t: Translate = (key, vars) => translate('zh', key, vars);
const SID = 's1';
let seq = 0;
const ev = (event: string, data: Record<string, unknown>): StreamEvent => ({ session: SID, id: ++seq, event, data: { session_id: SID, ...data } });
const step = (type: string, data: Record<string, unknown> = {}) => ev('discussion', { turn_id: 't1', type, ...data });
const start = (): SessionView => applyEvents({ ...emptyView(emptySummary(SID, '/w')), loaded: true }, [ev('user_message', { text: '要不要限流', turn_id: 't1' })], 1000);
const table = (view: SessionView) => view.items.find((item): item is Discussion => item.type === 'discussion');

const SEATS = [
  { id: MAIN_SEAT, name: 'DeskCode', model: 'a' },
  { id: 'm1', name: '架构师', model: 'b' },
];

describe('a discussion', () => {
  it('keeps the words of speakers apart while they arrive mixed', () => {
    let view = applyEvents(start(), [step('start', { rounds: 2, members: SEATS }), step('round', { round: 1 })], 1001);
    expect(table(view)?.statements.map((said) => said.status)).toEqual(['speaking', 'speaking']);
    view = applyEvents(
      view,
      [
        step('text', { round: 1, member_id: 'm1', text: '先做' }),
        step('text', { round: 1, member_id: MAIN_SEAT, text: '同意' }),
        step('text', { round: 1, member_id: 'm1', text: '最小的' }),
        step('activity', { round: 1, member_id: MAIN_SEAT, activity: '读取 a.py' }),
      ],
      1002,
    );
    const [main, architect] = table(view)!.statements;
    expect(architect.text).toBe('先做最小的');
    // What was said on the way to a tool is not the answer.
    expect(main).toMatchObject({ text: '', activity: '读取 a.py', status: 'speaking' });
  });

  it('goes round by round to a conclusion', () => {
    const view = applyEvents(
      start(),
      [
        step('start', { rounds: 2, members: SEATS }),
        step('round', { round: 1 }),
        step('done', { round: 1, member_id: 'm1', status: 'done', text: '先做最小的' }),
        step('done', { round: 1, member_id: MAIN_SEAT, status: 'failed', error: 'HTTP 500' }),
        step('round', { round: 2 }),
        step('text', { round: 2, member_id: 'm1', text: '补一句' }),
        step('done', { round: 2, member_id: 'm1', status: 'done', text: '补一句' }),
        step('done', { round: 2, member_id: MAIN_SEAT, status: 'skipped' }),
        step('concluding'),
        step('conclusion', { text: '### 结论\n' }),
        step('conclusion', { text: '做' }),
        step('end', { status: 'done', conclusion: '### 结论\n做。' }),
        ev('turn_done', { turn_id: 't1', status: 'completed' }),
      ],
      1003,
    );
    const item = table(view)!;
    expect(item.statements.map((said) => `${said.round}:${said.member_id}:${said.status}`)).toEqual(['1:main:failed', '1:m1:done', '2:main:skipped', '2:m1:done']);
    expect(item).toMatchObject({ status: 'done', conclusion: '### 结论\n做。', rounds: 2 });
    expect(noticeFor(ev('turn_done', { status: 'completed' }), view, t)?.body).toBe('讨论有结论了');
  });

  it('comes back from a snapshot', () => {
    const snapshot = {
      ...emptySummary(SID, '/w'),
      event_id: 9,
      transcript: [
        { role: 'user', text: '要不要限流', turn_id: 't1' },
        { role: 'discussion', text: '', turn_id: 't1', rounds: 1, members: SEATS, statements: [{ round: 1, member_id: 'm1', name: '架构师', text: '要', status: 'done' }], conclusion: '做', status: 'done' },
      ],
    } as unknown as SessionSnapshot;
    expect(table(fromSnapshot(snapshot, 1))).toMatchObject({ conclusion: '做', seats: SEATS, statements: [{ text: '要' }] });
  });
});

describe('seats', () => {
  const providers = [
    { name: 'A', model: 'a' },
    { name: 'B', model: 'b' },
    { name: 'C', model: 'c' },
  ];
  const member = (id: string, name: string, profile = 'A') => ({ id, name, profile, persona: '', permission: 'read', join: false }) as SessionMember;
  const saved = (name: string, profile = 'B') => ({ name, profile, persona: '', permission: 'read', join: false, review: false, autofix: false, auto: false }) as SavedMember;

  it('fills up with roles on other models', () => {
    const seats = proposeSeats([], [], providers, 'A', t);
    expect(seats.map((seat) => [seat.name, seat.profile])).toEqual([
      ['DeskCode', 'A'],
      ['架构师', 'B'],
      ['评审', 'C'],
    ]);
    expect(seats.every((seat) => seat.on)).toBe(true);
  });

  it('seats who is here first, then the members kept', () => {
    expect(proposeSeats([member('m1', '小李'), member('m2', '小王')], [saved('老张')], providers, 'A', t).map((seat) => seat.id)).toEqual([MAIN_SEAT, 'm1', 'm2']);
    expect(proposeSeats([member('m1', '小李')], [saved('老张')], providers, 'A', t).map((seat) => seat.name)).toEqual(['DeskCode', '小李', '老张']);
    // A kept member whose model is gone is not proposed.
    expect(proposeSeats([], [saved('老张', 'gone')], providers, 'A', t).some((seat) => seat.name === '老张')).toBe(false);
  });

  it('works with a single model too', () => {
    expect(proposeSeats([], [], [{ name: 'A', model: 'a' }], 'A', t).map((seat) => seat.profile)).toEqual(['A', 'A', 'A']);
    expect(nextProfile([newSeat(saved('x', 'B')), newSeat(saved('y', 'C'))], providers, 'A')).toBe('A');
  });
});

describe('a review', () => {
  it('shows the verdict as a badge instead of a line', () => {
    expect(withoutVerdict('结论：需要修改\n\n1. 有洞')).toBe('1. 有洞');
    expect(withoutVerdict('**Verdict: pass**\nfine')).toBe('fine');
    expect(withoutVerdict('看起来不错')).toBe('看起来不错');
    expect(withoutVerdict('结论如下：\n- a')).toBe('结论如下：\n- a');
    expect(opensAsReview('## 结论：通')).toBe(true);
    expect(opensAsReview('我看了')).toBe(false);
  });

  it('marks the reply it belongs to, and says so in the notification', () => {
    const view = applyEvents(
      start(),
      [
        ev('update', { update: { sessionUpdate: 'agent_message_chunk', content: { type: 'text', text: '改好了' } } }),
        ev('update', { update: { sessionUpdate: 'agent_message_chunk', content: { type: 'text', text: '结论：需要修改' }, _meta: { author: 'm1' } } }),
        ev('member_turn', { turn_id: 't1', member_id: 'm1', name: '评审', status: 'done', verdict: 'changes' }),
        ev('turn_done', { turn_id: 't1', status: 'completed', fix_round: 1 }),
        ev('user_message', { text: '请按「评审」的审核意见修改。', turn_id: 't2', fix_round: 1 }),
      ],
      1001,
    );
    expect(view.items.filter((item) => item.type === 'assistant').map((item) => item.verdict)).toEqual([undefined, 'changes']);
    expect(view.items[view.items.length - 1]).toMatchObject({ type: 'user', turnId: 't2', fixRound: 1 });
    // The work goes on by itself: nothing to notify yet.
    expect(noticeFor(ev('turn_done', { status: 'completed', fix_round: 1 }), view, t)).toBeNull();
    const asked = { ...view, items: view.items.slice(0, -1) };
    expect(noticeFor(ev('turn_done', { status: 'completed' }), asked, t)?.body).toBe('审核认为需要修改');
  });
});
