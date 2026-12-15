// The contract between the renderer and the main process. The renderer
// never sees the serve token or opens connections itself: every call goes
// through window.desk, which the preload script exposes.
import type {
  ChangeEntry,
  CommandsResponse,
  CreateSessionOptions,
  GitState,
  Health,
  HistoryEntry,
  McpServerStatus,
  MemberInput,
  MemberPermission,
  Mode,
  ModelInfo,
  PromptAttachment,
  PromptOptions,
  Provider,
  ProviderInput,
  ProviderPreset,
  ProvidersResponse,
  RewindResult,
  SearchHit,
  SessionMember,
  SessionSnapshot,
  SessionSummary,
  StreamEvent,
  WorkspaceInfo,
} from './protocol';

export type ApiResult<T> =
  | { ok: true; data: T }
  /** status 0: no answer (error 'unreachable' or 'timeout'). sessionId: the
   * session that already has a conversation open (409 on resume). */
  | { ok: false; status: number; error: string; sessionId?: string };

export type DaemonState = 'idle' | 'starting' | 'ready' | 'error' | 'stopped';

/** Where the desk engine came from: DESK_BIN, the repository build, the app's own copy, ~/.local/bin or PATH. */
export type EngineSource = 'env' | 'dev' | 'bundled' | 'user' | 'path';

export interface DaemonStatus {
  state: DaemonState;
  /** managed: this app started desk serve; external: connected to a given URL. */
  mode: 'managed' | 'external';
  url?: string;
  version?: string;
  protocol?: number;
  bin?: string;
  source?: EngineSource;
  /** Machine-readable failure reason, translated by the renderer. */
  reason?: 'not_found' | 'spawn_failed' | 'exited' | 'timeout' | 'old_version' | 'unreachable' | 'unauthorized' | 'bad_url';
  error?: string;
  /** Last lines desk serve wrote, with the token removed. */
  log?: string[];
}

export type Theme = 'system' | 'light' | 'dark';
export type Language = 'system' | 'zh' | 'en';

export interface GuiSettings {
  workspaces: string[];
  theme: Theme;
  language: Language;
  /** auto: native Wayland when available; x11: XWayland (input-method fallback). */
  platform: 'auto' | 'x11';
  connection: { mode: 'managed' | 'external'; url: string; hasToken: boolean; tokenStored: boolean };
  lastWorkspace: string;
  /** Desktop notifications while the window is in the background. */
  notifications: boolean;
  /** Closing the window only hides it; a tray icon brings it back and Quit ends the app. */
  closeToTray: boolean;
  /** Members kept for later conversations; those with auto come along to every new one. */
  savedMembers: SavedMember[];
  /** The first-run tour was shown. */
  tourSeen: boolean;
}

/** A member as the user keeps it, without the conversation it is in. */
export interface SavedMember {
  name: string;
  persona: string;
  profile: string;
  permission: MemberPermission;
  join: boolean;
  review: boolean;
  autofix: boolean;
  auto: boolean;
}

export const SAVED_MEMBER_LIMIT = 24;

/** What "check for updates" found. */
export interface UpdateCheck {
  current: string;
  latest: string;
  newer: boolean;
  url: string;
}

export interface SettingsPatch {
  workspaces?: string[];
  theme?: Theme;
  language?: Language;
  platform?: 'auto' | 'x11';
  connection?: { mode: 'managed' | 'external'; url: string; token?: string | null };
  lastWorkspace?: string;
  notifications?: boolean;
  closeToTray?: boolean;
  savedMembers?: SavedMember[];
  tourSeen?: boolean;
}

export interface StreamStatus {
  session: string;
  state: 'connected' | 'reconnecting' | 'closed';
}

/** A shell in the terminal drawer, run by the main process. */
export interface TerminalInfo {
  id: string;
  shell: string;
  cwd: string;
  pid: number;
}

/** Output of a terminal, or its end. */
export type TerminalEvent = { id: string; data: string } | { id: string; exit: number; signal: number };

export interface PlatformInfo {
  os: string;
  home: string;
  /** Where the engine keeps the model configurations, shared with the command line. */
  configDir: string;
  /** Login name of the user running the app, for the greeting and the account corner; '' if unknown. */
  user: string;
  wayland: boolean;
  version: string;
  /** When this copy was built (ms); tells two builds of one version apart. */
  built: number;
  e2e: boolean;
}

export interface DeskApi {
  daemonStatus(): Promise<DaemonStatus>;
  restartDaemon(): Promise<DaemonStatus>;
  onDaemonStatus(listener: (status: DaemonStatus) => void): () => void;

  health(): Promise<ApiResult<Health>>;
  workspaces(): Promise<ApiResult<{ workspaces: WorkspaceInfo[] }>>;
  history(workspace?: string): Promise<ApiResult<{ workspace: string; conversations: HistoryEntry[] }>>;
  providers(): Promise<ApiResult<ProvidersResponse>>;
  presets(): Promise<ApiResult<{ presets: ProviderPreset[] }>>;
  /** The provider's model list; without apiKey, the key saved in profile (same server only). */
  listModels(query: { protocol: string; base_url: string; api_key?: string; profile?: string; preset?: string }): Promise<ApiResult<{ models: ModelInfo[] }>>;
  saveProvider(input: ProviderInput): Promise<ApiResult<{ provider: Provider; active: string }>>;
  deleteProvider(name: string): Promise<ApiResult<{ active: string }>>;
  setActiveProvider(name: string): Promise<ApiResult<{ active: string }>>;
  mcpStatus(session?: string): Promise<ApiResult<{ servers: McpServerStatus[] }>>;
  commands(session?: string): Promise<ApiResult<CommandsResponse>>;

  listSessions(): Promise<ApiResult<{ sessions: SessionSummary[] }>>;
  createSession(options: CreateSessionOptions): Promise<ApiResult<{ session: SessionSnapshot }>>;
  getSession(id: string): Promise<ApiResult<SessionSnapshot>>;
  renameSession(id: string, title: string): Promise<ApiResult<unknown>>;
  closeSession(id: string, forget: boolean): Promise<ApiResult<{ closed: boolean; forgotten: boolean }>>;
  setMode(id: string, mode: Mode | null, noNet: boolean | null): Promise<ApiResult<unknown>>;
  sendPrompt(id: string, prompt: string, attachments: PromptAttachment[], options?: PromptOptions): Promise<ApiResult<{ turn_id: string }>>;
  /** Saved conversations with this in their text. */
  search(query: string): Promise<ApiResult<{ results: SearchHit[] }>>;
  approve(id: string, requestId: string, option: string, feedback?: string): Promise<ApiResult<unknown>>;
  cancel(id: string, clearQueue: boolean): Promise<ApiResult<unknown>>;
  rewind(id: string, turnId: string, files: boolean): Promise<ApiResult<RewindResult>>;
  compact(id: string): Promise<ApiResult<{ summary: string }>>;
  setModel(id: string, profile: string): Promise<ApiResult<{ context_reset?: boolean }>>;
  files(id: string, query: string, limit: number): Promise<ApiResult<{ files: string[] }>>;
  changes(id: string, path?: string): Promise<ApiResult<{ files: ChangeEntry[] }>>;
  git(id: string, path?: string): Promise<ApiResult<GitState>>;
  addMember(id: string, input: MemberInput): Promise<ApiResult<{ member: SessionMember }>>;
  updateMember(id: string, memberId: string, input: MemberInput): Promise<ApiResult<{ member: SessionMember }>>;
  removeMember(id: string, memberId: string): Promise<ApiResult<{ removed: boolean }>>;
  /** Stops the member if it is speaking, or takes it out of the round's queue. */
  skipMember(id: string, memberId: string): Promise<ApiResult<unknown>>;

  /** Errors: pty_unavailable (node-pty not built), too_many_terminals, no_directory. */
  terminalCreate(cwd: string, cols: number, rows: number): Promise<ApiResult<TerminalInfo>>;
  terminalWrite(id: string, data: string): Promise<void>;
  terminalResize(id: string, cols: number, rows: number): Promise<void>;
  /** How many characters of output the window has drawn. */
  terminalAck(id: string, chars: number): Promise<void>;
  terminalKill(id: string): Promise<void>;
  onTerminal(listener: (events: TerminalEvent[]) => void): () => void;

  /** Start (or restart) the event stream of a session. Without afterEventId a
   * snapshot comes first; with it, serve replays the events after that id.
   * Resolves once connected (or after a few seconds). */
  subscribe(id: string, afterEventId?: number): Promise<void>;
  unsubscribe(id: string): Promise<void>;
  onEvents(listener: (events: StreamEvent[]) => void): () => void;
  onStreamStatus(listener: (status: StreamStatus) => void): () => void;

  settings(): Promise<GuiSettings>;
  updateSettings(patch: SettingsPatch): Promise<GuiSettings>;
  pickWorkspace(): Promise<string | null>;
  /** The path of a file dropped on the window; '' when it has none. */
  pathOf(file: File): string;
  openExternal(url: string): Promise<void>;
  copyText(text: string): Promise<void>;
  /** A desktop notification; clicking it brings the window back to that session. */
  notify(sessionId: string, title: string, body: string): Promise<void>;
  /** Asks where to save, then writes the text there; data is null when cancelled. */
  saveText(name: string, content: string): Promise<ApiResult<{ path: string } | null>>;
  onFocusSession(listener: (sessionId: string) => void): () => void;
  /** The window was hidden (closed into the background) or shown again. */
  onWindowShown(listener: (shown: boolean) => void): () => void;
  relaunch(): Promise<void>;
  onMenu(listener: (command: MenuCommand) => void): () => void;
  /** A newer copy was installed over the running one; a restart switches to it. */
  onUpdateReady(listener: (ready: boolean) => void): () => void;
  /** Asks GitHub for the latest release; only when the user wants to know. */
  checkForUpdate(): Promise<ApiResult<UpdateCheck>>;
  /** Quits the app and the desk serve it started, also while it keeps running in the background. */
  quit(): Promise<void>;
  platform(): Promise<PlatformInfo>;
}

/** Calls the renderer may make through the single invoke channel. */
export const API_METHODS = [
  'daemonStatus',
  'restartDaemon',
  'health',
  'workspaces',
  'history',
  'providers',
  'presets',
  'listModels',
  'saveProvider',
  'deleteProvider',
  'setActiveProvider',
  'mcpStatus',
  'commands',
  'listSessions',
  'createSession',
  'getSession',
  'renameSession',
  'closeSession',
  'setMode',
  'sendPrompt',
  'search',
  'approve',
  'cancel',
  'rewind',
  'compact',
  'setModel',
  'files',
  'changes',
  'git',
  'addMember',
  'updateMember',
  'removeMember',
  'skipMember',
  'terminalCreate',
  'terminalWrite',
  'terminalResize',
  'terminalAck',
  'terminalKill',
  'subscribe',
  'unsubscribe',
  'settings',
  'updateSettings',
  'pickWorkspace',
  'openExternal',
  'copyText',
  'notify',
  'saveText',
  'relaunch',
  'checkForUpdate',
  'quit',
  'platform',
] as const;

export type ApiMethod = (typeof API_METHODS)[number];

export const IPC_INVOKE = 'desk:invoke';
export const IPC_EVENTS = 'desk:events';
export const IPC_DAEMON = 'desk:daemon';
export const IPC_STREAM = 'desk:stream';
export const IPC_TERMINAL = 'desk:terminal';
export const IPC_FOCUS = 'desk:focus';
export const IPC_WINDOW = 'desk:window';
export const IPC_UPDATE = 'desk:update';
export const IPC_MENU = 'desk:menu';

/** What the application menu (macOS) asks the page to do. */
export type MenuCommand = 'settings' | 'newSession' | 'quit';
