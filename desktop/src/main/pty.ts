// Built-in terminals for the drawer, one shell per workspace. node-pty is a
// native module compiled on this machine (npm run pty); when it cannot be
// loaded the drawer says how to build it instead of failing.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import type { IPty } from 'node-pty';
import type { ApiResult, TerminalEvent, TerminalInfo } from '../shared/ipc';

type PtyModule = typeof import('node-pty');

/** Output sent to the window and not drawn yet; past HIGH_WATER the shell waits. */
export const HIGH_WATER = 256 * 1024;
export const LOW_WATER = 32 * 1024;
export const MAX_TERMINALS = 8;
const FLUSH_MS = 8;

// Variables Electron or an AppImage set for themselves, and secrets that
// were never meant for child shells.
const DROPPED_ENV = /^(ELECTRON_.*|CHROME_.*|GOOGLE_API_KEY|APPIMAGE|APPDIR|ARGV0|OWD|DESK_SERVE_TOKEN|DESK_DESKTOP_.*|ORIGINAL_XDG_CURRENT_DESKTOP)$/;

/** The environment a terminal starts with: the app's, without what Electron added. */
export function terminalEnv(base: NodeJS.ProcessEnv, version: string): Record<string, string> {
  const env: Record<string, string> = {};
  for (const [key, value] of Object.entries(base)) {
    if (value !== undefined && !DROPPED_ENV.test(key)) env[key] = value;
  }
  // Electron rewrites XDG_CURRENT_DESKTOP for its tray icons and keeps the original.
  if (base.ORIGINAL_XDG_CURRENT_DESKTOP) env.XDG_CURRENT_DESKTOP = base.ORIGINAL_XDG_CURRENT_DESKTOP;
  env.TERM = 'xterm-256color';
  env.COLORTERM = 'truecolor';
  env.TERM_PROGRAM = 'DeskCode';
  env.TERM_PROGRAM_VERSION = version;
  return env;
}

function runnable(file: string): boolean {
  try {
    fs.accessSync(file, fs.constants.X_OK);
    return fs.statSync(file).isFile();
  } catch {
    return false;
  }
}

function loginShell(): string {
  try {
    return os.userInfo().shell ?? '';
  } catch {
    return '';
  }
}

/** $SHELL, the login shell, bash or sh: the first that exists; PowerShell, then cmd, on Windows. */
export function pickShell(env: NodeJS.ProcessEnv, usable: (file: string) => boolean = runnable, login = loginShell, platform: string = process.platform): string {
  if (platform === 'win32') {
    const system = env.SystemRoot ?? env.SYSTEMROOT ?? 'C:\\Windows';
    const found = [
      ...(env.ProgramFiles ? [path.win32.join(env.ProgramFiles, 'PowerShell', '7', 'pwsh.exe')] : []),
      path.win32.join(system, 'System32', 'WindowsPowerShell', 'v1.0', 'powershell.exe'),
    ].find((file) => usable(file));
    return found ?? env.ComSpec ?? path.win32.join(system, 'System32', 'cmd.exe');
  }
  const candidates = [env.SHELL ?? '', login(), '/bin/bash', '/bin/sh'];
  return candidates.find((file) => path.isAbsolute(file) && usable(file)) ?? '/bin/sh';
}

/** Pauses a shell whose output the window has not caught up with. */
export class Backpressure {
  private unacked = 0;
  paused = false;

  constructor(
    private readonly pause: () => void,
    private readonly resume: () => void,
  ) {}

  sent(chars: number): void {
    this.unacked += chars;
    if (!this.paused && this.unacked > HIGH_WATER) {
      this.paused = true;
      this.pause();
    }
  }

  ack(chars: number): void {
    this.unacked = Math.max(0, this.unacked - chars);
    if (this.paused && this.unacked < LOW_WATER) {
      this.paused = false;
      this.resume();
    }
  }
}

interface Entry {
  pty: IPty;
  info: TerminalInfo;
  pending: string;
  flow: Backpressure;
}

export class TerminalManager {
  private module: PtyModule | null | undefined;
  private readonly terminals = new Map<string, Entry>();
  private seq = 0;
  private timer: ReturnType<typeof setTimeout> | null = null;
  /** Why node-pty could not be loaded. */
  loadError = '';

  constructor(
    private readonly emit: (events: TerminalEvent[]) => void,
    private readonly version: string,
    private readonly load: () => PtyModule = () => require('node-pty') as PtyModule,
  ) {}

  private pty(): PtyModule | null {
    if (this.module === undefined) {
      try {
        this.module = this.load();
      } catch (error) {
        this.module = null;
        this.loadError = error instanceof Error ? error.message : String(error);
      }
    }
    return this.module;
  }

  get count(): number {
    return this.terminals.size;
  }

  create(cwd: string, cols: number, rows: number, env: NodeJS.ProcessEnv = process.env): ApiResult<TerminalInfo> {
    const pty = this.pty();
    if (!pty) return { ok: false, status: 503, error: 'pty_unavailable' };
    if (this.terminals.size >= MAX_TERMINALS) return { ok: false, status: 429, error: 'too_many_terminals' };
    try {
      if (!fs.statSync(cwd).isDirectory()) return { ok: false, status: 404, error: 'no_directory' };
    } catch {
      return { ok: false, status: 404, error: 'no_directory' };
    }
    const shell = pickShell(env);
    let child: IPty;
    try {
      // Login shells on macOS read the files that set PATH up.
      child = pty.spawn(shell, process.platform === 'darwin' ? ['-l'] : [], { name: 'xterm-256color', cols, rows, cwd, env: terminalEnv(env, this.version) });
    } catch (error) {
      return { ok: false, status: 500, error: error instanceof Error ? error.message : String(error) };
    }
    const id = `t${++this.seq}`;
    const entry: Entry = {
      pty: child,
      info: { id, shell, cwd, pid: child.pid },
      pending: '',
      flow: new Backpressure(
        () => child.pause(),
        () => child.resume(),
      ),
    };
    this.terminals.set(id, entry);
    child.onData((data) => {
      entry.pending += data;
      this.timer ??= setTimeout(() => {
        this.timer = null;
        this.flush();
      }, FLUSH_MS);
    });
    child.onExit(({ exitCode, signal }) => {
      this.flush();
      this.terminals.delete(id);
      this.emit([{ id, exit: exitCode, signal: signal ?? 0 }]);
    });
    return { ok: true, data: entry.info };
  }

  private flush(): void {
    const events: TerminalEvent[] = [];
    for (const entry of this.terminals.values()) {
      if (!entry.pending) continue;
      events.push({ id: entry.info.id, data: entry.pending });
      entry.flow.sent(entry.pending.length);
      entry.pending = '';
    }
    if (events.length > 0) this.emit(events);
  }

  write(id: string, data: string): void {
    this.terminals.get(id)?.pty.write(data);
  }

  resize(id: string, cols: number, rows: number): void {
    try {
      this.terminals.get(id)?.pty.resize(cols, rows);
    } catch {
      // The shell exited in the meantime.
    }
  }

  ack(id: string, chars: number): void {
    this.terminals.get(id)?.flow.ack(chars);
  }

  kill(id: string): void {
    try {
      this.terminals.get(id)?.pty.kill();
    } catch {
      // Already gone.
    }
  }

  killAll(): void {
    for (const id of [...this.terminals.keys()]) this.kill(id);
  }
}
