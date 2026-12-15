import { describe, expect, it } from 'vitest';
import { changedSpan, diffLines, diffStat, looksLikeDiff, parsePreviewDiff, parseUnifiedDiff, splitLines, toHunks, toSplitRows } from '../../src/renderer/lib/diff';

const lines = (text: string) => splitLines(text);

describe('splitLines', () => {
  it('does not count a final newline as a line', () => {
    expect(splitLines('a\nb\n')).toEqual(['a', 'b']);
    expect(splitLines('a\nb')).toEqual(['a', 'b']);
    expect(splitLines('')).toEqual([]);
    expect(splitLines(null)).toEqual([]);
  });
});

describe('diffLines', () => {
  it('finds a minimal edit script with line numbers', () => {
    const ops = diffLines(lines('a\nb\nc\nd\n'), lines('a\nx\nc\nd\ne\n'));
    expect(ops.map((op) => `${op.kind[0]}${op.text}`)).toEqual(['ea', 'db', 'ix', 'ec', 'ed', 'ie']);
    expect(diffStat(ops)).toEqual({ added: 2, removed: 1 });
    const inserted = ops.find((op) => op.text === 'e');
    expect(inserted).toMatchObject({ kind: 'insert', newLine: 5 });
    expect(ops.find((op) => op.text === 'b')).toMatchObject({ kind: 'delete', oldLine: 2 });
  });

  it('treats a new file as all insertions', () => {
    expect(diffStat(diffLines([], lines('1\n2\n3\n')))).toEqual({ added: 3, removed: 0 });
  });

  it('matches the C++ statistics on a large shuffled file', () => {
    const before = Array.from({ length: 3000 }, (_, i) => `line ${i}`);
    const after = before.map((line, i) => (i % 7 === 0 ? `${line} changed` : line));
    const ops = diffLines(before, after);
    const changed = before.filter((_, i) => i % 7 === 0).length;
    expect(diffStat(ops)).toEqual({ added: changed, removed: changed });
    expect(ops.filter((op) => op.kind !== 'insert')).toHaveLength(before.length);
  });

  it('falls back to a whole replacement past the edit limit', () => {
    const ops = diffLines(lines('a\nb\nc\n'), lines('x\ny\nz\n'), 2);
    expect(diffStat(ops)).toEqual({ added: 3, removed: 3 });
  });
});

describe('hunks', () => {
  it('cuts unchanged runs down to the context', () => {
    const before = Array.from({ length: 30 }, (_, i) => `l${i}`);
    const after = [...before];
    after[2] = 'changed';
    after[25] = 'changed too';
    const hunks = toHunks(diffLines(before, after), 3);
    expect(hunks).toHaveLength(2);
    expect(hunks[0]).toMatchObject({ oldStart: 1, newStart: 1 });
    expect(hunks[1].oldStart).toBe(23);
  });

  it('parses unified diffs', () => {
    const text = '--- a/x\n+++ b/x\n@@ -1,2 +1,2 @@\n a\n-b\n+c\n@@ -10 +10 @@\n-z\n+y\n\\ No newline at end of file\n';
    const hunks = parseUnifiedDiff(text);
    expect(hunks).toHaveLength(2);
    expect(hunks[0].lines.map((line) => line.kind)).toEqual(['equal', 'delete', 'insert']);
    expect(hunks[1]).toMatchObject({ oldStart: 10, oldLines: 1, newStart: 10, newLines: 1 });
    expect(looksLikeDiff(text)).toBe(true);
    expect(looksLikeDiff('echo hi')).toBe(false);
  });

  it("parses DeskCode's approval previews", () => {
    const preview = '新建 demo.py（+2 −0 行）\n@@ 第 1 行 @@\n+ # 示例\n+ def greet(): pass';
    const parsed = parsePreviewDiff(preview);
    expect(parsed?.summary).toBe('新建 demo.py（+2 −0 行）');
    expect(parsed?.hunks[0].lines).toEqual([
      { kind: 'insert', text: '# 示例', newLine: 1 },
      { kind: 'insert', text: 'def greet(): pass', newLine: 2 },
    ]);
    const edit = parsePreviewDiff('修改 a.txt（+1 −1 行）\n@@ line 4 @@\n  keep\n- old\n+ new\n  tail');
    expect(edit?.hunks[0].lines.map((line) => [line.kind, line.oldLine, line.newLine])).toEqual([
      ['equal', 4, 4],
      ['delete', 5, undefined],
      ['insert', undefined, 5],
      ['equal', 6, 6],
    ]);
    expect(parsePreviewDiff('echo hi')).toBeNull();
  });
});

describe('side-by-side rows', () => {
  it('pairs removed lines with the lines that replace them', () => {
    const lines = diffLines(['a', 'b', 'c', 'd'], ['a', 'B', 'C', 'X', 'd']);
    const rows = toSplitRows(lines);
    expect(rows.map((row) => [row.left?.text ?? null, row.right?.text ?? null])).toEqual([
      ['a', 'a'],
      ['b', 'B'],
      ['c', 'C'],
      [null, 'X'],
      ['d', 'd'],
    ]);
    expect(rows[1].left?.oldLine).toBe(2);
    expect(rows[3].right?.newLine).toBe(4);
  });

  it('keeps unmatched removals on the left', () => {
    const rows = toSplitRows(diffLines(['a', 'b', 'c'], ['a']));
    expect(rows.map((row) => [row.left?.text ?? null, row.right?.text ?? null])).toEqual([
      ['a', 'a'],
      ['b', null],
      ['c', null],
    ]);
  });

  it('marks the changed middle of similar lines', () => {
    expect(changedSpan('return a + b;', 'return a - b;')).toEqual([9, 10, 10]);
    expect(changedSpan('const x = 1;', 'const x = 10;')).toEqual([11, 11, 12]);
    // Nothing in common: no highlight.
    expect(changedSpan('alpha', 'omega')).toBeNull();
  });
});
