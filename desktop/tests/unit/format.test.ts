import { describe, expect, it } from 'vitest';
import { translate } from '../../src/renderer/i18n';
import { en } from '../../src/renderer/i18n/en';
import { zh } from '../../src/renderer/i18n/zh';
import { basename, clip, formatDuration, formatTokens, relativePath, tildePath } from '../../src/renderer/lib/format';
import { languageOf, languageOfPath } from '../../src/renderer/lib/highlight';
import { inferTool, toolLabel } from '../../src/renderer/lib/tools';
import type { ToolCallView } from '../../src/renderer/state/events';

describe('format', () => {
  it('formats paths', () => {
    expect(basename('/home/u/project/')).toBe('project');
    expect(relativePath('/home/u/p/src/a.ts', '/home/u/p')).toBe('src/a.ts');
    expect(relativePath('/home/u/p', '/home/u/p')).toBe('.');
    expect(relativePath('/etc/hosts', '/home/u/p')).toBe('/etc/hosts');
    expect(tildePath('/home/u/p', '/home/u')).toBe('~/p');
    expect(tildePath('/home/uu/p', '/home/u')).toBe('/home/uu/p');
  });

  it('formats durations and token counts', () => {
    expect(formatDuration(400)).toBe('0.4s');
    expect(formatDuration(12_300)).toBe('12s');
    expect(formatDuration(65_000)).toBe('1m05s');
    expect(formatDuration(3_720_000)).toBe('1h02m');
    expect(formatTokens(999)).toBe('999');
    expect(formatTokens(1234)).toBe('1.2k');
    expect(formatTokens(45_600)).toBe('46k');
    expect(formatTokens(2_500_000)).toBe('2.5M');
    expect(clip('a  b\nc', 10)).toBe('a b c');
    expect(clip('abcdefghijk', 5)).toBe('abcd…');
  });
});

describe('i18n', () => {
  it('has every Chinese key in English', () => {
    expect(Object.keys(en).sort()).toEqual(Object.keys(zh).sort());
  });

  it('fills placeholders', () => {
    expect(translate('zh', 'thread.files', { count: 3 })).toBe('3 个文件');
    expect(translate('en', 'thread.files', { count: 3 })).toBe('3 files');
    expect(translate('en', 'daemon.ready', {})).toBe('Connected to desk serve {version}');
    expect(translate('en', 'thread.files', { count: 1 })).toBe('1 file');
    expect(translate('en', 'rewind.turns', { count: 1 })).toBe('Removes 1 turn');
    expect(translate('en', 'rewind.turns', { count: 2 })).toBe('Removes 2 turns');
    expect(translate('zh', 'rewind.turns', { count: 1 })).toBe('移除 1 轮');
  });

  it('uses the same placeholders in both languages', () => {
    const names = (text: string) => [...new Set([...text.matchAll(/\{(\w+)[:}]/g)].map((match) => match[1]))].sort();
    for (const key of Object.keys(zh) as (keyof typeof zh)[]) expect([key, ...names(en[key])]).toEqual([key, ...names(zh[key])]);
  });
});

describe('tool labels', () => {
  const t = (key: Parameters<typeof translate>[1], vars?: Record<string, string | number>) => translate('zh', key, vars);
  const call = (extra: Partial<ToolCallView>): ToolCallView => ({
    id: 'c',
    tool: '',
    title: '',
    kind: 'other',
    status: 'completed',
    input: null,
    locations: [],
    content: [],
    meta: {},
    ...extra,
  });

  it('uses the tool name and input, relative to the workspace', () => {
    expect(toolLabel(call({ tool: 'read_file', input: { path: '/w/src/a.ts' } }), '/w', t)).toEqual({ text: '读取 src/a.ts', mono: false });
    expect(toolLabel(call({ tool: 'run_shell', input: { command: 'make test' } }), '/w', t)).toEqual({ text: 'make test', mono: true });
    expect(toolLabel(call({ tool: 'search_text', input: { query: 'foo', path: '.' } }), '/w', t).text).toBe('搜索「foo」');
  });

  it('recovers names and paths from English titles in snapshots', () => {
    expect(inferTool('Read /w/x.cpp')).toBe('read_file');
    expect(inferTool('make')).toBe('');
    expect(toolLabel(call({ title: 'Edit /w/x.cpp' }), '/w', t).text).toBe('编辑 x.cpp');
    expect(toolLabel(call({ tool: 'search_text', title: 'Search "q" in /w' }), '/w', t).text).toBe('搜索「q」');
  });
});

describe('languages', () => {
  it('maps fences and file names to grammars', () => {
    expect(languageOf('ts')).toBe('typescript');
    expect(languageOf('C++')).toBe('cpp');
    expect(languageOf('brainfuck')).toBeNull();
    expect(languageOfPath('src/main.cpp')).toBe('cpp');
    expect(languageOfPath('Makefile')).toBe('makefile');
    expect(languageOfPath('CMakeLists.txt')).toBe('cmake');
    expect(languageOfPath('README')).toBeNull();
  });
});
