// Terminal screens live here, outside React: a shell keeps running and its
// screen keeps what it showed while the drawer is closed or shows another
// tab. One terminal per workspace; the main process runs the shells.
import { FitAddon } from '@xterm/addon-fit';
import { Terminal, type ITheme } from '@xterm/xterm';
import '@xterm/xterm/css/xterm.css';
import type { TerminalEvent } from '../../shared/ipc';
import { t } from '../state/store';
import { setTerminalStatus, useUi } from '../state/ui';
import { terminalPassesThrough } from './shortcuts';

const FONT = "'JetBrains Mono', 'SF Mono', Menlo, 'Cascadia Mono', Consolas, Hack, 'Noto Sans Mono', 'DejaVu Sans Mono', 'Noto Sans Mono CJK SC', monospace";

const DARK: ITheme = {
  background: '#151517',
  foreground: '#ececf1',
  cursor: '#8d8df7',
  cursorAccent: '#151517',
  selectionBackground: '#3b3b70',
  black: '#1d1f23',
  red: '#f07070',
  green: '#4cc07e',
  yellow: '#e3a33b',
  blue: '#6f9ef8',
  magenta: '#b98cf2',
  cyan: '#4fc1c9',
  white: '#d4d4dc',
  brightBlack: '#6f6f7a',
  brightRed: '#ff8a8a',
  brightGreen: '#6fdd8b',
  brightYellow: '#f2c55c',
  brightBlue: '#8db4ff',
  brightMagenta: '#d0a8ff',
  brightCyan: '#7fd8de',
  brightWhite: '#ffffff',
};

const LIGHT: ITheme = {
  background: '#ffffff',
  foreground: '#1d1d21',
  cursor: '#5b5bd6',
  cursorAccent: '#ffffff',
  selectionBackground: '#d7d7fb',
  black: '#1d1d21',
  red: '#c4292f',
  green: '#1a7f37',
  yellow: '#9a6700',
  blue: '#2c5ecf',
  magenta: '#8a4fd3',
  cyan: '#0f7c86',
  white: '#6e6e78',
  brightBlack: '#8c8c96',
  brightRed: '#d73a3a',
  brightGreen: '#2a9a4a',
  brightYellow: '#b8730a',
  brightBlue: '#4a7ae8',
  brightMagenta: '#a06ae0',
  brightCyan: '#1a95a0',
  brightWhite: '#9b9ba5',
};

const darkQuery = window.matchMedia('(prefers-color-scheme: dark)');

interface Screen {
  workspace: string;
  term: Terminal;
  fit: FitAddon;
  element: HTMLDivElement;
  /** The shell's id in the main process; null before start and after exit. */
  id: string | null;
  /** A start is on its way; another would leave a second shell writing here. */
  starting: boolean;
  opened: boolean;
}

const screens = new Map<string, Screen>();
const byId = new Map<string, Screen>();
let listening = false;

// Acknowledge drawn output in batches; the main process pauses a shell that
// gets too far ahead of the screen.
const acks = new Map<string, number>();
let ackTimer: ReturnType<typeof setTimeout> | null = null;

function ack(id: string, chars: number): void {
  acks.set(id, (acks.get(id) ?? 0) + chars);
  ackTimer ??= setTimeout(() => {
    ackTimer = null;
    for (const [terminal, count] of acks) void window.desk.terminalAck(terminal, count);
    acks.clear();
  }, 30);
}

function listen(): void {
  if (listening) return;
  listening = true;
  window.desk.onTerminal((events: TerminalEvent[]) => {
    for (const event of events) {
      const screen = byId.get(event.id);
      if (!screen) continue;
      if ('data' in event) {
        const chars = event.data.length;
        screen.term.write(event.data, () => ack(event.id, chars));
        continue;
      }
      byId.delete(event.id);
      screen.id = null;
      screen.term.write(`\r\n\x1b[2m${t('terminal.exited', { code: event.exit })}\x1b[0m\r\n`);
      const status = useUi.getState().terminals[screen.workspace];
      setTerminalStatus(screen.workspace, { state: 'exited', shell: status?.shell ?? '', exitCode: event.exit });
    }
  });
  darkQuery.addEventListener('change', () => {
    for (const screen of screens.values()) screen.term.options.theme = darkQuery.matches ? DARK : LIGHT;
  });
}

function copySelection(term: Terminal): void {
  const text = term.getSelection();
  if (text) void window.desk.copyText(text);
}

function create(workspace: string): Screen {
  const element = document.createElement('div');
  element.className = 'terminal-screen';
  const term = new Terminal({
    fontFamily: FONT,
    fontSize: 13,
    lineHeight: 1.15,
    cursorBlink: true,
    scrollback: 5000,
    theme: darkQuery.matches ? DARK : LIGHT,
    allowProposedApi: false,
  });
  const fit = new FitAddon();
  term.loadAddon(fit);
  const screen: Screen = { workspace, term, fit, element, id: null, starting: false, opened: false };
  term.onData((data) => {
    if (screen.id) void window.desk.terminalWrite(screen.id, data);
  });
  term.attachCustomKeyEventHandler((event) => {
    if (event.type !== 'keydown') return true;
    // Copy: Ctrl+Shift+C, or Ctrl+C while text is selected (otherwise ^C goes to the shell).
    if (event.ctrlKey && event.code === 'KeyC' && (event.shiftKey || term.hasSelection())) {
      copySelection(term);
      if (!event.shiftKey) term.clearSelection();
      event.preventDefault();
      return false;
    }
    // Paste: leave Ctrl+Shift+V to the browser, which fires a paste event xterm handles.
    if (event.ctrlKey && event.shiftKey && event.code === 'KeyV') return false;
    // Window shortcuts that work in a terminal (Ctrl+`, Ctrl+Shift+G, ...).
    return !terminalPassesThrough(event);
  });
  screens.set(workspace, screen);
  return screen;
}

function fitScreen(screen: Screen): void {
  if (!screen.opened || !screen.element.isConnected || screen.element.clientWidth === 0) return;
  const before = { cols: screen.term.cols, rows: screen.term.rows };
  try {
    screen.fit.fit();
  } catch {
    return;
  }
  if (screen.id && (screen.term.cols !== before.cols || screen.term.rows !== before.rows)) {
    void window.desk.terminalResize(screen.id, screen.term.cols, screen.term.rows);
  }
}

/** Puts the workspace's terminal into host, starting its shell the first time. */
export function attach(workspace: string, host: HTMLElement): () => void {
  listen();
  const screen = screens.get(workspace) ?? create(workspace);
  host.appendChild(screen.element);
  if (!screen.opened) {
    screen.term.open(screen.element);
    screen.opened = true;
  }
  fitScreen(screen);
  if (!screen.id && !useUi.getState().terminals[workspace]) void start(workspace);
  let frame = 0;
  const observer = new ResizeObserver(() => {
    cancelAnimationFrame(frame);
    frame = requestAnimationFrame(() => fitScreen(screen));
  });
  observer.observe(host);
  return () => {
    observer.disconnect();
    cancelAnimationFrame(frame);
    screen.element.remove();
  };
}

export async function start(workspace: string): Promise<void> {
  const screen = screens.get(workspace);
  if (!screen || screen.id || screen.starting) return;
  screen.starting = true;
  setTerminalStatus(workspace, { state: 'starting', shell: '' });
  fitScreen(screen);
  const result = await window.desk.terminalCreate(workspace, Math.max(2, screen.term.cols), Math.max(2, screen.term.rows));
  screen.starting = false;
  if (!result.ok) {
    setTerminalStatus(workspace, { state: 'error', shell: '', error: result.error });
    return;
  }
  screen.id = result.data.id;
  byId.set(result.data.id, screen);
  setTerminalStatus(workspace, { state: 'running', shell: result.data.shell });
  // The size may have changed while the shell was starting.
  void window.desk.terminalResize(result.data.id, screen.term.cols, screen.term.rows);
}

/** Ends the shell (if any) and starts a fresh one on a cleared screen. */
export function restart(workspace: string): void {
  const screen = screens.get(workspace);
  if (!screen || screen.starting) return;
  if (screen.id) {
    byId.delete(screen.id);
    void window.desk.terminalKill(screen.id);
    screen.id = null;
  }
  screen.term.reset();
  void start(workspace);
}

export function kill(workspace: string): void {
  const id = screens.get(workspace)?.id;
  if (id) void window.desk.terminalKill(id);
}

export function clear(workspace: string): void {
  screens.get(workspace)?.term.clear();
}

export function focus(workspace: string): void {
  screens.get(workspace)?.term.focus();
}
