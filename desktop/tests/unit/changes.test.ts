import { describe, expect, it } from 'vitest';
import { changedFiles, changeRevision, gitState, rewindChoices } from '../../src/renderer/state/changes';
import { emptySummary, emptyView, type SessionView, type TimelineItem, type ToolCallView } from '../../src/renderer/state/events';

let key = 0;

function tool(path: string, extra: Partial<ToolCallView> = {}): TimelineItem {
  const call: ToolCallView = {
    id: `c${++key}`,
    tool: 'write_file',
    title: `Write ${path}`,
    kind: 'edit',
    status: 'completed',
    input: null,
    locations: [{ path }],
    content: [{ type: 'diff', path, oldText: null, newText: 'x\n' }],
    meta: {},
    ...extra,
  };
  return { type: 'tool', key: `k${key}`, call };
}

function user(turnId: string, text: string): TimelineItem {
  return { type: 'user', key: `u${++key}`, turnId, text, attachments: [] };
}

function view(items: TimelineItem[]): SessionView {
  return { ...emptyView(emptySummary('s', '/w')), items };
}

describe('changed files', () => {
  it('lists completed file edits once, in order', () => {
    const items = [
      tool('/w/a.py'),
      tool('/w/b.py'),
      tool('/w/a.py'),
      tool('/w/denied.py', { meta: { denied: true } }),
      tool('/w/failed.py', { status: 'failed' }),
      tool('/w/running.py', { status: 'in_progress' }),
      tool('/w/read.py', { kind: 'read', content: [] }),
    ];
    expect(changedFiles(items)).toEqual(['/w/a.py', '/w/b.py']);
  });

  it('offers each prompt to rewind to, newest first, with what it would undo', () => {
    const choices = rewindChoices(view([user('t1', 'first'), tool('/w/a.py'), user('t2', 'second'), tool('/w/b.py'), user('t3', 'third')]));
    expect(choices.map((choice) => [choice.turnId, choice.turns, choice.files])).toEqual([
      ['t3', 1, []],
      ['t2', 2, ['/w/b.py']],
      ['t1', 3, ['/w/a.py', '/w/b.py']],
    ]);
    expect(choices[2].text).toBe('first');
  });

  it('changes its revision when work finishes', () => {
    const before = view([user('t1', 'go'), tool('/w/a.py', { status: 'in_progress' })]);
    const after = view([user('t1', 'go'), tool('/w/a.py')]);
    expect(changeRevision(before)).not.toBe(changeRevision(after));
    const reading = view([user('t1', 'go'), tool('/w/a.py', { kind: 'read', status: 'in_progress' })]);
    const read = view([user('t1', 'go'), tool('/w/a.py', { kind: 'read' })]);
    expect(changeRevision(reading)).toBe(changeRevision(read));
  });

  it('names git status lines', () => {
    expect(gitState({ index: '?', worktree: '?' })).toBe('untracked');
    expect(gitState({ index: ' ', worktree: 'M' })).toBe('modified');
    expect(gitState({ index: 'M', worktree: ' ' })).toBe('modified');
    expect(gitState({ index: 'A', worktree: ' ' })).toBe('added');
    expect(gitState({ index: ' ', worktree: 'D' })).toBe('deleted');
    expect(gitState({ index: 'R', worktree: ' ' })).toBe('renamed');
    expect(gitState({ index: 'U', worktree: 'U' })).toBe('conflict');
    expect(gitState({ index: 'A', worktree: 'A' })).toBe('conflict');
  });
});
