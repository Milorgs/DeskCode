// IPC handlers. The renderer is treated as untrusted input: each call names
// a method from API_METHODS, and every argument is checked here before it
// reaches desk serve.
import { app, BrowserWindow, clipboard, dialog, ipcMain, Notification, shell, type IpcMainInvokeEvent } from 'electron';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import {
  API_METHODS,
  IPC_DAEMON,
  IPC_EVENTS,
  IPC_FOCUS,
  IPC_INVOKE,
  IPC_STREAM,
  IPC_TERMINAL,
  type ApiMethod,
  type ApiResult,
  type GuiSettings,
  type SettingsPatch,
  type StreamStatus,
} from '../shared/ipc';
import { DISCUSSION_ROUNDS, MEMBER_PERMISSIONS, MODES, type Mode, type PromptAttachment, type StreamEvent } from '../shared/protocol';
import type { Daemon } from './daemon';
import { TerminalManager } from './pty';
import { EventBatcher, SessionStream } from './sse';
import { plainPath, type SettingsStore } from './settings';
import { buildTime, checkForUpdate } from './update';

class BadArgument extends Error {}

function sessionId(value: unknown): string {
  if (typeof value === 'string' && /^[A-Za-z0-9._-]{1,64}$/.test(value)) return value;
  throw new BadArgument('session id');
}

function text(value: unknown, max: number): string {
  if (typeof value !== 'string' || value.length > max) throw new BadArgument('text');
  return value;
}

function optionalText(value: unknown, max: number): string | undefined {
  return value === undefined || value === null ? undefined : text(value, max);
}

function mode(value: unknown): Mode | undefined {
  if (value === undefined || value === null) return undefined;
  if (typeof value === 'string' && (MODES as readonly string[]).includes(value)) return value as Mode;
  throw new BadArgument('mode');
}

function integer(value: unknown, min: number, max: number): number {
  if (typeof value !== 'number' || !Number.isInteger(value) || value < min || value > max) throw new BadArgument('number');
  return value;
}

function terminalId(value: unknown): string {
  if (typeof value === 'string' && /^t\d{1,9}$/.test(value)) return value;
  throw new BadArgument('terminal id');
}

function record(value: unknown): Record<string, unknown> {
  if (!value || typeof value !== 'object' || Array.isArray(value)) throw new BadArgument('object');
  return value as Record<string, unknown>;
}

function protocolName(value: unknown): 'openai' | 'anthropic' {
  if (value === 'openai' || value === 'anthropic') return value;
  throw new BadArgument('protocol');
}

/** A model configuration name; serve applies the full rules. */
function profileName(value: unknown): string {
  const name = text(value, 160);
  if (!name || /[\u0000-\u001f\u007f/]/.test(name)) throw new BadArgument('profile');
  return name;
}

const EFFORTS = ['', 'none', 'minimal', 'low', 'medium', 'high', 'xhigh', 'max'];

/** The body of POST /api/config/providers, with only known fields. */
function providerInput(value: unknown): Record<string, unknown> {
  const input = record(value);
  const body: Record<string, unknown> = {
    profile: profileName(input.profile),
    protocol: protocolName(input.protocol),
    base_url: text(input.base_url, 4096),
    model: text(input.model, 512),
  };
  if (input.original !== undefined && input.original !== null) body.original = profileName(input.original);
  if (input.preset !== undefined && input.preset !== null) body.preset = text(input.preset, 64);
  if (input.api_key !== undefined && input.api_key !== null) body.api_key = text(input.api_key, 4096);
  if (input.reasoning_effort !== undefined && input.reasoning_effort !== null) {
    const effort = text(input.reasoning_effort, 16);
    if (!EFFORTS.includes(effort)) throw new BadArgument('reasoning effort');
    body.reasoning_effort = effort;
  }
  if (input.context_window !== undefined && input.context_window !== null) body.context_window = integer(input.context_window, 0, 2_000_000_000);
  if (input.reported_context_window !== undefined && input.reported_context_window !== null) {
    body.reported_context_window = integer(input.reported_context_window, 1, 2_000_000_000);
  }
  if (input.make_active === true) body.make_active = true;
  return body;
}

function memberId(value: unknown): string {
  if (typeof value === 'string' && /^[A-Za-z0-9_-]{1,40}$/.test(value)) return value;
  throw new BadArgument('member id');
}

/** The body of a member change, with only known fields; serve applies the rules. */
function memberInput(value: unknown): Record<string, unknown> {
  const input = record(value);
  const body: Record<string, unknown> = {};
  if (input.name !== undefined) body.name = text(input.name, 100);
  if (input.profile !== undefined) body.profile = profileName(input.profile);
  if (input.persona !== undefined) body.persona = text(input.persona, 4000);
  if (input.permission !== undefined) {
    if (!(MEMBER_PERMISSIONS as readonly unknown[]).includes(input.permission)) throw new BadArgument('permission');
    body.permission = input.permission;
  }
  for (const flag of ['join', 'review', 'autofix'] as const) {
    if (input[flag] === undefined) continue;
    if (typeof input[flag] !== 'boolean') throw new BadArgument(flag);
    body[flag] = input[flag];
  }
  return body;
}

/** The options of a prompt, with only known fields. */
function promptOptions(value: unknown): Record<string, unknown> {
  if (value === undefined || value === null) return {};
  const input = record(value);
  const body: Record<string, unknown> = {};
  const chosen = mode(input.mode);
  if (chosen) body.mode = chosen;
  if (input.review !== undefined) {
    const review = text(input.review, 64);
    if (!/^[A-Za-z0-9_-]+$/.test(review)) throw new BadArgument('review');
    body.review = review;
  }
  if (input.discuss !== undefined) {
    const discuss = record(input.discuss);
    if (!Array.isArray(discuss.members) || discuss.members.length > 8) throw new BadArgument('discussion members');
    body.discuss = { rounds: integer(discuss.rounds, 1, DISCUSSION_ROUNDS), members: discuss.members.map(memberId) };
  }
  return body;
}

function absolutePath(value: unknown): string {
  const dir = text(value, 4096);
  if (!path.isAbsolute(dir) || dir.includes('\0')) throw new BadArgument('path');
  return dir;
}

function attachments(value: unknown): PromptAttachment[] {
  if (value === undefined || value === null) return [];
  if (!Array.isArray(value) || value.length > 8) throw new BadArgument('attachments');
  return value.map((item): PromptAttachment => {
    if (!item || typeof item !== 'object') throw new BadArgument('attachment');
    const record = item as Record<string, unknown>;
    if (record.type === 'image') {
      // 5 MB of image data is under 7 MB of base64.
      const data = text(record.data, 7_200_000);
      if (!/^[A-Za-z0-9+/=]*$/.test(data)) throw new BadArgument('image data');
      const name = optionalText(record.name, 200);
      return name ? { type: 'image', data, name } : { type: 'image', data };
    }
    if (record.type === 'file') return { type: 'file', path: text(record.path, 4096) };
    throw new BadArgument('attachment type');
  });
}

/** The login name, for the greeting; userInfo throws when the user has no passwd entry. */
function userName(): string {
  try {
    return os.userInfo().username;
  } catch {
    return process.env.USER ?? '';
  }
}

const NOT_READY: ApiResult<never> = { ok: false, status: 0, error: 'unreachable' };

export interface BackendOptions {
  /** Origins the renderer is loaded from (desk://app, or the dev server). */
  origins: string[];
  e2e: boolean;
  window: () => BrowserWindow | null;
}

export class Backend {
  private readonly streams = new Map<string, SessionStream>();
  private readonly batcher: EventBatcher;
  private readonly waiters = new Map<string, () => void>();
  /** What copyText was given in end-to-end tests (the clipboard is left alone). */
  copied = '';
  /** Notifications asked for in end-to-end tests (none is shown). */
  notified: { session: string; title: string; body: string }[] = [];
  /** Notifications on screen, kept so a click still reaches them. */
  private readonly notices = new Set<Notification>();
  readonly terminals: TerminalManager;

  constructor(
    private readonly daemon: Daemon,
    private readonly settings: SettingsStore,
    private readonly options: BackendOptions,
  ) {
    this.batcher = new EventBatcher((events) => this.send(IPC_EVENTS, events));
    this.terminals = new TerminalManager((events) => this.send(IPC_TERMINAL, events), app.getVersion());
    daemon.on('status', (status) => {
      if (status.state !== 'ready') this.stopStreams();
      this.send(IPC_DAEMON, status);
    });
  }

  register(): void {
    ipcMain.handle(IPC_INVOKE, (event, method: unknown, ...args: unknown[]) => this.invoke(event, method, args));
  }

  shutdown(): void {
    this.stopStreams();
    this.terminals.killAll();
  }

  private send(channel: string, payload: unknown): void {
    const win = this.options.window();
    if (win && !win.isDestroyed() && !win.webContents.isDestroyed()) win.webContents.send(channel, payload);
  }

  private trusted(event: IpcMainInvokeEvent): boolean {
    const win = this.options.window();
    if (!win || event.sender !== win.webContents) return false;
    const url = event.senderFrame?.url ?? '';
    return this.options.origins.some((origin) => url.startsWith(origin));
  }

  private stopStreams(): void {
    for (const stream of this.streams.values()) stream.stop();
    this.streams.clear();
    for (const wake of this.waiters.values()) wake();
    this.waiters.clear();
  }

  private async invoke(event: IpcMainInvokeEvent, method: unknown, args: unknown[]): Promise<unknown> {
    if (!this.trusted(event)) throw new Error('untrusted sender');
    if (typeof method !== 'string' || !(API_METHODS as readonly string[]).includes(method)) throw new Error('unknown method');
    try {
      return await this.handle(method as ApiMethod, args);
    } catch (error) {
      if (error instanceof BadArgument) return { ok: false, status: 400, error: `invalid ${error.message}` };
      throw error;
    }
  }

  private call<T>(method: 'GET' | 'POST' | 'PATCH' | 'DELETE', route: string, body?: unknown, timeoutMs?: number): Promise<ApiResult<T>> {
    const client = this.daemon.client;
    if (!client) return Promise.resolve(NOT_READY);
    return client.request<T>(method, route, body, timeoutMs);
  }

  private session(id: unknown, suffix = ''): string {
    return `/api/sessions/${encodeURIComponent(sessionId(id))}${suffix}`;
  }

  private async handle(method: ApiMethod, args: unknown[]): Promise<unknown> {
    const [a, b, c, d] = args;
    switch (method) {
      case 'daemonStatus':
        return this.daemon.status;
      case 'restartDaemon':
        await this.daemon.restart();
        return this.daemon.status;
      case 'health':
        return this.call('GET', '/api/health');
      case 'workspaces':
        return this.call('GET', '/api/workspaces');
      case 'history': {
        const workspace = optionalText(a, 4096);
        return this.call('GET', `/api/history${workspace ? `?workspace=${encodeURIComponent(workspace)}` : ''}`);
      }
      case 'providers':
        return this.call('GET', '/api/config/providers');
      case 'presets':
        return this.call('GET', '/api/config/presets');
      case 'listModels': {
        const query = record(a);
        const body: Record<string, unknown> = { protocol: protocolName(query.protocol), base_url: text(query.base_url, 4096) };
        if (query.api_key) body.api_key = text(query.api_key, 4096);
        if (query.profile) body.profile = profileName(query.profile);
        if (query.preset) body.preset = text(query.preset, 64);
        // The provider answers through serve; slow providers get some time.
        return this.call('POST', '/api/config/models', body, 60_000);
      }
      case 'saveProvider':
        return this.call('POST', '/api/config/providers', providerInput(a));
      case 'deleteProvider':
        return this.call('DELETE', `/api/config/providers/${encodeURIComponent(profileName(a))}`);
      case 'setActiveProvider':
        return this.call('POST', '/api/config/active', { profile: profileName(a) });
      case 'mcpStatus':
      case 'commands': {
        const route = method === 'mcpStatus' ? '/api/mcp/status' : '/api/commands';
        return this.call('GET', a === undefined || a === null ? route : `${route}?session=${encodeURIComponent(sessionId(a))}`);
      }
      case 'listSessions':
        return this.call('GET', '/api/sessions');
      case 'createSession': {
        const options = (a && typeof a === 'object' ? a : {}) as Record<string, unknown>;
        const body: Record<string, unknown> = {};
        if (options.cwd !== undefined) body.cwd = absolutePath(options.cwd);
        const chosen = mode(options.mode);
        if (chosen) body.mode = chosen;
        if (typeof options.no_net === 'boolean') body.no_net = options.no_net;
        if (options.profile !== undefined) body.profile = text(options.profile, 200);
        if (options.title !== undefined) body.title = text(options.title, 500);
        if (options.resume !== undefined) {
          const resume = text(options.resume, 128);
          if (!/^[A-Za-z0-9._-]+$/.test(resume)) throw new BadArgument('conversation id');
          body.resume = resume;
        }
        return this.call('POST', '/api/sessions', body);
      }
      case 'getSession':
        return this.call('GET', this.session(a));
      case 'renameSession':
        return this.call('PATCH', this.session(a), { title: text(b, 500) });
      case 'closeSession':
        return this.call('DELETE', this.session(a, b === true ? '?forget=1' : ''));
      case 'setMode': {
        const body: Record<string, unknown> = {};
        const chosen = mode(b);
        if (chosen) body.mode = chosen;
        if (typeof c === 'boolean') body.no_net = c;
        return this.call('POST', this.session(a, '/mode'), body);
      }
      case 'sendPrompt': {
        const body: Record<string, unknown> = { prompt: text(b, 1_000_000), attachments: attachments(c), ...promptOptions(d) };
        return this.call('POST', this.session(a, '/prompt'), body, 60_000);
      }
      case 'search':
        return this.call('GET', `/api/search?q=${encodeURIComponent(text(a, 400))}`, undefined, 30_000);
      case 'approve': {
        const body: Record<string, unknown> = { request_id: text(b, 128), option: text(c, 64) };
        const feedback = optionalText(d, 4096);
        if (feedback) body.feedback = feedback;
        return this.call('POST', this.session(a, '/approve'), body);
      }
      case 'cancel':
        return this.call('POST', this.session(a, '/cancel'), { clear_queue: b === true });
      case 'rewind':
        return this.call('POST', this.session(a, '/rewind'), { turn_id: text(b, 128), files: c !== false }, 70_000);
      case 'compact':
        return this.call('POST', this.session(a, '/compact'), {}, 610_000);
      case 'setModel':
        return this.call('POST', this.session(a, '/model'), { profile: text(b, 200) }, 40_000);
      case 'files': {
        const query = text(b ?? '', 512);
        const limit = typeof c === 'number' && c > 0 && c <= 200 ? Math.floor(c) : 30;
        return this.call('GET', this.session(a, `/files?q=${encodeURIComponent(query)}&limit=${limit}`));
      }
      case 'changes':
      case 'git': {
        const file = optionalText(b, 4096);
        return this.call('GET', this.session(a, `/${method}${file ? `?path=${encodeURIComponent(file)}` : ''}`));
      }
      case 'addMember':
        return this.call('POST', this.session(a, '/members'), memberInput(b));
      case 'updateMember':
        return this.call('PATCH', this.session(a, `/members/${memberId(b)}`), memberInput(c));
      case 'removeMember':
        return this.call('DELETE', this.session(a, `/members/${memberId(b)}`));
      case 'skipMember':
        return this.call('POST', this.session(a, `/members/${memberId(b)}/skip`), {});
      case 'terminalCreate':
        return this.terminals.create(absolutePath(a), integer(b, 2, 1000), integer(c, 2, 1000));
      case 'terminalWrite':
        this.terminals.write(terminalId(a), text(b, 1_000_000));
        return undefined;
      case 'terminalResize':
        this.terminals.resize(terminalId(a), integer(b, 2, 1000), integer(c, 2, 1000));
        return undefined;
      case 'terminalAck':
        this.terminals.ack(terminalId(a), integer(b, 0, 1 << 30));
        return undefined;
      case 'terminalKill':
        this.terminals.kill(terminalId(a));
        return undefined;
      case 'subscribe':
        return this.subscribe(sessionId(a), typeof b === 'number' && Number.isInteger(b) && b >= 0 ? b : null);
      case 'unsubscribe': {
        const id = sessionId(a);
        this.streams.get(id)?.stop();
        this.streams.delete(id);
        return undefined;
      }
      case 'settings':
        return this.settings.get();
      case 'updateSettings':
        return this.updateSettings(a);
      case 'pickWorkspace':
        return this.pickWorkspace();
      case 'openExternal': {
        const url = text(a, 4096);
        if (/^https?:\/\//i.test(url)) await shell.openExternal(url);
        return undefined;
      }
      case 'copyText': {
        const value = text(a, 4_000_000);
        if (this.options.e2e) this.copied = value;
        else clipboard.writeText(value);
        return undefined;
      }
      case 'notify':
        this.notify(sessionId(a), text(b, 300), text(c, 1000));
        return undefined;
      case 'saveText':
        return this.saveText(text(a, 300), text(b, 50_000_000));
      case 'relaunch':
        app.relaunch();
        app.quit();
        return undefined;
      case 'quit':
        app.quit();
        return undefined;
      case 'checkForUpdate':
        return checkForUpdate(app.getVersion());
      case 'platform':
        return {
          os: process.platform,
          home: plainPath(os.homedir()),
          configDir: plainPath(path.join(process.env.XDG_CONFIG_HOME || (process.platform === 'win32' && process.env.LOCALAPPDATA) || path.join(os.homedir(), '.config'), 'desk-agent')),
          user: userName(),
          wayland: process.platform === 'linux' && !!process.env.WAYLAND_DISPLAY && this.settings.platform() !== 'x11',
          version: app.getVersion(),
          built: buildTime(),
          e2e: this.options.e2e,
        };
    }
  }

  private async updateSettings(value: unknown): Promise<unknown> {
    if (!value || typeof value !== 'object') throw new BadArgument('settings');
    const patch = value as SettingsPatch;
    const before = this.settings.get();
    const next = this.settings.update(patch);
    const reconnect =
      !!patch.connection &&
      (patch.connection.mode !== before.connection.mode || patch.connection.url !== before.connection.url || patch.connection.token !== undefined);
    if (reconnect) void this.daemon.restart();
    this.onSettings?.(next);
    return next;
  }

  private notify(session: string, title: string, body: string): void {
    if (this.options.e2e) {
      this.notified = [...this.notified.slice(-49), { session, title, body }];
      return;
    }
    if (!Notification.isSupported()) return;
    const notice = new Notification({ title, body });
    this.notices.add(notice);
    const forget = () => this.notices.delete(notice);
    notice.on('click', () => {
      forget();
      const win = this.options.window();
      if (!win || win.isDestroyed()) return;
      if (win.isMinimized()) win.restore();
      win.show();
      win.focus();
      this.send(IPC_FOCUS, session);
    });
    notice.on('close', forget);
    notice.show();
  }

  /** Writes text where the user chooses; end-to-end tests save to Downloads without asking. */
  private async saveText(name: string, content: string): Promise<ApiResult<{ path: string } | null>> {
    const cleaned = name.replace(/[\u0000-\u001f\u007f/\\:*?"<>|]/g, ' ').replace(/\s+/g, ' ').trim().slice(0, 120);
    const file = /\.md$/i.test(cleaned) ? cleaned : `${cleaned || 'conversation'}.md`;
    const defaultPath = path.join(app.getPath('downloads'), file);
    let target = defaultPath;
    if (!this.options.e2e) {
      const win = this.options.window();
      const options = { defaultPath, filters: [{ name: 'Markdown', extensions: ['md'] }] };
      const chosen = win ? await dialog.showSaveDialog(win, options) : await dialog.showSaveDialog(options);
      if (chosen.canceled || !chosen.filePath) return { ok: true, data: null };
      target = chosen.filePath;
    }
    try {
      await fs.promises.mkdir(path.dirname(target), { recursive: true });
      await fs.promises.writeFile(target, content, { encoding: 'utf8', mode: 0o644 });
      return { ok: true, data: { path: target } };
    } catch (error) {
      return { ok: false, status: 500, error: error instanceof Error ? error.message : String(error) };
    }
  }

  private async pickWorkspace(): Promise<string | null> {
    const win = this.options.window();
    const options = { properties: ['openDirectory', 'createDirectory'] as ('openDirectory' | 'createDirectory')[] };
    const result = win ? await dialog.showOpenDialog(win, options) : await dialog.showOpenDialog(options);
    const dir = result.canceled ? null : result.filePaths[0] ?? null;
    if (dir) this.settings.addWorkspace(dir);
    return dir && plainPath(dir);
  }

  private subscribe(id: string, afterEventId: number | null): Promise<void> {
    const client = this.daemon.client;
    this.streams.get(id)?.stop();
    this.streams.delete(id);
    if (!client) return Promise.resolve();
    return new Promise((resolve) => {
      const timer = setTimeout(done, 5_000);
      function done() {
        clearTimeout(timer);
        resolve();
      }
      this.waiters.get(id)?.();
      this.waiters.set(id, done);
      const stream = new SessionStream(
        client,
        id,
        (event: StreamEvent) => this.batcher.push(event),
        (state) => {
          if (state !== 'reconnecting') {
            this.waiters.get(id)?.();
            this.waiters.delete(id);
          }
          if (state === 'closed' && this.streams.get(id) === stream) this.streams.delete(id);
          const status: StreamStatus = { session: id, state };
          this.send(IPC_STREAM, status);
        },
        afterEventId,
      );
      this.streams.set(id, stream);
      stream.start();
    });
  }

  /** Settings that change how the window looks apply in the main process. */
  onSettings: ((settings: GuiSettings) => void) | null = null;
}
