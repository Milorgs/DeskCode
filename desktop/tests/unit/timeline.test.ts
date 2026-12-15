import { describe, expect, it } from 'vitest';
import type { TimelineItem, ToolCallView } from '../../src/renderer/state/events';
import { groupTimeline } from '../../src/renderer/state/timeline';

let n = 0;
function tool(kind: ToolCallView['kind'], extra: Partial<ToolCallView> = {}): TimelineItem {
  const id = `c${++n}`;
  return {
    type: 'tool',
    key: id,
    call: { id, tool: '', title: '', kind, status: 'completed', input: null, locations: [], content: [], meta: {}, ...extra },
  };
}
const thought = (): TimelineItem => ({ type: 'thought', key: `t${++n}`, text: '…', streaming: false, startedAt: 0, endedAt: 1 });
const text = (): TimelineItem => ({ type: 'assistant', key: `a${++n}`, text: 'hi', streaming: false });

describe('groupTimeline', () => {
  it('groups consecutive reads and searches, counting each', () => {
    const blocks = groupTimeline([tool('read'), tool('search'), tool('read')]);
    expect(blocks).toHaveLength(1);
    expect(blocks[0]).toMatchObject({ type: 'explore', files: 2, searches: 1, running: false });
  });

  it('keeps a lone read as a normal row', () => {
    expect(groupTimeline([tool('read'), text()]).map((block) => block.type)).toEqual(['item', 'item']);
  });

  it('breaks groups at edits, commands and text', () => {
    const blocks = groupTimeline([tool('read'), tool('read'), tool('edit'), tool('read'), tool('search'), text(), tool('read'), tool('execute')]);
    expect(blocks.map((block) => block.type)).toEqual(['explore', 'item', 'explore', 'item', 'item', 'item']);
  });

  it('takes thoughts between explore calls into the group but not trailing ones', () => {
    const items = [tool('read'), thought(), tool('search'), thought(), text()];
    const blocks = groupTimeline(items);
    expect(blocks.map((block) => block.type)).toEqual(['explore', 'item', 'item']);
    expect(blocks[0].type === 'explore' && blocks[0].items).toHaveLength(3);
  });

  it('reports running and failed calls, and leaves denied calls outside', () => {
    const blocks = groupTimeline([tool('read', { status: 'in_progress' }), tool('read', { status: 'failed' }), tool('read', { meta: { denied: true } })]);
    expect(blocks[0]).toMatchObject({ type: 'explore', running: true, failed: 1 });
    expect(blocks[1].type).toBe('item');
  });

  it('keeps the group key stable as the group grows', () => {
    const first = tool('read');
    const a = groupTimeline([first, tool('read')]);
    const b = groupTimeline([first, tool('read'), tool('search')]);
    expect(a[0].key).toBe(b[0].key);
  });
});
