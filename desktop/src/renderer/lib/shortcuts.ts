// Keyboard shortcuts. One table feeds the global handler, the shortcut
// list (Ctrl+/) and the command palette, so what is shown is what works.
// On macOS Cmd stands in for Ctrl.
import { isMac } from './platform';

export type ShortcutId =
  | 'palette'
  | 'newSession'
  | 'settings'
  | 'shortcuts'
  | 'toggleDrawer'
  | 'members'
  | 'changes'
  | 'terminal'
  | 'inspector'
  | 'previousSession'
  | 'nextSession'
  | 'focusComposer'
  | 'discuss'
  | 'find'
  | 'toggleSidebar'
  | 'quit';

const SPECS: Record<ShortcutId, string> = {
  palette: 'Ctrl+K',
  newSession: 'Ctrl+N',
  settings: 'Ctrl+,',
  shortcuts: 'Ctrl+/',
  toggleDrawer: 'Ctrl+J',
  members: 'Ctrl+Shift+M',
  changes: 'Ctrl+Shift+G',
  terminal: 'Ctrl+`',
  inspector: 'Ctrl+Shift+I',
  previousSession: 'Alt+Up',
  nextSession: 'Alt+Down',
  focusComposer: 'Ctrl+L',
  discuss: 'Ctrl+Shift+D',
  find: 'Ctrl+F',
  toggleSidebar: 'Ctrl+B',
  quit: 'Ctrl+Q',
};

/** Cmd+` switches windows on macOS, so this one keeps Ctrl there. */
const ALWAYS_CTRL: ReadonlySet<string> = new Set([SPECS.terminal]);

/** A shortcut as this system writes it: "Ctrl+Shift+D", or "⇧⌘D" on macOS. */
export function shown(spec: string, mac = isMac): string {
  if (!mac) return spec;
  const parts = spec.split('+');
  const key = parts.pop() ?? '';
  const mods = new Set(parts);
  const command = mods.has('Ctrl') ? (ALWAYS_CTRL.has(spec) ? '⌃' : '⌘') : '';
  const names: Record<string, string> = { Up: '↑', Down: '↓', Esc: 'esc', Enter: '⏎', Tab: '⇥' };
  return `${mods.has('Alt') ? '⌥' : ''}${mods.has('Shift') ? '⇧' : ''}${command}${names[key] ?? key}`;
}

/** What the window shows next to a command. */
export const SHORTCUTS = Object.fromEntries(Object.entries(SPECS).map(([id, spec]) => [id, shown(spec)])) as Record<ShortcutId, string>;

/** Shortcuts that still work while a terminal has the keyboard; the rest go to the shell. */
const IN_TERMINAL: ReadonlySet<ShortcutId> = new Set(['settings', 'members', 'changes', 'terminal', 'inspector']);

/** Keys handled by the focused element rather than the window, listed in the help. */
export const LOCAL_KEYS: { keys: string; label: 'composer' | 'approval' | 'terminal'; what: string }[] = [
  { keys: 'Enter', label: 'composer', what: 'send' },
  { keys: 'Shift+Enter', label: 'composer', what: 'newline' },
  { keys: 'Shift+Tab', label: 'composer', what: 'mode' },
  { keys: 'Esc', label: 'composer', what: 'stop' },
  { keys: 'Y', label: 'approval', what: 'allow' },
  { keys: 'A', label: 'approval', what: 'always' },
  { keys: 'Esc', label: 'approval', what: 'reject' },
  { keys: 'Ctrl+Shift+C', label: 'terminal', what: 'copy' },
  { keys: 'Ctrl+Shift+V', label: 'terminal', what: 'paste' },
];

export interface KeyLike {
  key: string;
  code: string;
  ctrlKey: boolean;
  shiftKey: boolean;
  altKey: boolean;
  metaKey: boolean;
}

interface Combo {
  ctrl: boolean;
  shift: boolean;
  alt: boolean;
  key: string;
}

// Physical keys for punctuation, so a shortcut still works when Shift or
// the keyboard layout changes what event.key reports.
const CODES: Record<string, string> = {
  '`': 'Backquote',
  ',': 'Comma',
  '.': 'Period',
  '/': 'Slash',
  ';': 'Semicolon',
  '[': 'BracketLeft',
  ']': 'BracketRight',
  '\\': 'Backslash',
  '-': 'Minus',
  '=': 'Equal',
};

const NAMES: Record<string, string> = { up: 'arrowup', down: 'arrowdown', left: 'arrowleft', right: 'arrowright', esc: 'escape' };

export function parseCombo(spec: string): Combo {
  const parts = spec.split('+');
  // "Ctrl++" would split into an empty last part; none of ours do that.
  const key = parts.pop() ?? '';
  const mods = new Set(parts.map((part) => part.toLowerCase()));
  const lower = key.toLowerCase();
  return { ctrl: mods.has('ctrl'), shift: mods.has('shift'), alt: mods.has('alt'), key: NAMES[lower] ?? lower };
}

export function matches(event: KeyLike, spec: string, mac = isMac): boolean {
  const combo = parseCombo(spec);
  const command = mac && !ALWAYS_CTRL.has(spec);
  if ((command ? event.metaKey : event.ctrlKey) !== combo.ctrl || event.shiftKey !== combo.shift || event.altKey !== combo.alt) return false;
  if (command ? event.ctrlKey : event.metaKey) return false;
  const key = event.key.toLowerCase();
  if (key === combo.key) return true;
  if (/^[a-z]$/.test(combo.key)) return event.code === `Key${combo.key.toUpperCase()}`;
  if (/^[0-9]$/.test(combo.key)) return event.code === `Digit${combo.key}`;
  const code = CODES[combo.key];
  return code !== undefined && event.code === code;
}

/** The shortcut an event triggers, if any. */
export function shortcutFor(event: KeyLike, inTerminal = false): ShortcutId | null {
  for (const [id, spec] of Object.entries(SPECS) as [ShortcutId, string][]) {
    if (inTerminal && !IN_TERMINAL.has(id)) continue;
    if (matches(event, spec)) return id;
  }
  return null;
}

/** Whether a terminal should leave this key to the window instead of the shell. */
export function terminalPassesThrough(event: KeyLike): boolean {
  return shortcutFor(event, true) !== null;
}
