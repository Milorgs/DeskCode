// Finding text in what is on screen. Matches are Ranges painted through the
// CSS Custom Highlight API, so the page itself is never changed.

const BLOCKS = 'p,li,pre,td,th,h1,h2,h3,h4,h5,h6,blockquote,article,header,button,div';

/** Every match of query under root, in reading order, also across the spans of highlighted code. */
export function findMatches(root: Element, query: string, limit = 2000): Range[] {
  const wanted = query.toLowerCase();
  if (!wanted.trim()) return [];
  const nodes: { node: Text; start: number }[] = [];
  let text = '';
  let block: Element | null = null;
  const walker = document.createTreeWalker(root, NodeFilter.SHOW_TEXT);
  for (let node = walker.nextNode() as Text | null; node; node = walker.nextNode() as Text | null) {
    const parent = node.parentElement;
    if (!parent || parent.closest('svg,textarea,input,[aria-hidden="true"]')) continue;
    const holder = parent.closest(BLOCKS);
    // Words of two paragraphs are not next to each other.
    if (holder !== block) text += '\0';
    block = holder;
    nodes.push({ node, start: text.length });
    text += node.data;
  }
  let haystack = text.toLowerCase();
  // A few letters change length in lower case, which would shift every position after them.
  if (haystack.length !== text.length) haystack = text;
  const ranges: Range[] = [];
  let cursor = 0;
  const locate = (position: number, end: boolean): { node: Text; offset: number } => {
    while (cursor + 1 < nodes.length && nodes[cursor + 1].start <= position - (end ? 1 : 0)) cursor++;
    const { node, start } = nodes[cursor];
    return { node, offset: position - start };
  };
  for (let at = haystack.indexOf(wanted); at >= 0 && ranges.length < limit; at = haystack.indexOf(wanted, at + wanted.length)) {
    const range = document.createRange();
    const from = locate(at, false);
    range.setStart(from.node, from.offset);
    const to = locate(at + wanted.length, true);
    range.setEnd(to.node, to.offset);
    ranges.push(range);
  }
  return ranges;
}

const highlights = (): { set(name: string, value: unknown): void; delete(name: string): void } | null =>
  (globalThis.CSS as unknown as { highlights?: Map<string, unknown> } | undefined)?.highlights ?? null;

export function paintMatches(ranges: Range[], current: number): void {
  const registry = highlights();
  const Highlight = (globalThis as unknown as { Highlight?: new (...ranges: Range[]) => unknown }).Highlight;
  if (!registry || !Highlight) return;
  registry.set('find', new Highlight(...ranges.filter((_, index) => index !== current)));
  registry.set('find-current', new Highlight(...ranges.slice(current, current + 1)));
}

export function clearMatches(): void {
  highlights()?.delete('find');
  highlights()?.delete('find-current');
}
