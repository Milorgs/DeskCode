import { describe, expect, it } from 'vitest';
import { fuzzyFilter, fuzzyScore } from '../../src/renderer/lib/fuzzy';

describe('fuzzy matching', () => {
  it('matches subsequences and rejects the rest', () => {
    expect(fuzzyScore('opn trm', 'Open terminal')).not.toBeNull();
    expect(fuzzyScore('xyz', 'Open terminal')).toBeNull();
    expect(fuzzyScore('', 'anything')).toBe(0);
  });

  it('ranks substrings, word starts and runs higher', () => {
    const substring = fuzzyScore('term', 'Open terminal')!;
    const scattered = fuzzyScore('term', 'the rate meter')!;
    expect(substring).toBeGreaterThan(scattered);
    expect(fuzzyScore('model', 'Switch model: b')!).toBeGreaterThan(fuzzyScore('model', 'remodelled')!);
  });

  it('handles Chinese text', () => {
    expect(fuzzyScore('终端', '打开终端')).not.toBeNull();
    expect(fuzzyScore('打终', '打开终端')).not.toBeNull();
    expect(fuzzyScore('终打', '打开终端')).toBeNull();
  });

  it('filters, best first, keeping the order of ties', () => {
    const items = ['Show changes', 'Open terminal', 'Switch to plan mode', 'Terminal theme'];
    expect(fuzzyFilter(items, 'terminal', (item) => item)).toEqual(['Terminal theme', 'Open terminal']);
    expect(fuzzyFilter(items, '', (item) => item, 2)).toEqual(['Show changes', 'Open terminal']);
    expect(fuzzyFilter(items, 'zzz', (item) => item)).toEqual([]);
  });
});
