// What the changes drawer and the rewind dialog read from a session view.
// Pure functions over the timeline, so they are unit tested directly.
import type { GitFile } from '../../shared/protocol';
import type { SessionView, TimelineItem } from './events';

const FILE_KINDS = new Set(['edit', 'delete', 'move']);

/** Files the given timeline items changed, in the order first changed. */
export function changedFiles(items: readonly TimelineItem[]): string[] {
  const paths: string[] = [];
  for (const item of items) {
    if (item.type !== 'tool') continue;
    const { call } = item;
    if (!FILE_KINDS.has(call.kind) || call.status !== 'completed' || call.meta.denied) continue;
    const found = [
      ...call.content.flatMap((content) => (content.type === 'diff' ? [content.path] : [])),
      ...call.locations.map((location) => location.path),
    ];
    for (const path of found) if (path && !paths.includes(path)) paths.push(path);
  }
  return paths;
}

/** Changes whenever work that may touch files finishes, so the drawer reloads then. */
export function changeRevision(view: SessionView): string {
  let tools = 0;
  let turns = 0;
  for (const item of view.items) {
    if (item.type === 'turn_end') turns++;
    else if (item.type === 'tool' && item.call.kind !== 'read' && item.call.kind !== 'search' && (item.call.status === 'completed' || item.call.status === 'failed')) tools++;
  }
  return `${view.items.length}:${tools}:${turns}`;
}

export interface TurnChoice {
  turnId: string;
  text: string;
  /** Turns removed when rewinding to before this one (it included). */
  turns: number;
  /** Files those turns changed. */
  files: string[];
}

/** User turns a session can rewind to, newest first. */
export function rewindChoices(view: SessionView): TurnChoice[] {
  const users: number[] = [];
  view.items.forEach((item, index) => {
    if (item.type === 'user' && item.turnId) users.push(index);
  });
  return users
    .map((index, position) => {
      const item = view.items[index] as Extract<TimelineItem, { type: 'user' }>;
      return {
        turnId: item.turnId,
        text: item.text,
        turns: users.length - position,
        files: changedFiles(view.items.slice(index)),
      };
    })
    .reverse();
}

export type FileState = 'added' | 'modified' | 'deleted' | 'renamed' | 'untracked' | 'conflict';

/** One state for a `git status` line. */
export function gitState(file: Pick<GitFile, 'index' | 'worktree'>): FileState {
  const pair = file.index + file.worktree;
  if (pair === '??') return 'untracked';
  if (file.index === 'U' || file.worktree === 'U' || pair === 'AA' || pair === 'DD') return 'conflict';
  if (file.index === 'R' || file.index === 'C') return 'renamed';
  if (file.index === 'D' || file.worktree === 'D') return 'deleted';
  if (file.index === 'A') return 'added';
  return 'modified';
}
