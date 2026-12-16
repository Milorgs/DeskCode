import { describe, expect, it } from 'vitest';
import type { SavedMember } from '../../src/shared/ipc';
import { MAIN_SEAT, type SessionMember, type SessionSnapshot, type StreamEvent } from '../../src/shared/protocol';
import { translate, type Translate } from '../../src/renderer/i18n';
import { noticeFor } from '../../src/renderer/lib/notify';
import { candidatesOf, draftMembers, nextProfile, seatsOf } from '../../src/renderer/lib/seats';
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
  const saved = (name: string, profile = 'B') => ({ name, profile, persona: '', permission: 'read', join: false, auto: false }) as SavedMember;

  it('seats DeskCode and who is in the conversation, nobody else', () => {
    expect(seatsOf([], 'A', []).map((seat) => seat.name)).toEqual(['DeskCode']);
    const seats = seatsOf([member('m1', '小李', 'B'), member('m2', '小王')], 'A', ['小王']);
    expect(seats.map((seat) => [seat.id, seat.profile, seat.on])).toEqual([
      [MAIN_SEAT, 'A', true],
      ['m1', 'B', true],
      ['m2', 'A', false],
    ]);
  });

  it('offers members, those kept and the roles, in an order that stays', () => {
    const kept = [saved('老张'), saved('走了', 'gone')];
    const before = candidatesOf(seatsOf([member('m1', '小李')], 'A', []), kept, providers, t);
    expect(before.map((person) => [person.name, person.on])).toEqual([
      ['DeskCode', true],
      ['小李', true],
      // One whose model is gone is not offered.
      ['老张', false],
      ['架构师', false],
      ['产品', false],
      ['测试', false],
    ]);
    const after = candidatesOf(seatsOf([member('m1', '小李'), member('m2', '架构师', 'C')], 'A', []), kept, providers, t);
    expect(after.map((person) => person.name)).toEqual(before.map((person) => person.name));
    expect(after[3]).toEqual({ name: '架构师', profile: 'C', on: true });
  });

  it('suggests a model the others do not use', () => {
    expect(candidatesOf(seatsOf([], 'A', []), [], providers, t)[1].invite).toMatchObject({ name: '架构师', profile: 'B' });
    expect(candidatesOf(seatsOf([member('m1', 'x', 'B')], 'A', []), [], providers, t).find((person) => person.name === '产品')?.profile).toBe('C');
    expect(nextProfile([{ profile: 'A' }], [{ name: 'A', model: 'a' }], 'A')).toBe('A');
  });

  it('shows members chosen before the conversation starts like any other', () => {
    expect(draftMembers([{ ...saved('老张'), auto: true }])).toEqual([{ id: 'new:老张', name: '老张', profile: 'B', persona: '', permission: 'read', join: false }]);
  });
});
