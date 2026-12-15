import { describe, expect, it } from 'vitest';
import { insertWords, mentionOf } from '../../src/renderer/lib/attach';
import { loadDrafts, saveDrafts } from '../../src/renderer/lib/drafts';
import { basename, dirname, relativePath, tildePath } from '../../src/renderer/lib/format';
import { matches, shown } from '../../src/renderer/lib/shortcuts';

describe('Windows paths', () => {
  it('are read with their own separator', () => {
    expect(basename('C:\\Users\\ada\\demo\\')).toBe('demo');
    expect(dirname('C:\\Users\\ada\\demo')).toBe('C:\\Users\\ada');
    expect(relativePath('C:\\work\\src\\app.py', 'C:\\work')).toBe('src\\app.py');
    expect(relativePath('C:\\workshop\\a', 'C:\\work')).toBe('C:\\workshop\\a');
    expect(tildePath('C:\\Users\\ada\\demo', 'C:\\Users\\ada')).toBe('~\\demo');
    // A backslash is an ordinary letter in a POSIX name.
    expect(basename('/srv/odd\\name')).toBe('odd\\name');
    expect(relativePath('/w/a/b', '/w/a')).toBe('b');
    expect(relativePath('/w/ab', '/w/a')).toBe('/w/ab');
  });
});

describe('files dropped on the window', () => {
  it('become mentions inside the workspace only', () => {
    expect(mentionOf('/w/src/app.py', '/w')).toBe('@src/app.py');
    expect(mentionOf('/w/my notes.md', '/w')).toBe('@"my notes.md"');
    expect(mentionOf('/etc/passwd', '/w')).toBeNull();
    expect(mentionOf('/w', '/w')).toBeNull();
    expect(mentionOf('', '/w')).toBeNull();
    expect(mentionOf('c:\\Work\\Src\\App.py', 'C:\\work')).toBe('@Src/App.py');
  });

  it('go where the caret is, apart from other words', () => {
    expect(insertWords('', 0, '@a')).toEqual({ text: '@a ', caret: 3 });
    expect(insertWords('look at', 7, '@a')).toEqual({ text: 'look at @a ', caret: 11 });
    expect(insertWords('look  now', 5, '@a')).toEqual({ text: 'look @a now', caret: 7 });
  });
});

describe('unsent text', () => {
  it('outlives a restart, without what is empty or far too long', () => {
    let stored = '';
    const storage = { getItem: () => stored, setItem: (_key: string, value: string) => void (stored = value) };
    saveDrafts({ 'draft:/w': '写到一半', 'conv:abc': '接着问', 'draft:/x': '  ', 'draft:/y': 'x'.repeat(200_001) }, storage);
    expect(loadDrafts(storage)).toEqual({ 'draft:/w': '写到一半', 'conv:abc': '接着问' });
    stored = '{"s1":"a session id means nothing later","draft:/w":7}';
    expect(loadDrafts(storage)).toEqual({});
    stored = 'not json';
    expect(loadDrafts(storage)).toEqual({});
  });
});

describe('shortcuts on macOS', () => {
  const key = (init: Partial<KeyboardEvent>) => ({ key: '', code: '', ctrlKey: false, shiftKey: false, altKey: false, metaKey: false, ...init });
  it('take Cmd where others take Ctrl', () => {
    expect(matches(key({ key: 'k', metaKey: true }), 'Ctrl+K', true)).toBe(true);
    expect(matches(key({ key: 'k', ctrlKey: true }), 'Ctrl+K', true)).toBe(false);
    expect(matches(key({ key: 'k', metaKey: true }), 'Ctrl+K', false)).toBe(false);
    // Cmd+` belongs to the system.
    expect(matches(key({ key: '`', code: 'Backquote', ctrlKey: true }), 'Ctrl+`', true)).toBe(true);
  });
  it('are written the way macOS writes them', () => {
    expect(shown('Ctrl+Shift+D', true)).toBe('⇧⌘D');
    expect(shown('Alt+Up', true)).toBe('⌥↑');
    expect(shown('Ctrl+`', true)).toBe('⌃`');
    expect(shown('Ctrl+Shift+D', false)).toBe('Ctrl+Shift+D');
  });
});
