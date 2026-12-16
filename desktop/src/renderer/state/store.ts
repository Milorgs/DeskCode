// Application state. Server data comes in through window.desk (events in
// batches, plus REST calls); views read it with useStore selectors.
import { create } from 'zustand';
import type { ApiResult, DaemonStatus, GuiSettings, PlatformInfo, SavedMember, SettingsPatch } from '../../shared/ipc';
import type {
  CommandsResponse,
  HistoryEntry,
  MemberInput,
  Mode,
  PromptAttachment,
  PromptOptions,
  Provider,
  ProviderInput,
  ProviderPreset,
  ProvidersResponse,
  SessionMember,
  SessionSnapshot,
  SessionSummary,
  StreamEvent,
  WorkspaceInfo,
} from '../../shared/protocol';
import { MAIN_SEAT } from '../../shared/protocol';
import { resolveLang, translate, type Lang, type MessageKey } from '../i18n';
import { attentive, watchAttention } from '../lib/attention';
import { loadDrafts, saveDrafts } from '../lib/drafts';
import { conversationMarkdown } from '../lib/export';
import { noticeFor, type Notice } from '../lib/notify';
import { quoteText, withQuote } from '../lib/quote';
import { draftMembers, SEAT_LIMIT, type Candidate, type Seat } from '../lib/seats';
import { applyEvents, emptySummary, emptyView, fromSnapshot, type SessionView, type TimelineItem } from './events';
import { askConfirm, useUi } from './ui';

export interface Draft {
  workspace: string;
  mode: Mode;
  noNet: boolean;
  profile: string;
  /** Who joins once the conversation starts. */
  members: SavedMember[];
}

export interface Toast {
  id: number;
  kind: 'info' | 'error';
  text: string;
}

export interface State {
  daemon: DaemonStatus;
  settings: GuiSettings | null;
  platform: PlatformInfo | null;
  lang: Lang;
  sessions: Record<string, SessionView>;
  order: string[];
  active: string | null;
  draft: Draft | null;
  workspaces: WorkspaceInfo[];
  history: Record<string, HistoryEntry[]>;
  providers: ProvidersResponse | null;
  /** Ready-made provider entries for the model form; loaded when first needed. */
  presets: ProviderPreset[] | null;
  commands: CommandsResponse | null;
  streams: Record<string, 'connected' | 'reconnecting' | 'closed'>;
  composer: Record<string, string>;
  /** Mode each session had before entering plan mode, restored on approval. */
  modeBeforePlan: Record<string, Mode>;
  toasts: Toast[];
  settingsOpen: boolean;
  settingsTab: 'models' | 'general';
  busy: Record<string, string>;
  /** The draft that last became a session, so the composer keeps its state. */
  lastPromotion: { from: string; to: string } | null;
  /** A newer copy of the app is installed; a restart switches to it. */
  updateReady: boolean;
}

/** Unsent text by what outlives a restart (lib/drafts.ts). */
const kept = typeof localStorage === 'undefined' ? {} : loadDrafts();

export const useStore = create<State>(() => ({
  daemon: { state: 'idle', mode: 'managed' },
  settings: null,
  platform: null,
  lang: resolveLang('system', navigator.language),
  sessions: {},
  order: [],
  active: null,
  draft: null,
  workspaces: [],
  history: {},
  providers: null,
  presets: null,
  commands: null,
  streams: {},
  composer: Object.fromEntries(Object.entries(kept).filter(([key]) => key.startsWith('draft:'))),
  modeBeforePlan: {},
  toasts: [],
  settingsOpen: false,
  settingsTab: 'general',
  busy: {},
  lastPromotion: null,
  updateReady: false,
}));

const set = useStore.setState;
const get = useStore.getState;

export function t(key: MessageKey, vars?: Record<string, string | number>): string {
  return translate(get().lang, key, vars);
}

let toastSeq = 0;
export function toast(kind: Toast['kind'], text: string): void {
  const id = ++toastSeq;
  set((state) => ({ toasts: [...state.toasts.slice(-3), { id, kind, text }] }));
  setTimeout(() => set((state) => ({ toasts: state.toasts.filter((item) => item.id !== id) })), kind === 'error' ? 8000 : 4000);
}

export function dismissToast(id: number): void {
  set((state) => ({ toasts: state.toasts.filter((item) => item.id !== id) }));
}

/** User-facing text for a failed call. */
export function errorText(result: { status: number; error: string }): string {
  if (result.status === 0) return result.error === 'timeout' ? t('error.timeout') : t('error.unreachable');
  return result.error;
}

function report<T>(result: ApiResult<T>): result is { ok: true; data: T } {
  if (!result.ok) toast('error', errorText(result));
  return result.ok;
}

/** Key of the composer text for the active session or the draft. */
export function composerKey(state: Pick<State, 'active' | 'draft'>): string {
  return state.active ?? `draft:${state.draft?.workspace ?? ''}`;
}

export function activeView(state: State): SessionView | null {
  return state.active ? state.sessions[state.active] ?? null : null;
}

/** The model configuration DeskCode answers with in the conversation on screen. */
export function mainProfile(state: State): string {
  return activeView(state)?.summary.profile || state.draft?.profile || state.providers?.active || '';
}

/** Workspace of the active session or draft. */
export function activeWorkspace(state: State): string {
  const view = activeView(state);
  return view?.summary.workspace || state.draft?.workspace || '';
}

// ---- unsent text ----

let keeping: ReturnType<typeof setTimeout> | undefined;

function keepDrafts(): void {
  clearTimeout(keeping);
  keeping = undefined;
  const state = get();
  for (const [key, text] of Object.entries(state.composer)) {
    const conversation = state.sessions[key]?.summary.conversation_id;
    const lasting = key.startsWith('draft:') ? key : conversation ? `conv:${conversation}` : '';
    if (!lasting) continue;
    // Deleted first, so the latest text is also the last one listed.
    delete kept[lasting];
    if (text.trim()) kept[lasting] = text;
  }
  saveDrafts(kept);
}

useStore.subscribe((state, previous) => {
  if (state.composer !== previous.composer) keeping ??= setTimeout(keepDrafts, 400);
});

/** Text typed for a conversation the last time it was open. */
function restoreDraft(id: string, conversation: string): void {
  const text = kept[`conv:${conversation}`];
  if (text && get().composer[id] === undefined) setComposer(id, text);
}

// ---- startup and refresh ----

let started = false;

export async function init(): Promise<void> {
  if (started) return;
  started = true;
  const desk = window.desk;
  // A status pushed while the first query is on its way is newer than the
  // query's answer.
  let pushed = false;
  desk.onDaemonStatus((daemon) => {
    pushed = true;
    set({ daemon });
    if (daemon.state === 'ready') void refresh();
    else set({ streams: {} });
  });
  watchAttention();
  // Back to the window: the terminal may have started, continued or closed
  // conversations meanwhile.
  window.addEventListener('focus', () => void refreshHistory());
  document.addEventListener('visibilitychange', () => {
    if (document.visibilityState === 'visible') void refreshHistory();
  });
  desk.onWindowShown((shown) => {
    if (shown) void refreshHistory();
  });
  desk.onUpdateReady(() => set({ updateReady: true }));
  desk.onMenu((command) => {
    if (command === 'quit') quitApp();
    else if (command === 'settings') openSettings();
    else {
      const workspace = activeWorkspace(get()) || get().settings?.lastWorkspace || '';
      if (workspace) startDraft(workspace);
      focusComposer();
    }
  });
  window.addEventListener('pagehide', keepDrafts);
  desk.onEvents(ingest);
  // A notification clicked: back to its session.
  desk.onFocusSession((id) => {
    if (get().sessions[id]) selectSession(id);
  });
  desk.onStreamStatus((status) => set((state) => ({ streams: { ...state.streams, [status.session]: status.state } })));
  const [settings, daemon, platform] = await Promise.all([desk.settings(), desk.daemonStatus(), desk.platform()]);
  applySettings(settings);
  set({ platform });
  if (pushed) return;
  set({ daemon });
  if (daemon.state === 'ready') await refresh();
}

function applySettings(settings: GuiSettings): void {
  set({ settings, lang: resolveLang(settings.language, navigator.language) });
}

export async function updateSettings(patch: SettingsPatch): Promise<GuiSettings | null> {
  try {
    const settings = await window.desk.updateSettings(patch);
    applySettings(settings);
    return settings;
  } catch {
    toast('error', t('daemon.error.bad_url'));
    return null;
  }
}

let refreshing: Promise<void> | null = null;

export function refresh(): Promise<void> {
  refreshing ??= doRefresh().finally(() => {
    refreshing = null;
  });
  return refreshing;
}

async function doRefresh(): Promise<void> {
  const desk = window.desk;
  const [list, workspaces, providers] = await Promise.all([desk.listSessions(), desk.workspaces(), desk.providers()]);
  if (list.ok) {
    const live = new Set(list.data.sessions.map((summary) => summary.id));
    set((state) => {
      const sessions: Record<string, SessionView> = {};
      for (const summary of list.data.sessions) {
        sessions[summary.id] = state.sessions[summary.id] ?? emptyView({ ...emptySummary(summary.id), ...summary });
      }
      const order = [...state.order.filter((id) => live.has(id)), ...list.data.sessions.map((s) => s.id).filter((id) => !state.order.includes(id))];
      const active = state.active && live.has(state.active) ? state.active : null;
      return { sessions, order, active };
    });
    for (const summary of list.data.sessions) restoreDraft(summary.id, summary.conversation_id);
    // Fresh streams start with a snapshot of each session; sessions already
    // streaming keep their stream (and what it showed, such as diffs).
    const streams = get().streams;
    await Promise.all(
      list.data.sessions.filter((summary) => !streams[summary.id] || streams[summary.id] === 'closed').map((summary) => desk.subscribe(summary.id)),
    );
  }
  if (workspaces.ok) set({ workspaces: workspaces.data.workspaces });
  if (providers.ok) set({ providers: providers.data });
  const state = get();
  if (!state.active && !state.draft) {
    const workspace = state.settings?.lastWorkspace || state.settings?.workspaces[0] || '';
    if (workspace) startDraft(workspace);
  }
  await Promise.all(knownWorkspaces(get()).map((workspace) => loadHistory(workspace)));
  void loadCommands();
}

/** How many workspaces with saved conversations (from the terminal too) the sidebar adds. */
const RECENT_WORKSPACES = 8;

/**
 * Workspaces the sidebar lists: saved ones, those of open sessions and the
 * draft, then the most recent others that have saved conversations.
 */
export function knownWorkspaces(state: State): string[] {
  const list: string[] = [];
  const add = (dir: string) => {
    if (dir && !list.includes(dir)) list.push(dir);
  };
  for (const dir of state.settings?.workspaces ?? []) add(dir);
  for (const id of state.order) add(state.sessions[id]?.summary.workspace ?? '');
  if (state.draft) add(state.draft.workspace);
  state.workspaces
    .filter((entry) => entry.exists && entry.conversations > 0 && !list.includes(entry.workspace))
    .sort((a, b) => b.updated - a.updated)
    .slice(0, RECENT_WORKSPACES)
    .forEach((entry) => add(entry.workspace));
  return list;
}

const HISTORY_REFRESH_MS = 2000;
let historyRefreshed = 0;

/** Saved conversations again (workspace list and each workspace's history), at most every two seconds. */
export async function refreshHistory(): Promise<void> {
  if (get().daemon.state !== 'ready') return;
  const now = Date.now();
  if (now - historyRefreshed < HISTORY_REFRESH_MS) return;
  historyRefreshed = now;
  const workspaces = await window.desk.workspaces();
  if (workspaces.ok) set({ workspaces: workspaces.data.workspaces });
  await Promise.all(knownWorkspaces(get()).map((workspace) => loadHistory(workspace)));
}

export async function loadHistory(workspace: string): Promise<void> {
  const result = await window.desk.history(workspace);
  if (result.ok) set((state) => ({ history: { ...state.history, [workspace]: result.data.conversations } }));
}

export async function loadCommands(): Promise<void> {
  const result = await window.desk.commands(get().active ?? undefined);
  if (result.ok) set({ commands: result.data });
}

// ---- events ----

const historyTimers = new Map<string, ReturnType<typeof setTimeout>>();

function scheduleHistory(workspace: string): void {
  if (!workspace) return;
  clearTimeout(historyTimers.get(workspace));
  historyTimers.set(
    workspace,
    setTimeout(() => {
      historyTimers.delete(workspace);
      void loadHistory(workspace);
    }, 400),
  );
}

/**
 * Notifications for new events while nobody is looking at the window, said
 * with the sessions as the batch left them (a first turn's title may come in
 * the same batch). `seen` is each session's last event before the batch:
 * events replayed after a reconnect were notified already.
 */
function notifyAbout(events: StreamEvent[], seen: Map<string, number>): void {
  const state = get();
  if (state.settings?.notifications === false || attentive()) return;
  for (const event of events) {
    if (event.event !== 'turn_done' && event.event !== 'permission_request') continue;
    if (event.id !== null && event.id <= (seen.get(event.session) ?? 0)) continue;
    const notice: Notice | null = noticeFor(event, state.sessions[event.session], t);
    if (notice) void window.desk.notify(event.session, notice.title, notice.body);
  }
}

export function ingest(events: StreamEvent[]): void {
  const seen = new Map(Object.entries(get().sessions).map(([id, view]) => [id, view.lastEventId]));
  const bySession = new Map<string, StreamEvent[]>();
  for (const event of events) {
    const list = bySession.get(event.session);
    if (list) list.push(event);
    else bySession.set(event.session, [event]);
  }
  const now = Date.now();
  set((state) => {
    const sessions = { ...state.sessions };
    let order = state.order;
    for (const [id, list] of bySession) {
      const before = sessions[id];
      if (!before && !list.some((event) => event.event === 'snapshot')) continue;
      const view = applyEvents(before ?? emptyView(emptySummary(id)), list, now);
      sessions[id] = view;
      if (!order.includes(id)) order = [...order, id];
      const saved = !before?.summary.saved && view.summary.saved;
      if (saved || list.some((event) => event.event === 'turn_done' || event.event === 'session_closed')) scheduleHistory(view.summary.workspace);
    }
    return { sessions, order };
  });
  notifyAbout(events, seen);
}

// ---- sessions ----

export function startDraft(workspace: string): void {
  const state = get();
  set({
    active: null,
    draft: {
      workspace,
      mode: state.draft?.workspace === workspace ? state.draft.mode : 'ask',
      noNet: false,
      profile: state.providers?.active ?? '',
      members: (state.settings?.savedMembers ?? []).filter((member) => member.auto),
    },
  });
  if (workspace && state.settings?.lastWorkspace !== workspace) void updateSettings({ lastWorkspace: workspace });
}

/** The new conversation in another workspace: what was typed and chosen for it comes along. */
export function moveDraft(workspace: string): void {
  const { draft } = get();
  if (!draft || draft.workspace === workspace) return;
  const from = `draft:${draft.workspace}`;
  const to = `draft:${workspace}`;
  set((state) => {
    const composer = { ...state.composer };
    const typed = composer[from] ?? '';
    if (typed.trim()) {
      composer[to] = typed;
      composer[from] = '';
    }
    return { draft: { ...draft, workspace }, composer, lastPromotion: { from, to } };
  });
  void updateSettings({ lastWorkspace: workspace });
}

/** When each session was last looked at, to know which to close first. */
const viewedAt = new Map<string, number>();

export function selectSession(id: string): void {
  viewedAt.set(id, Date.now());
  set({ active: id, draft: null });
  void loadCommands();
}

/** Open conversations kept at once; serve refuses more than 32. */
const OPEN_LIMIT = 12;

/**
 * Closes the conversations nobody has looked at for longest, when many are
 * open: the app may run for weeks in the background. They stay in the
 * history, with their unsent text, and open again from there. Running ones,
 * and ones waiting for an answer, are never closed.
 */
async function makeRoom(): Promise<void> {
  const state = get();
  const closable = state.order
    .filter((id) => {
      const view = state.sessions[id];
      return !!view && id !== state.active && view.running.length === 0 && !view.summary.running && view.queue.length === 0 && !view.approval;
    })
    .sort((a, b) => (viewedAt.get(a) ?? 0) - (viewedAt.get(b) ?? 0));
  const extra = state.order.length - OPEN_LIMIT + 1;
  if (extra <= 0) return;
  keepDrafts();
  for (const id of closable.slice(0, extra)) {
    const workspace = state.sessions[id].summary.workspace;
    const result = await window.desk.closeSession(id, false);
    if (!result.ok) continue;
    await window.desk.unsubscribe(id);
    dropSession(id);
    scheduleHistory(workspace);
  }
}

function dropSession(id: string): void {
  viewedAt.delete(id);
  set((state) => {
    const sessions = { ...state.sessions };
    delete sessions[id];
    const composer = { ...state.composer };
    delete composer[id];
    return { sessions, composer, order: state.order.filter((item) => item !== id), active: state.active === id ? null : state.active };
  });
}

export async function addWorkspace(): Promise<void> {
  const dir = await window.desk.pickWorkspace();
  if (!dir) return;
  applySettings(await window.desk.settings());
  startDraft(dir);
  void loadHistory(dir);
}

export async function removeWorkspace(dir: string): Promise<void> {
  const workspaces = (get().settings?.workspaces ?? []).filter((item) => item !== dir);
  await updateSettings({ workspaces });
}

function addSnapshot(snapshot: SessionSnapshot): void {
  const view = fromSnapshot(snapshot, Date.now());
  set((state) => ({
    sessions: { ...state.sessions, [snapshot.id]: view },
    order: state.order.includes(snapshot.id) ? state.order : [...state.order, snapshot.id],
  }));
  viewedAt.set(snapshot.id, Date.now());
  restoreDraft(snapshot.id, snapshot.conversation_id);
}

let promoting: Promise<string | null> | null = null;

/** The active session; a draft becomes one first (for @ completion or sending). */
export function ensureSession(): Promise<string | null> {
  const state = get();
  if (state.active) return Promise.resolve(state.active);
  if (!state.draft?.workspace) return Promise.resolve(null);
  promoting ??= createFromDraft(state.draft).finally(() => {
    promoting = null;
  });
  return promoting;
}

async function createFromDraft(draft: Draft): Promise<string | null> {
  await makeRoom();
  const result = await window.desk.createSession({
    cwd: draft.workspace,
    mode: draft.mode,
    no_net: draft.noNet,
    ...(draft.profile ? { profile: draft.profile } : {}),
  });
  if (!report(result)) return null;
  const snapshot = result.data.session;
  addSnapshot(snapshot);
  await window.desk.subscribe(snapshot.id, snapshot.event_id);
  set((state) => {
    const composer = { ...state.composer };
    const from = `draft:${draft.workspace}`;
    if (composer[from] !== undefined) composer[snapshot.id] = composer[from];
    delete composer[from];
    return { active: snapshot.id, draft: null, composer, lastPromotion: { from, to: snapshot.id } };
  });
  for (const { auto: _auto, ...member } of draft.members) {
    const added = await window.desk.addMember(snapshot.id, member);
    if (added.ok) joinMember(snapshot.id, added.data.member);
    else toast('error', `${member.name}：${errorText(added)}`);
  }
  void loadCommands();
  return snapshot.id;
}

export async function resumeConversation(entry: HistoryEntry): Promise<void> {
  if (entry.session_id && get().sessions[entry.session_id]) {
    selectSession(entry.session_id);
    return;
  }
  await makeRoom();
  const result = await window.desk.createSession({ resume: entry.id });
  if (!result.ok && result.sessionId) {
    await refresh();
    selectSession(result.sessionId);
    return;
  }
  if (!report(result)) return;
  addSnapshot(result.data.session);
  await window.desk.subscribe(result.data.session.id, result.data.session.event_id);
  selectSession(result.data.session.id);
  scheduleHistory(result.data.session.workspace);
}

export async function sendPrompt(text: string, attachments: PromptAttachment[], options?: PromptOptions): Promise<boolean> {
  const id = await ensureSession();
  if (!id) return false;
  const result = await window.desk.sendPrompt(id, text, attachments, options);
  return report(result);
}

/** The composer's next message opens a discussion; a second call goes back to DeskCode alone. */
export function openTable(toggle = false): void {
  const state = get();
  const ui = useUi.getState();
  if (ui.table) {
    if (toggle) useUi.setState({ table: null });
    focusComposer();
    return;
  }
  if (!activeView(state) && !state.draft) return;
  // People are chosen in the composer now; the members panel would show the same list beside it.
  useUi.setState({ table: { out: currentMembers(state).slice(SEAT_LIMIT - 1).map((member) => member.name), added: [], rounds: 2 }, ...(ui.drawerTab === 'members' ? { drawerOpen: false } : {}) });
  focusComposer();
}

const sameName = (a: string, b: string) => a.toLowerCase() === b.toLowerCase();

/** Asks someone to take part in the discussion about to start, or not to. */
export async function seat(person: Candidate, on: boolean): Promise<void> {
  const { table } = useUi.getState();
  if (!table) return;
  const change = (patch: (now: NonNullable<typeof table>) => Partial<NonNullable<typeof table>>) =>
    useUi.setState(({ table: now }) => (now ? { table: { ...now, ...patch(now) } } : {}));
  if (on) {
    change((now) => ({ out: now.out.filter((name) => !sameName(name, person.name)) }));
    if (!person.invite) return;
    // Quiet until named, so a discussion does not make every later answer longer.
    const failure = await addMember({ ...person.invite, join: false });
    if (failure) toast('error', failure);
    else change((now) => ({ added: [...now.added, person.name] }));
    return;
  }
  const member = table.added.some((name) => sameName(name, person.name)) ? currentMembers(get()).find((item) => sameName(item.name, person.name)) : undefined;
  if (member) {
    change((now) => ({ added: now.added.filter((name) => !sameName(name, person.name)) }));
    await removeMember(member.id);
  } else {
    change((now) => ({ out: [...now.out, person.name] }));
  }
}

/** Puts a question to everyone who takes part. */
export async function startDiscussion(text: string, attachments: PromptAttachment[], seats: Seat[], rounds: number): Promise<boolean> {
  const id = await ensureSession();
  if (!id) return false;
  const present = get().sessions[id]?.summary.members ?? [];
  const members: string[] = [];
  for (const { id: seatId, name, on } of seats) {
    if (!on) continue;
    // Those chosen before the conversation started have their ids only now.
    const known = seatId === MAIN_SEAT ? MAIN_SEAT : present.find((member) => sameName(member.name, name))?.id;
    if (!known) return false; // Creating the session said why this one could not join.
    members.push(known);
  }
  return sendPrompt(text, attachments, { discuss: { rounds, members } });
}

/** DeskCode starts on what the discussion concluded. */
export async function followConclusion(): Promise<void> {
  await sendPrompt(t('discussion.goPrompt'), []);
}

function patchSummary(id: string, patch: Partial<SessionSummary>): void {
  set((state) => {
    const view = state.sessions[id];
    if (!view) return {};
    return { sessions: { ...state.sessions, [id]: { ...view, summary: { ...view.summary, ...patch } } } };
  });
}

function patchMembers(id: string, change: (members: SessionMember[]) => SessionMember[]): void {
  const view = get().sessions[id];
  if (view) patchSummary(id, { members: change(view.summary.members ?? []) });
}

function currentMembers(state: State): SessionMember[] {
  return activeView(state)?.summary.members ?? (state.draft ? draftMembers(state.draft.members) : []);
}

function patchDraftMembers(change: (members: SavedMember[]) => SavedMember[]): void {
  set(({ draft }) => (draft ? { draft: { ...draft, members: change(draft.members) } } : {}));
}

/** Invites a member into the conversation; one that has not started keeps it
 * until it does. Returns what went wrong, or null. */
export async function addMember(input: MemberInput): Promise<string | null> {
  if (promoting) await promoting;
  const { active, draft } = get();
  if (!active && draft?.workspace) {
    const member: SavedMember = { name: '', persona: '', profile: draft.profile, permission: 'read', join: true, ...input, auto: false };
    if (draft.members.some((item) => sameName(item.name, member.name))) return t('members.nameTaken');
    if (draft.members.length >= SEAT_LIMIT) return t('members.full');
    patchDraftMembers((members) => [...members, member]);
    return null;
  }
  const id = await ensureSession();
  if (!id) return t('members.noSession');
  const result = await window.desk.addMember(id, input);
  if (!result.ok) return errorText(result);
  joinMember(id, result.data.member);
  return null;
}

function joinMember(id: string, member: SessionMember): void {
  patchMembers(id, (members) => (members.some((item) => item.id === member.id) ? members : [...members, member]));
}

/** Keeps a member for later conversations, or updates the one kept under its name. */
export async function saveMember(member: SavedMember): Promise<void> {
  const others = (get().settings?.savedMembers ?? []).filter((item) => item.name !== member.name);
  await updateSettings({ savedMembers: [...others, member] });
}

export async function forgetMember(name: string): Promise<void> {
  await updateSettings({ savedMembers: (get().settings?.savedMembers ?? []).filter((item) => item.name !== name) });
}

/** Changes a member of the conversation. Returns what went wrong, or null. */
export async function updateMember(memberId: string, input: MemberInput): Promise<string | null> {
  const view = activeView(get());
  if (!view) {
    if (!get().draft) return t('members.noSession');
    patchDraftMembers((members) => members.map((item) => (`new:${item.name}` === memberId ? { ...item, ...input } : item)));
    return null;
  }
  const before = view.summary.members ?? [];
  // The switch answers at once; a refusal puts it back.
  patchMembers(view.id, (members) => members.map((item) => (item.id === memberId ? { ...item, ...input } : item)));
  const result = await window.desk.updateMember(view.id, memberId, input);
  if (!result.ok) {
    patchMembers(view.id, (members) => members.map((item) => (item.id === memberId ? (before.find((old) => old.id === memberId) ?? item) : item)));
    return errorText(result);
  }
  patchMembers(view.id, (members) => members.map((item) => (item.id === memberId ? { ...item, ...result.data.member } : item)));
  return null;
}

export async function removeMember(memberId: string): Promise<void> {
  const view = activeView(get());
  if (!view) {
    patchDraftMembers((members) => members.filter((item) => `new:${item.name}` !== memberId));
    return;
  }
  if (report(await window.desk.removeMember(view.id, memberId))) patchMembers(view.id, (members) => members.filter((item) => item.id !== memberId));
}

export async function skipMember(memberId: string): Promise<void> {
  const view = activeView(get());
  if (view) report(await window.desk.skipMember(view.id, memberId));
}

/** Puts a reply into the composer as a quote, to answer or build on it. */
export function quoteIntoComposer(text: string, author?: string): void {
  const state = get();
  const key = composerKey(state);
  const quote = quoteText(text, author ? t('thread.quoteBy', { name: author }) : undefined);
  setComposer(key, withQuote(state.composer[key] ?? '', quote));
  focusComposer();
}

/**
 * Sends a failed or stopped request again. Pasted images are not kept, so a
 * request with images goes back to the composer instead.
 */
export async function retryTurn(id: string, turnId: string): Promise<void> {
  const view = get().sessions[id];
  const request = view?.items.find((item): item is Extract<TimelineItem, { type: 'user' }> => item.type === 'user' && item.turnId === turnId);
  if (!view || !request) return;
  if (request.attachments.some((attachment) => attachment.type === 'image')) {
    setComposer(id, request.text);
    toast('info', t('thread.retryImages'));
    focusComposer();
    return;
  }
  const files: PromptAttachment[] = request.attachments.flatMap((attachment) =>
    attachment.type === 'file' && attachment.path ? [{ type: 'file' as const, path: attachment.path }] : [],
  );
  report(await window.desk.sendPrompt(id, request.text, files));
}

/** Saves the conversation as a Markdown file where the user chooses. */
export async function exportConversation(id: string): Promise<void> {
  const state = get();
  const view = state.sessions[id];
  if (!view) return;
  const models = new Map((state.providers?.providers ?? []).map((provider) => [provider.name, provider.model]));
  const content = conversationMarkdown(view, t, new Date(), (profile) => models.get(profile) || profile);
  const result = await window.desk.saveText(`${view.summary.title || t('sidebar.untitled')}.md`, content);
  if (!report(result) || !result.data) return;
  toast('info', t('export.saved', { path: result.data.path }));
}

export async function setMode(mode: Mode): Promise<void> {
  const state = get();
  const view = activeView(state);
  if (!view) {
    if (state.draft) set({ draft: { ...state.draft, mode } });
    return;
  }
  const previous = view.summary.mode;
  if (mode === 'plan' && previous !== 'plan') set((s) => ({ modeBeforePlan: { ...s.modeBeforePlan, [view.id]: previous } }));
  patchSummary(view.id, { mode });
  const result = await window.desk.setMode(view.id, mode, null);
  if (!report(result)) patchSummary(view.id, { mode: previous });
}

export async function toggleNetwork(): Promise<void> {
  const state = get();
  const view = activeView(state);
  if (!view) {
    if (state.draft) set({ draft: { ...state.draft, noNet: !state.draft.noNet } });
    return;
  }
  const noNet = !view.summary.no_net;
  patchSummary(view.id, { no_net: noNet });
  const result = await window.desk.setMode(view.id, null, noNet);
  if (!report(result)) patchSummary(view.id, { no_net: !noNet });
}

export async function setModel(profile: string): Promise<void> {
  const state = get();
  const view = activeView(state);
  const model = state.providers?.providers.find((item) => item.name === profile);
  if (!view) {
    if (state.draft) set({ draft: { ...state.draft, profile } });
    return;
  }
  const result = await window.desk.setModel(view.id, profile);
  if (!report(result)) return;
  toast('info', t(result.data.context_reset ? 'session.contextReset' : 'session.modelSwitched', { model: model?.model || profile }));
}

export async function approve(option: string, feedback?: string): Promise<void> {
  const view = activeView(get());
  const request = view?.approval;
  if (!view || !request) return;
  set((state) => ({ busy: { ...state.busy, [view.id]: 'approve' } }));
  const result = await window.desk.approve(view.id, request.request_id, option, feedback);
  set((state) => {
    const busy = { ...state.busy };
    delete busy[view.id];
    return { busy };
  });
  report(result);
}

export async function cancel(clearQueue = false): Promise<void> {
  const view = activeView(get());
  if (view) report(await window.desk.cancel(view.id, clearQueue));
}

export async function approvePlan(): Promise<void> {
  const state = get();
  const view = activeView(state);
  if (!view) return;
  const mode = state.modeBeforePlan[view.id] ?? 'ask';
  patchSummary(view.id, { mode });
  await sendPrompt(t('thread.planApprovedPrompt'), [], { mode });
}

export async function renameSession(id: string, title: string): Promise<void> {
  const trimmed = title.trim();
  if (!trimmed) return;
  patchSummary(id, { title: trimmed });
  if (report(await window.desk.renameSession(id, trimmed))) scheduleHistory(get().sessions[id]?.summary.workspace ?? '');
}

export async function closeSession(id: string, forget: boolean): Promise<void> {
  const view = get().sessions[id];
  const result = await window.desk.closeSession(id, forget);
  if (!report(result)) return;
  await window.desk.unsubscribe(id);
  if (forget) setComposer(id, '');
  keepDrafts();
  dropSession(id);
  if (get().active === null && view) startDraft(view.summary.workspace);
  if (view) scheduleHistory(view.summary.workspace);
}

export async function compact(id: string): Promise<void> {
  set((state) => ({ busy: { ...state.busy, [id]: 'compact' } }));
  const result = await window.desk.compact(id);
  set((state) => {
    const busy = { ...state.busy };
    delete busy[id];
    return { busy };
  });
  if (report(result)) toast('info', t('session.compacted'));
}

/** Rewinds to before a turn; its prompt goes back into the composer. */
export async function rewind(id: string, turnId: string, files: boolean): Promise<boolean> {
  const result = await window.desk.rewind(id, turnId, files);
  if (!report(result)) return false;
  set((state) => ({ composer: { ...state.composer, [id]: result.data.prompt } }));
  toast('info', t('thread.rewound', { count: result.data.removed_turns }));
  focusComposer();
  return true;
}

export function focusComposer(): void {
  requestAnimationFrame(() => {
    const input = document.querySelector<HTMLTextAreaElement>('[data-testid="composer-input"]');
    if (!input) return;
    input.focus();
    input.setSelectionRange(input.value.length, input.value.length);
  });
}

/**
 * Quits DeskCode, which also stops the desk serve it started. Conversations
 * still running would be cut off, so that is asked first.
 */
export function quitApp(): void {
  const running = Object.values(get().sessions).filter((view) => view.running.length > 0 || view.summary.running).length;
  if (running === 0) {
    void window.desk.quit();
    return;
  }
  askConfirm({
    title: t('app.quitTitle'),
    body: t('app.quitRunning', { count: running }),
    confirm: t('app.quit'),
    danger: true,
    onConfirm: () => void window.desk.quit(),
  });
}

/** Open sessions in sidebar order: by workspace, then as opened. */
export function sessionOrder(state: State): string[] {
  const ids: string[] = [];
  for (const workspace of knownWorkspaces(state)) {
    for (const id of state.order) if (state.sessions[id]?.summary.workspace === workspace) ids.push(id);
  }
  for (const id of state.order) if (!ids.includes(id)) ids.push(id);
  return ids;
}

/** Selects the next (1) or previous (-1) open session, wrapping around. */
export function selectAdjacentSession(step: 1 | -1): void {
  const state = get();
  const ids = sessionOrder(state);
  if (ids.length === 0) return;
  const index = state.active ? ids.indexOf(state.active) : -1;
  const next = index < 0 ? (step > 0 ? 0 : ids.length - 1) : (index + step + ids.length) % ids.length;
  selectSession(ids[next]);
}

// ---- model configurations ----

export function openSettings(tab?: State['settingsTab']): void {
  set(tab ? { settingsOpen: true, settingsTab: tab } : { settingsOpen: true });
}

/** No model is configured yet: the window shows the first-run setup. */
export function needsModel(state: State): boolean {
  return state.daemon.state === 'ready' && !!state.providers && state.providers.providers.length === 0;
}

export async function refreshProviders(): Promise<void> {
  const result = await window.desk.providers();
  if (!result.ok) return;
  set((state) => {
    const providers = result.data;
    const names = providers.providers.map((provider) => provider.name);
    // A draft keeps its model unless none was chosen yet or it was deleted.
    const draft =
      state.draft && (!state.draft.profile || !names.includes(state.draft.profile)) ? { ...state.draft, profile: providers.active } : state.draft;
    return { providers, draft };
  });
}

let presetsLoading: Promise<void> | null = null;

export function loadPresets(): Promise<void> {
  if (get().presets) return Promise.resolve();
  presetsLoading ??= window.desk
    .presets()
    .then((result) => {
      if (result.ok) set({ presets: result.data.presets });
    })
    .finally(() => {
      presetsLoading = null;
    });
  return presetsLoading;
}

export async function saveProvider(input: ProviderInput): Promise<{ ok: true; provider: Provider } | { ok: false; error: string }> {
  const result = await window.desk.saveProvider(input);
  if (!result.ok) return { ok: false, error: errorText(result) };
  await refreshProviders();
  return { ok: true, provider: result.data.provider };
}

export async function deleteProvider(name: string): Promise<void> {
  if (report(await window.desk.deleteProvider(name))) await refreshProviders();
}

export async function setActiveProvider(name: string): Promise<void> {
  if (report(await window.desk.setActiveProvider(name))) await refreshProviders();
}

export function setComposer(key: string, text: string): void {
  set((state) => ({ composer: { ...state.composer, [key]: text } }));
}

export async function forgetConversation(entry: HistoryEntry): Promise<void> {
  // Closing with forget=1 needs an open session; open it first.
  const opened = await window.desk.createSession({ resume: entry.id });
  const id = opened.ok ? opened.data.session.id : opened.sessionId;
  if (!id) {
    report(opened);
    return;
  }
  report(await window.desk.closeSession(id, true));
  scheduleHistory(entry.workspace);
}
