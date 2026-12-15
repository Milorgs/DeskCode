// Finds, starts, watches and stops the desk serve this app talks to.
//
// A managed serve gets a fresh 256-bit token through DESK_SERVE_TOKEN: other
// local users can read a process's command line but not its environment.
// It listens on 127.0.0.1 with a random port that it writes to a private
// port file, and DESK_SERVE_WATCH_PARENT makes it exit if this app dies
// (Windows has no parent to ask for, so it gets this app's process id).
import { spawn, type ChildProcess } from 'node:child_process';
import crypto from 'node:crypto';
import { EventEmitter } from 'node:events';
import fs from 'node:fs';
import fsp from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import type { DaemonStatus, EngineSource } from '../shared/ipc';
import type { Health } from '../shared/protocol';
import { ServeClient } from './serve-client';
import type { SettingsStore } from './settings';

const LOG_LINES = 60;
const START_TIMEOUT_MS = 20_000;
const STOP_TIMEOUT_MS = 5_000;

function executable(file: string): boolean {
  try {
    if (!fs.statSync(file).isFile()) return false;
    fs.accessSync(file, fs.constants.X_OK);
    return true;
  } catch {
    return false;
  }
}

export interface Engine {
  path: string;
  source: EngineSource;
}

/**
 * The desk engine to run. DESK_BIN wins (tests, debugging); a development
 * build runs the repository's build/desk; an installed app runs the copy it
 * ships with (resources/bin/desk), so it neither needs the command-line
 * version nor changes when that one is upgraded. A separately installed desk
 * (~/.local/bin, then PATH) is only the last resort.
 */
export function findDesk(env: NodeJS.ProcessEnv, devRoot: string | null, bundledDir: string | null = null): Engine | null {
  const name = process.platform === 'win32' ? 'desk.exe' : 'desk';
  if (env.DESK_BIN) return executable(env.DESK_BIN) ? { path: path.resolve(env.DESK_BIN), source: 'env' } : null;
  const candidates: Engine[] = [];
  if (devRoot) candidates.push({ path: path.join(devRoot, 'build', name), source: 'dev' });
  if (bundledDir) candidates.push({ path: path.join(bundledDir, name), source: 'bundled' });
  candidates.push({ path: path.join(os.homedir(), '.local', 'bin', name), source: 'user' });
  for (const dir of (env.PATH ?? '').split(path.delimiter)) {
    if (dir && path.isAbsolute(dir)) candidates.push({ path: path.join(dir, name), source: 'path' });
  }
  return candidates.find((candidate) => executable(candidate.path)) ?? null;
}

async function waitForPort(file: string, failed: () => boolean, timeoutMs: number): Promise<number | null> {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline && !failed()) {
    try {
      const text = await fsp.readFile(file, 'utf8');
      const port = Number.parseInt(text.trim(), 10);
      if (port > 0 && port < 65536) return port;
    } catch {
      // Not written yet.
    }
    await new Promise((resolve) => setTimeout(resolve, 50));
  }
  return null;
}

function waitExit(child: ChildProcess, timeoutMs: number): Promise<boolean> {
  if (child.exitCode !== null || child.signalCode !== null) return Promise.resolve(true);
  return new Promise((resolve) => {
    const timer = setTimeout(() => resolve(false), timeoutMs);
    child.once('exit', () => {
      clearTimeout(timer);
      resolve(true);
    });
  });
}

export class Daemon extends EventEmitter {
  status: DaemonStatus = { state: 'idle', mode: 'managed' };
  client: ServeClient | null = null;
  private child: ChildProcess | null = null;
  private token = '';
  private log: string[] = [];
  private partial = '';
  /** Bumped by every start and stop; stale async steps check it and give up. */
  private generation = 0;

  constructor(
    private readonly settings: SettingsStore,
    private readonly devRoot: string | null,
    /** Where an installed app keeps its own desk (resources/bin). */
    private readonly bundledDir: string | null = null,
  ) {
    super();
  }

  private set(status: DaemonStatus): void {
    this.status = status;
    this.emit('status', status);
  }

  async start(): Promise<void> {
    const generation = ++this.generation;
    const connection = this.settings.connection();
    if (connection.mode === 'external') await this.connect(generation, connection.url, this.settings.externalToken());
    else await this.launch(generation);
  }

  async restart(): Promise<void> {
    await this.stop();
    await this.start();
  }

  async stop(): Promise<void> {
    this.generation++;
    const child = this.child;
    this.child = null;
    this.client = null;
    if (child && child.exitCode === null && child.signalCode === null) {
      child.kill('SIGTERM');
      if (!(await waitExit(child, STOP_TIMEOUT_MS))) {
        child.kill('SIGKILL');
        await waitExit(child, 1_000);
      }
    }
    this.set({ state: 'stopped', mode: this.status.mode });
  }

  /** Synchronous last resort when the app is exiting without waiting. */
  kill(): void {
    this.generation++;
    if (this.child && this.child.exitCode === null) this.child.kill('SIGTERM');
    this.child = null;
    this.client = null;
  }

  private capture(chunk: Buffer): void {
    let text = this.partial + chunk.toString('utf8');
    if (this.token) text = text.split(this.token).join('***');
    const lines = text.split('\n');
    this.partial = (lines.pop() ?? '').slice(-2000);
    for (const line of lines) {
      const clean = line.replace(/\r$/, '').slice(0, 500);
      if (clean) this.log.push(clean);
    }
    if (this.log.length > LOG_LINES) this.log.splice(0, this.log.length - LOG_LINES);
  }

  private async check(client: ServeClient): Promise<{ health?: Health; reason?: DaemonStatus['reason']; error?: string }> {
    let last: { status: number; error: string } = { status: 0, error: 'unreachable' };
    for (let attempt = 0; attempt < 20; attempt++) {
      const result = await client.request<Health>('GET', '/api/health', undefined, 3_000);
      if (result.ok) {
        if ((result.data.protocol ?? 1) < 2) return { reason: 'old_version', error: result.data.version };
        return { health: result.data };
      }
      last = result;
      if (result.status === 401) return { reason: 'unauthorized' };
      if (result.status !== 0) break;
      await new Promise((resolve) => setTimeout(resolve, 150));
    }
    return { reason: 'unreachable', error: last.error };
  }

  private async connect(generation: number, url: string, token: string | null): Promise<void> {
    if (!url) {
      this.set({ state: 'error', mode: 'external', reason: 'bad_url' });
      return;
    }
    this.set({ state: 'starting', mode: 'external', url });
    const client = new ServeClient(url, token);
    const result = await this.check(client);
    if (generation !== this.generation) return;
    if (!result.health) {
      this.set({ state: 'error', mode: 'external', url, reason: result.reason, error: result.error });
      return;
    }
    this.client = client;
    this.set({ state: 'ready', mode: 'external', url, version: result.health.version, protocol: result.health.protocol });
  }

  private async launch(generation: number): Promise<void> {
    const engine = findDesk(process.env, this.devRoot, this.bundledDir);
    if (!engine) {
      this.set({ state: 'error', mode: 'managed', reason: 'not_found' });
      return;
    }
    const bin = engine.path;
    const source = engine.source;
    this.set({ state: 'starting', mode: 'managed', bin, source });
    const dir = await fsp.mkdtemp(path.join(os.tmpdir(), 'deskcode-desktop-'));
    const portFile = path.join(dir, 'port');
    const token = crypto.randomBytes(32).toString('hex');
    this.token = token;
    this.log = [];
    this.partial = '';
    let failed = false;
    let child: ChildProcess;
    try {
      // Messages from serve (validation errors and the like) follow the app's language when one is chosen.
      const language = this.settings.get().language;
      const lang = language === 'zh' || language === 'en' ? ['--lang', language] : [];
      child = spawn(bin, [...lang, 'serve', '--port', '0', '--port-file', portFile, '--no-session'], {
        cwd: os.homedir(),
        env: { ...process.env, DESK_SERVE_TOKEN: token, DESK_SERVE_WATCH_PARENT: process.platform === 'win32' ? String(process.pid) : '1' },
        stdio: ['ignore', 'pipe', 'pipe'],
        windowsHide: true,
      });
    } catch (error) {
      await fsp.rm(dir, { recursive: true, force: true });
      this.set({ state: 'error', mode: 'managed', bin, source, reason: 'spawn_failed', error: String(error) });
      return;
    }
    this.child = child;
    child.stdout?.on('data', (chunk: Buffer) => this.capture(chunk));
    child.stderr?.on('data', (chunk: Buffer) => this.capture(chunk));
    child.once('error', (error) => {
      failed = true;
      if (this.child === child) this.child = null;
      if (generation === this.generation) this.set({ state: 'error', mode: 'managed', bin, source, reason: 'spawn_failed', error: error.message });
    });
    child.once('exit', (code, signal) => {
      failed = true;
      if (this.child !== child) return;
      this.child = null;
      this.client = null;
      if (generation === this.generation) {
        this.set({
          state: 'error',
          mode: 'managed',
          bin,
          source,
          reason: 'exited',
          error: signal ? `signal ${signal}` : `exit code ${code}`,
          log: [...this.log],
        });
      }
    });
    const port = await waitForPort(portFile, () => failed, START_TIMEOUT_MS);
    await fsp.rm(dir, { recursive: true, force: true });
    if (generation !== this.generation || failed) return;
    if (!port) {
      child.kill('SIGKILL');
      this.set({ state: 'error', mode: 'managed', bin, source, reason: 'timeout', log: [...this.log] });
      return;
    }
    const url = `http://127.0.0.1:${port}`;
    const client = new ServeClient(url, token);
    const result = await this.check(client);
    if (generation !== this.generation || failed) return;
    if (!result.health) {
      this.child = null;
      child.kill('SIGTERM');
      this.set({ state: 'error', mode: 'managed', bin, source, reason: result.reason, error: result.error, log: [...this.log] });
      return;
    }
    this.client = client;
    this.set({ state: 'ready', mode: 'managed', url, bin, source, version: result.health.version, protocol: result.health.protocol });
  }
}
