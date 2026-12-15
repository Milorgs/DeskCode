import { describe, expect, it } from 'vitest';
import { matches, parseCombo, shortcutFor, terminalPassesThrough, type KeyLike } from '../../src/renderer/lib/shortcuts';

function key(key: string, code: string, mods: Partial<Pick<KeyLike, 'ctrlKey' | 'shiftKey' | 'altKey' | 'metaKey'>> = {}): KeyLike {
  return { key, code, ctrlKey: false, shiftKey: false, altKey: false, metaKey: false, ...mods };
}

describe('shortcuts', () => {
  it('parses combos', () => {
    expect(parseCombo('Ctrl+Shift+G')).toEqual({ ctrl: true, shift: true, alt: false, key: 'g' });
    expect(parseCombo('Alt+Up')).toEqual({ ctrl: false, shift: false, alt: true, key: 'arrowup' });
    expect(parseCombo('Ctrl+`').key).toBe('`');
  });

  it('matches by key or physical key, with exact modifiers', () => {
    expect(matches(key('k', 'KeyK', { ctrlKey: true }), 'Ctrl+K')).toBe(true);
    // Shift changes event.key; the physical key still counts.
    expect(matches(key('G', 'KeyG', { ctrlKey: true, shiftKey: true }), 'Ctrl+Shift+G')).toBe(true);
    // Another layout: the key reports a different letter at the same place.
    expect(matches(key('л', 'KeyK', { ctrlKey: true }), 'Ctrl+K')).toBe(true);
    expect(matches(key('`', 'Backquote', { ctrlKey: true }), 'Ctrl+`')).toBe(true);
    expect(matches(key('Dead', 'Backquote', { ctrlKey: true }), 'Ctrl+`')).toBe(true);
    expect(matches(key(',', 'Comma', { ctrlKey: true }), 'Ctrl+,')).toBe(true);
    expect(matches(key('ArrowDown', 'ArrowDown', { altKey: true }), 'Alt+Down')).toBe(true);
    expect(matches(key('k', 'KeyK', { ctrlKey: true, shiftKey: true }), 'Ctrl+K')).toBe(false);
    expect(matches(key('k', 'KeyK', { ctrlKey: true, metaKey: true }), 'Ctrl+K')).toBe(false);
    expect(matches(key('k', 'KeyK'), 'Ctrl+K')).toBe(false);
  });

  it('finds the shortcut of an event', () => {
    expect(shortcutFor(key('k', 'KeyK', { ctrlKey: true }))).toBe('palette');
    expect(shortcutFor(key('/', 'Slash', { ctrlKey: true }))).toBe('shortcuts');
    expect(shortcutFor(key('I', 'KeyI', { ctrlKey: true, shiftKey: true }))).toBe('inspector');
    expect(shortcutFor(key('x', 'KeyX', { ctrlKey: true }))).toBeNull();
  });

  it('leaves most keys to a focused terminal', () => {
    // Ctrl+K, Ctrl+L and Ctrl+N mean something to a shell.
    expect(shortcutFor(key('k', 'KeyK', { ctrlKey: true }), true)).toBeNull();
    expect(shortcutFor(key('l', 'KeyL', { ctrlKey: true }), true)).toBeNull();
    expect(terminalPassesThrough(key('n', 'KeyN', { ctrlKey: true }))).toBe(false);
    expect(terminalPassesThrough(key('`', 'Backquote', { ctrlKey: true }))).toBe(true);
    expect(terminalPassesThrough(key('G', 'KeyG', { ctrlKey: true, shiftKey: true }))).toBe(true);
  });
});
