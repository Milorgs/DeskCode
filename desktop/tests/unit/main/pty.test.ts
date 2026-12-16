import fs from 'node:fs';
import { createRequire } from 'node:module';
import os from 'node:os';
import path from 'node:path';
import { describe, expect, it, vi } from 'vitest';
import type { TerminalEvent } from '../../../src/shared/ipc';
import { Backpressure, HIGH_WATER, LOW_WATER, MAX_TERMINALS, pickShell, TerminalManager, terminalEnv } from '../../../src/main/pty';

type PtyModule = typeof import('node-pty');

const windows = process.platform === 'win32';

describe('terminal environment', () => {
  it('drops what Electron added and keeps the rest', () => {
    const env = terminalEnv(
      {
        PATH: '/usr/bin',
        HOME: '/home/u',
        ELECTRON_RUN_AS_NODE: '1',
        ELECTRON_NO_ATTACH_CONSOLE: '1',
        CHROME_DESKTOP: 'x.desktop',
        DESK_SERVE_TOKEN: 'secret',
        DESK_DESKTOP_E2E: '1',
        APPIMAGE: '/a.AppImage',
        XDG_CURRENT_DESKTOP: 'Unity',
        ORIGINAL_XDG_CURRENT_DESKTOP: 'KDE',
        DESK_BIN: '/usr/bin/desk',
      },
      '2.0.0',
    );
    expect(env).toMatchObject({ PATH: '/usr/bin', HOME: '/home/u', DESK_BIN: '/usr/bin/desk', XDG_CURRENT_DESKTOP: 'KDE' });
    expect(env.TERM).toBe('xterm-256color');
    expect(env.COLORTERM).toBe('truecolor');
    expect(env.TERM_PROGRAM_VERSION).toBe('2.0.0');
    for (const name of ['ELECTRON_RUN_AS_NODE', 'ELECTRON_NO_ATTACH_CONSOLE', 'CHROME_DESKTOP', 'DESK_SERVE_TOKEN', 'DESK_DESKTOP_E2E', 'APPIMAGE', 'ORIGINAL_XDG_CURRENT_DESKTOP']) {
      expect(env).not.toHaveProperty(name);
    }
  });

  it('picks $SHELL, then the login shell, then bash or sh', () => {
    const have = (files: string[]) => (file: string) => files.includes(file);
    expect(pickShell({ SHELL: '/usr/bin/fish' }, have(['/usr/bin/fish', '/bin/bash']), () => '/bin/zsh', 'linux')).toBe('/usr/bin/fish');
    expect(pickShell({ SHELL: '/gone' }, have(['/bin/zsh', '/bin/bash']), () => '/bin/zsh', 'linux')).toBe('/bin/zsh');
    expect(pickShell({ SHELL: 'fish' }, have(['fish', '/bin/bash']), () => '', 'linux')).toBe('/bin/bash');
    expect(pickShell({}, have([]), () => '', 'linux')).toBe('/bin/sh');
  });
});

describe('backpressure', () => {
  it('pauses past the high mark and resumes below the low one', () => {
    const pause = vi.fn();
    const resume = vi.fn();
    const flow = new Backpressure(pause, resume);
    flow.sent(HIGH_WATER);
    expect(pause).not.toHaveBeenCalled();
    flow.sent(1);
    expect(pause).toHaveBeenCalledTimes(1);
    flow.sent(1000);
    expect(pause).toHaveBeenCalledTimes(1);
    flow.ack(HIGH_WATER + 1001 - LOW_WATER);
    expect(resume).not.toHaveBeenCalled();
    flow.ack(1);
    expect(resume).toHaveBeenCalledTimes(1);
    flow.ack(1_000_000);
    expect(resume).toHaveBeenCalledTimes(1);
  });
});

/** A node-pty stand-in that records what the manager does. */
function fakePty() {
  const spawned: { file: string; options: Record<string, unknown>; data: (chunk: string) => void; exit: (code: number) => void; written: string[]; killed: boolean }[] = [];
  const module = {
    spawn(file: string, _args: string[], options: Record<string, unknown>) {
      let onData: (chunk: string) => void = () => undefined;
      let onExit: (event: { exitCode: number; signal?: number }) => void = () => undefined;
      const record = {
        file,
        options,
        written: [] as string[],
        killed: false,
        data: (chunk: string) => onData(chunk),
        exit: (code: number) => onExit({ exitCode: code }),
      };
      spawned.push(record);
      return {
        pid: 4242,
        onData: (listener: (chunk: string) => void) => {
          onData = listener;
        },
        onExit: (listener: typeof onExit) => {
          onExit = listener;
        },
        write: (data: string) => record.written.push(data),
        resize: () => undefined,
        kill: () => {
          record.killed = true;
        },
        pause: () => undefined,
        resume: () => undefined,
      };
    },
  };
  return { module: module as unknown as PtyModule, spawned };
}

describe('terminal manager', () => {
  const dir = os.tmpdir();

  it('reports a missing node-pty instead of throwing', () => {
    const manager = new TerminalManager(() => undefined, '2.0.0', () => {
      throw new Error('Cannot find module');
    });
    expect(manager.create(dir, 80, 24)).toEqual({ ok: false, status: 503, error: 'pty_unavailable' });
    expect(manager.loadError).toContain('Cannot find module');
  });

  it('batches output, forwards input and reports the exit', async () => {
    const events: TerminalEvent[] = [];
    const { module, spawned } = fakePty();
    const manager = new TerminalManager((batch) => events.push(...batch), '2.0.0', () => module);
    const result = manager.create(dir, 100, 30, { SHELL: '/bin/sh', PATH: '/usr/bin', ELECTRON_RUN_AS_NODE: '1' });
    expect(result.ok).toBe(true);
    if (!result.ok) return;
    expect(result.data).toMatchObject({ id: 't1', ...(windows ? {} : { shell: '/bin/sh' }), cwd: dir, pid: 4242 });
    expect(spawned[0].options).toMatchObject({ cols: 100, rows: 30, cwd: dir });
    expect((spawned[0].options.env as Record<string, string>).ELECTRON_RUN_AS_NODE).toBeUndefined();
    spawned[0].data('a');
    spawned[0].data('b');
    await new Promise((resolve) => setTimeout(resolve, 30));
    expect(events).toEqual([{ id: 't1', data: 'ab' }]);
    manager.write('t1', 'ls\r');
    expect(spawned[0].written).toEqual(['ls\r']);
    spawned[0].data('tail');
    spawned[0].exit(3);
    expect(events.slice(1)).toEqual([
      { id: 't1', data: 'tail' },
      { id: 't1', exit: 3, signal: 0 },
    ]);
    expect(manager.count).toBe(0);
    manager.write('t1', 'ignored');
    expect(spawned[0].written).toEqual(['ls\r']);
  });

  it('refuses missing folders and too many terminals', () => {
    const { module, spawned } = fakePty();
    const manager = new TerminalManager(() => undefined, '2.0.0', () => module);
    expect(manager.create(path.join(dir, 'no-such-folder-deskcode'), 80, 24)).toMatchObject({ ok: false, status: 404 });
    for (let i = 0; i < MAX_TERMINALS; i++) expect(manager.create(dir, 80, 24).ok).toBe(true);
    expect(manager.create(dir, 80, 24)).toMatchObject({ ok: false, status: 429 });
    manager.killAll();
    expect(spawned.every((entry) => entry.killed)).toBe(true);
  });
});

// The real module, when it has been built (npm run pty).
const require = createRequire(import.meta.url);
let real: PtyModule | null = null;
try {
  real = require('node-pty') as PtyModule;
} catch {
  real = null;
}

describe.skipIf(!real)('node-pty', () => {
  it('runs a shell in the folder, without the app’s own variables', async () => {
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'deskcode-pty-'));
    let output = '';
    const exits: number[] = [];
    const manager = new TerminalManager(
      (events) => {
        for (const event of events) {
          if ('data' in event) {
            output += event.data;
            manager.ack(event.id, event.data.length);
          } else exits.push(event.exit);
        }
      },
      '2.0.0',
      () => real!,
    );
    const created = manager.create(dir, 80, 24, windows ? { ...process.env, ELECTRON_RUN_AS_NODE: '1' } : { PATH: process.env.PATH, SHELL: '/bin/sh', HOME: dir, ELECTRON_RUN_AS_NODE: '1' });
    expect(created.ok).toBe(true);
    if (!created.ok) return;
    // Windows may spell the folder differently (RUNNER~1), so it answers with the last part only.
    const line = windows
      ? 'Write-Output "v=$(6*7) $(Split-Path -Leaf $PWD) [$(if ($env:ELECTRON_RUN_AS_NODE) { \'set\' } else { \'none\' })]"; exit 5\r'
      : 'echo "v=$((6*7)) $(basename "$PWD") [${ELECTRON_RUN_AS_NODE:-none}]"; exit 5\r';
    manager.write(created.data.id, line);
    await vi.waitFor(() => expect(exits).toEqual([5]), { timeout: windows ? 40_000 : 5000 });
    expect(output.replace(/\x1b\[[0-9;?]*[A-Za-z]|[\r\n]/g, '')).toContain(`v=42 ${path.basename(dir)} [none]`);
    fs.rmSync(dir, { recursive: true, force: true, maxRetries: 5 });
  }, 60_000);
});
