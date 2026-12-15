import { describe, expect, it } from 'vitest';
import type { SessionMember, SessionSnapshot, StreamEvent } from '../../src/shared/protocol';
import { translate } from '../../src/renderer/i18n';
import { applyEvents, emptySummary, fromSnapshot, type SessionView } from '../../src/renderer/state/events';
import { conversationMarkdown } from '../../src/renderer/lib/export';
import { noticeFor } from '../../src/renderer/lib/notify';
import { QUOTE_LIMIT, quoteText, withQuote } from '../../src/renderer/lib/quote';

const zh = (key: Parameters<typeof translate>[1], vars?: Record<string, string | number>) => translate('zh', key, vars);
const en = (key: Parameters<typeof translate>[1], vars?: Record<string, string | number>) => translate('en', key, vars);

const SID = 'sess-c';
let seq = 0;
function ev(event: string, data: Record<string, unknown>): StreamEvent {
  return { session: SID, id: ++seq, event, data: { session_id: SID, ...data } };
}
function update(body: Record<string, unknown>): StreamEvent {
  return ev('update', { update: body });
}

const REVIEWER: SessionMember = { id: 'm1', name: '评审', persona: '', profile: 'fake', permission: 'read', join: true };

function snapshot(extra: Partial<SessionSnapshot> = {}): SessionSnapshot {
  return { ...emptySummary(SID, '/work/demo'), transcript: [], subagents: [], event_id: 0, ...extra } as SessionSnapshot;
}

describe('quoting a reply', () => {
  it('turns every line into a quote, keeping blank lines inside it', () => {
    expect(quoteText('first\n\nsecond')).toBe('> first\n>\n> second');
    expect(quoteText('  ok  ', '评审 说：')).toBe('> 评审 说：\n> ok');
  });

  it('cuts very long replies', () => {
    const quoted = quoteText('x'.repeat(QUOTE_LIMIT + 50));
    expect(quoted.endsWith('…')).toBe(true);
    expect(quoted.length).toBeLessThan(QUOTE_LIMIT + 10);
  });

  it('adds the quote after what is typed, with room to write', () => {
    expect(withQuote('', '> a')).toBe('> a\n\n');
    expect(withQuote('look at this  \n', '> a')).toBe('look at this\n\n> a\n\n');
  });
});

describe('notifications', () => {
  const view = fromSnapshot(snapshot({ title: '修复登录' }), 0);

  it('tells how a turn ended, except when the user stopped it', () => {
    expect(noticeFor(ev('turn_done', { status: 'completed' }), view, zh)).toEqual({ title: '修复登录', body: '任务完成' });
    expect(noticeFor(ev('turn_done', { status: 'plan_ready' }), view, zh)?.body).toBe('计划待批准');
    expect(noticeFor(ev('turn_done', { status: 'failed', error: '\nAPI HTTP 403\nmore' }), view, zh)?.body).toBe('任务未完成：API HTTP 403');
    expect(noticeFor(ev('turn_done', { status: 'failed' }), view, en)?.body).toBe('Not finished');
    expect(noticeFor(ev('turn_done', { status: 'cancelled' }), view, zh)).toBeNull();
    expect(noticeFor(ev('session_meta', {}), view, zh)).toBeNull();
  });

  it('says who waits for approval', () => {
    expect(noticeFor(ev('permission_request', { title: 'run make test' }), view, zh)?.body).toBe('等待批准：run make test');
    expect(noticeFor(ev('permission_request', { title: 'write a.py', author_name: '评审' }), view, en)?.body).toBe('评审 is waiting for approval: write a.py');
    expect(noticeFor(ev('permission_request', {}), undefined, zh)).toEqual({ title: 'DeskCode', body: '等待批准：需要批准' });
  });
});

describe('exporting a conversation', () => {
  function conversation(): SessionView {
    seq = 0;
    let view = fromSnapshot(snapshot({ title: '修复登录', model: 'fake-model', members: [REVIEWER] }), 0);
    view = applyEvents(
      view,
      [
        ev('user_message', { text: '修复登录', turn_id: 't1', attachments: [{ type: 'file', path: 'src/login.py' }] }),
        update({ sessionUpdate: 'agent_thought_chunk', content: { type: 'text', text: '先看代码' } }),
        update({ sessionUpdate: 'tool_call', toolCallId: 'c1', title: 'Read', kind: 'read', status: 'completed', rawInput: { path: '/work/demo/src/login.py' }, _meta: { tool: 'read_file' } }),
        update({ sessionUpdate: 'tool_call', toolCallId: 'c2', title: 'Run', kind: 'execute', status: 'failed', rawInput: { command: 'make `test`' }, _meta: { tool: 'run_shell' } }),
        update({ sessionUpdate: 'agent_message_chunk', content: { type: 'text', text: '已修复。' } }),
        update({ sessionUpdate: 'agent_message_chunk', content: { type: 'text', text: '看起来可以。' }, _meta: { author: 'm1' } }),
        ev('member_turn', { turn_id: 't1', member_id: 'm2', name: 'Tester', status: 'skipped' }),
        ev('turn_done', { turn_id: 't1', status: 'completed', tokens: 10 }),
        ev('user_message', { text: '再跑一遍', turn_id: 't2' }),
        ev('turn_done', { turn_id: 't2', status: 'failed', tokens: 0, error: 'API HTTP 403' }),
      ],
      0,
    );
    return view;
  }

  it('writes who said what, with the tools used and how turns ended', () => {
    const text = conversationMarkdown(conversation(), zh, new Date(2026, 11, 11, 9, 5), (profile) => (profile === 'fake' ? 'fake-model' : profile));
    expect(text).toBe(
      [
        '# 修复登录',
        '',
        '> /work/demo · fake-model · 导出于 2026-12-11 09:05',
        '',
        '---',
        '',
        '### 你',
        '',
        '修复登录',
        '',
        '*附件：src/login.py*',
        '',
        '### DeskCode',
        '',
        '- 读取 src/login.py',
        '- `` make `test` ``（失败）',
        '',
        '已修复。',
        '',
        '### 评审（成员 · fake-model）',
        '',
        '看起来可以。',
        '',
        '*已跳过 Tester*',
        '',
        '---',
        '',
        '### 你',
        '',
        '再跑一遍',
        '',
        '*未完成 · API HTTP 403*',
        '',
      ].join('\n'),
    );
  });

  it('leaves thoughts out and speaks the chosen language', () => {
    const text = conversationMarkdown(conversation(), en, new Date(2026, 0, 2, 3, 4));
    expect(text).not.toContain('先看代码');
    expect(text).toContain('### You');
    expect(text).toContain('### 评审 (member · fake)');
    expect(text).toContain('exported 2026-01-02 03:04');
  });
});
