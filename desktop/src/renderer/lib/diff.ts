// Line diffs for tool cards and approval previews: Myers' O(ND) algorithm
// on the part that differs, plus a parser for the unified diffs serve sends
// when a file is too large for both texts.

export type DiffKind = 'equal' | 'insert' | 'delete';

export interface DiffLine {
  kind: DiffKind;
  text: string;
  /** 1-based line numbers; absent on the side the line does not exist. */
  oldLine?: number;
  newLine?: number;
}

export interface Hunk {
  oldStart: number;
  oldLines: number;
  newStart: number;
  newLines: number;
  lines: DiffLine[];
}

/** Lines of a text; a final newline does not start another line. */
export function splitLines(text: string | null | undefined): string[] {
  if (!text) return [];
  const lines = text.split('\n');
  if (lines[lines.length - 1] === '') lines.pop();
  return lines;
}

/** Edit script turning a into b. Past maxD edits the middle becomes one replacement. */
export function diffLines(a: string[], b: string[], maxD = 1500): DiffLine[] {
  let start = 0;
  while (start < a.length && start < b.length && a[start] === b[start]) start++;
  let endA = a.length;
  let endB = b.length;
  while (endA > start && endB > start && a[endA - 1] === b[endB - 1]) {
    endA--;
    endB--;
  }
  const out: DiffLine[] = [];
  for (let i = 0; i < start; i++) out.push({ kind: 'equal', text: a[i], oldLine: i + 1, newLine: i + 1 });
  const middle = myers(a, start, endA, b, start, endB, maxD);
  let oldLine = start + 1;
  let newLine = start + 1;
  for (const op of middle) {
    if (op.kind === 'equal') out.push({ kind: 'equal', text: op.text, oldLine: oldLine++, newLine: newLine++ });
    else if (op.kind === 'delete') out.push({ kind: 'delete', text: op.text, oldLine: oldLine++ });
    else out.push({ kind: 'insert', text: op.text, newLine: newLine++ });
  }
  for (let i = endA; i < a.length; i++) out.push({ kind: 'equal', text: a[i], oldLine: oldLine++, newLine: newLine++ });
  return out;
}

interface Op {
  kind: DiffKind;
  text: string;
}

function myers(a: string[], a0: number, a1: number, b: string[], b0: number, b1: number, maxD: number): Op[] {
  const n = a1 - a0;
  const m = b1 - b0;
  const replaceAll = (): Op[] => [
    ...a.slice(a0, a1).map((text) => ({ kind: 'delete' as const, text })),
    ...b.slice(b0, b1).map((text) => ({ kind: 'insert' as const, text })),
  ];
  if (n === 0 || m === 0) return replaceAll();
  const max = Math.min(n + m, maxD);
  const offset = max + 1;
  let v = new Int32Array(2 * max + 3);
  // trace[d] holds the frontier before step d for diagonals -d..d.
  const trace: Int32Array[] = [];
  let found = -1;
  for (let d = 0; d <= max && found < 0; d++) {
    trace.push(v.slice(offset - d, offset + d + 1));
    const next = v.slice();
    for (let k = -d; k <= d; k += 2) {
      let x: number;
      if (k === -d || (k !== d && v[offset + k - 1] < v[offset + k + 1])) x = v[offset + k + 1];
      else x = v[offset + k - 1] + 1;
      let y = x - k;
      while (x < n && y < m && a[a0 + x] === b[b0 + y]) {
        x++;
        y++;
      }
      next[offset + k] = x;
      if (x >= n && y >= m) {
        found = d;
        break;
      }
    }
    v = next;
  }
  if (found < 0) return replaceAll();
  // Walk back through the saved frontiers.
  const ops: Op[] = [];
  let x = n;
  let y = m;
  for (let d = found; d > 0; d--) {
    const prev = trace[d];
    const at = (k: number) => prev[k + d];
    const k = x - y;
    const down = k === -d || (k !== d && at(k - 1) < at(k + 1));
    const prevK = down ? k + 1 : k - 1;
    const prevX = at(prevK);
    const prevY = prevX - prevK;
    while (x > prevX && y > prevY) {
      ops.push({ kind: 'equal', text: a[a0 + x - 1] });
      x--;
      y--;
    }
    if (down) {
      ops.push({ kind: 'insert', text: b[b0 + y - 1] });
      y--;
    } else {
      ops.push({ kind: 'delete', text: a[a0 + x - 1] });
      x--;
    }
  }
  while (x > 0 && y > 0) {
    ops.push({ kind: 'equal', text: a[a0 + x - 1] });
    x--;
    y--;
  }
  return ops.reverse();
}

export function diffStat(lines: DiffLine[]): { added: number; removed: number } {
  let added = 0;
  let removed = 0;
  for (const line of lines) {
    if (line.kind === 'insert') added++;
    else if (line.kind === 'delete') removed++;
  }
  return { added, removed };
}

/** Changed regions with `context` unchanged lines around each. */
export function toHunks(lines: DiffLine[], context = 3): Hunk[] {
  const hunks: Hunk[] = [];
  const changed: number[] = [];
  lines.forEach((line, index) => {
    if (line.kind !== 'equal') changed.push(index);
  });
  if (changed.length === 0) return hunks;
  let start = Math.max(0, changed[0] - context);
  let end = Math.min(lines.length, changed[0] + context + 1);
  const ranges: [number, number][] = [];
  for (const index of changed.slice(1)) {
    if (index - context <= end) end = Math.min(lines.length, index + context + 1);
    else {
      ranges.push([start, end]);
      start = Math.max(0, index - context);
      end = Math.min(lines.length, index + context + 1);
    }
  }
  ranges.push([start, end]);
  for (const [from, to] of ranges) {
    const slice = lines.slice(from, to);
    const firstOld = slice.find((line) => line.oldLine !== undefined)?.oldLine;
    const firstNew = slice.find((line) => line.newLine !== undefined)?.newLine;
    hunks.push({
      oldStart: firstOld ?? 0,
      oldLines: slice.filter((line) => line.kind !== 'insert').length,
      newStart: firstNew ?? 0,
      newLines: slice.filter((line) => line.kind !== 'delete').length,
      lines: slice,
    });
  }
  return hunks;
}

/** Hunks of a unified diff; header lines (---, +++, diff, index) are skipped. */
export function parseUnifiedDiff(text: string): Hunk[] {
  const hunks: Hunk[] = [];
  let hunk: Hunk | null = null;
  let oldLine = 0;
  let newLine = 0;
  for (const raw of text.split('\n')) {
    const header = /^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@/.exec(raw);
    if (header) {
      oldLine = Number(header[1]);
      newLine = Number(header[3]);
      hunk = {
        oldStart: oldLine,
        oldLines: header[2] === undefined ? 1 : Number(header[2]),
        newStart: newLine,
        newLines: header[4] === undefined ? 1 : Number(header[4]),
        lines: [],
      };
      hunks.push(hunk);
      continue;
    }
    if (!hunk) continue;
    if (raw.startsWith('+')) hunk.lines.push({ kind: 'insert', text: raw.slice(1), newLine: newLine++ });
    else if (raw.startsWith('-')) hunk.lines.push({ kind: 'delete', text: raw.slice(1), oldLine: oldLine++ });
    else if (raw.startsWith(' ')) hunk.lines.push({ kind: 'equal', text: raw.slice(1), oldLine: oldLine++, newLine: newLine++ });
    else if (raw.startsWith('\\')) continue;
    else if (raw === '' && hunk.lines.length > 0) continue;
  }
  return hunks;
}

/** Whether a text looks like a unified diff (as approval previews of edits do). */
export function looksLikeDiff(text: string): boolean {
  return /^@@ -\d+(?:,\d+)? \+\d+(?:,\d+)? @@/m.test(text);
}

/**
 * Approval previews of file edits use DeskCode's own compact format: a
 * summary line, "@@ line N @@" headers (translated), then "- ", "+ " and
 * "  " prefixed lines. Returns null for other text.
 */
export function parsePreviewDiff(text: string): { summary: string; hunks: Hunk[] } | null {
  const lines = text.split('\n');
  if (!lines.some((line) => /^@@ .*\d+.* @@$/.test(line))) return null;
  if (!lines.some((line) => line.startsWith('+ ') || line.startsWith('- ') || line === '+' || line === '-')) return null;
  const summary: string[] = [];
  const hunks: Hunk[] = [];
  let hunk: Hunk | null = null;
  let oldLine = 1;
  let newLine = 1;
  for (const line of lines) {
    const header = /^@@ .*?(\d+).* @@$/.exec(line);
    if (header) {
      oldLine = newLine = Number(header[1]);
      hunk = { oldStart: oldLine, oldLines: 0, newStart: newLine, newLines: 0, lines: [] };
      hunks.push(hunk);
      continue;
    }
    if (!hunk) {
      summary.push(line);
      continue;
    }
    const mark = line.slice(0, 2);
    const body = line.slice(2);
    if (mark === '+ ' || line === '+') {
      hunk.lines.push({ kind: 'insert', text: body, newLine: newLine++ });
      hunk.newLines++;
    } else if (mark === '- ' || line === '-') {
      hunk.lines.push({ kind: 'delete', text: body, oldLine: oldLine++ });
      hunk.oldLines++;
    } else if (mark === '  ' || line === '') {
      hunk.lines.push({ kind: 'equal', text: body, oldLine: oldLine++, newLine: newLine++ });
      hunk.oldLines++;
      hunk.newLines++;
    } else {
      // "… N more lines" notes.
      hunk.lines.push({ kind: 'equal', text: line });
    }
  }
  return { summary: summary.join('\n').trim(), hunks };
}

/** One row of a side-by-side diff; a side is empty where the line does not exist. */
export interface SplitRow {
  left?: DiffLine;
  right?: DiffLine;
}

/** Pairs each run of removed lines with the added lines that replace it. */
export function toSplitRows(lines: DiffLine[]): SplitRow[] {
  const rows: SplitRow[] = [];
  let i = 0;
  while (i < lines.length) {
    if (lines[i].kind === 'equal') {
      rows.push({ left: lines[i], right: lines[i] });
      i++;
      continue;
    }
    const removed: DiffLine[] = [];
    const added: DiffLine[] = [];
    while (i < lines.length && lines[i].kind !== 'equal') {
      (lines[i].kind === 'delete' ? removed : added).push(lines[i]);
      i++;
    }
    for (let k = 0; k < Math.max(removed.length, added.length); k++) rows.push({ left: removed[k], right: added[k] });
  }
  return rows;
}

/**
 * The changed middle of a pair of lines, as [start, endA, endB]: a[start..endA)
 * was replaced by b[start..endB). Null when the lines share too little for a
 * highlight to help.
 */
export function changedSpan(a: string, b: string): [number, number, number] | null {
  let start = 0;
  const limit = Math.min(a.length, b.length);
  while (start < limit && a[start] === b[start]) start++;
  let endA = a.length;
  let endB = b.length;
  while (endA > start && endB > start && a[endA - 1] === b[endB - 1]) {
    endA--;
    endB--;
  }
  const kept = start + (a.length - endA);
  if (kept === 0 || kept < Math.min(a.length, b.length) * 0.3) return null;
  return [start, endA, endB];
}
