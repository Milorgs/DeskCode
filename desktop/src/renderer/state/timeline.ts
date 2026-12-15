// Display rules on top of the timeline: runs of reading and searching calls
// collapse into one "explored" row, as long as nothing edits or runs a
// command in between. Thoughts between such calls go inside the group.
import type { TimelineItem, ToolCallView } from './events';

export type DisplayBlock =
  | { type: 'item'; key: string; item: TimelineItem }
  | {
      type: 'explore';
      key: string;
      items: TimelineItem[];
      files: number;
      searches: number;
      running: boolean;
      failed: number;
    };

const EXPLORE_KINDS = new Set(['read', 'search']);

/** Calls that only look at things: reading, listing and searching. */
export function isExploreCall(call: ToolCallView): boolean {
  if (call.meta.denied) return false;
  return EXPLORE_KINDS.has(call.kind) && call.tool !== 'shell_output' && !call.tool.startsWith('desktop_');
}

function isExplore(item: TimelineItem): boolean {
  return item.type === 'tool' && isExploreCall(item.call);
}

/** Who an item belongs to: a member id, '' for DeskCode, null for neither. */
export function speakerOf(item: TimelineItem): string | null {
  if (item.type === 'assistant' || item.type === 'thought' || item.type === 'tool') return item.author ?? '';
  // A discussion names everyone on its own cards.
  return null;
}

export function groupTimeline(items: TimelineItem[], minimum = 2): DisplayBlock[] {
  const blocks: DisplayBlock[] = [];
  let index = 0;
  while (index < items.length) {
    const item = items[index];
    if (!isExplore(item)) {
      blocks.push({ type: 'item', key: item.key, item });
      index++;
      continue;
    }
    // Extend over explore calls and the thoughts between them.
    let end = index;
    let lastCall = index;
    // One speaker's exploring stays apart from the next speaker's.
    while (end + 1 < items.length && speakerOf(items[end + 1]) === speakerOf(item)) {
      const next = items[end + 1];
      if (isExplore(next)) lastCall = end + 1;
      else if (next.type !== 'thought') break;
      end++;
    }
    const run = items.slice(index, lastCall + 1);
    const calls = run.filter((entry): entry is Extract<TimelineItem, { type: 'tool' }> => entry.type === 'tool');
    if (calls.length < minimum) {
      for (const entry of run) blocks.push({ type: 'item', key: entry.key, item: entry });
    } else {
      blocks.push({
        type: 'explore',
        key: `g${item.key}`,
        items: run,
        files: calls.filter((entry) => entry.call.kind === 'read').length,
        searches: calls.filter((entry) => entry.call.kind === 'search').length,
        running: calls.some((entry) => entry.call.status === 'in_progress' || entry.call.status === 'pending'),
        failed: calls.filter((entry) => entry.call.status === 'failed').length,
      });
    }
    index = lastCall + 1;
  }
  return blocks;
}
