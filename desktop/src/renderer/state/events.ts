// Folds desk serve events into what a session view shows. Pure functions:
// the store calls applyEvents once per batch the main process delivers, and
// the unit tests drive the same code with recorded events.
import type {
  AttachmentRecord,
  DiscussionEvent,
  DiscussionSeat,
  DiscussionStatement,
  DiscussionStatus,
  PermissionRequest,
  PlanEntry,
  SessionSnapshot,
  SessionSummary,
  SessionUpdate,
  StreamEvent,
  SubagentEvent,
  ToolContent,
  ToolKind,
  ToolLocation,
  ToolMeta,
  ToolStatus,
  TurnStatus,
  Verdict,
} from '../../shared/protocol';

export interface ToolCallView {
  id: string;
  /** The tool's name (read_file, run_shell, ...); '' when unknown. */
  tool: string;
  title: string;
  kind: ToolKind;
  status: ToolStatus;
  input: Record<string, unknown> | null;
  locations: ToolLocation[];
  content: ToolContent[];
  meta: ToolMeta;
}

/**
 * Who said or did something: a member's id and the name it had then, or
 * neither for DeskCode itself.
 */
export interface Authored {
  author?: string;
  authorName?: string;
}

export type TimelineItem =
  /** fixRound: sent by a review that asked for changes, the first or second time. */
  | { type: 'user'; key: string; turnId: string; text: string; attachments: AttachmentRecord[]; fixRound?: number }
  | ({ type: 'assistant'; key: string; text: string; streaming: boolean; verdict?: Verdict } & Authored)
  | Discussion
  | ({ type: 'thought'; key: string; text: string; streaming: boolean; startedAt: number | null; endedAt: number | null } & Authored)
  | ({ type: 'tool'; key: string; call: ToolCallView } & Authored)
  /** A member's turn that ended without a reply. */
  | { type: 'member_note'; key: string; author: string; authorName: string; status: 'failed' | 'skipped'; error: string }
  | { type: 'subagent'; key: string; agent: SubagentEvent }
  | { type: 'compaction'; key: string; text: string }
  | { type: 'turn_end'; key: string; turnId: string; status: TurnStatus; tokens: number; error: string; durationMs: number | null };

/** Several AIs on one question: everyone's words round by round, then DeskCode's conclusion. */
export interface Discussion {
  type: 'discussion';
  key: string;
  turnId: string;
  rounds: number;
  seats: DiscussionSeat[];
  statements: DiscussionStatement[];
  conclusion: string;
  /** concluding: DeskCode is writing the conclusion. */
  status: DiscussionStatus | 'concluding';
}

export interface QueuedPrompt {
  turnId: string;
  text: string;
  attachments: AttachmentRecord[];
  fixRound?: number;
}

export interface SessionView {
  id: string;
  summary: SessionSummary;
  items: TimelineItem[];
  plan: PlanEntry[];
  approval: PermissionRequest | null;
  /** Prompts waiting behind the running one; shown above the composer. */
  queue: QueuedPrompt[];
  /** Turns started and not finished, oldest first. */
  running: string[];
  /** When each running turn started (ms). */
  started: Record<string, number>;
  lastEventId: number;
  nextKey: number;
  closed: boolean;
  /** Whether a snapshot has arrived. */
  loaded: boolean;
}

const EMPTY_USAGE = { input: 0, output: 0, cache_read: 0, total: 0 };

export function emptySummary(id: string, workspace = ''): SessionSummary {
  return {
    id,
    workspace,
    mode: 'ask',
    no_net: false,
    running: false,
    awaiting_approval: false,
    state: '',
    tokens: 0,
    conversation_id: '',
    saved: false,
    title: '',
    branch: '',
    profile: '',
    model: '',
    reasoning_effort: '',
    context_percent: -1,
    queued: 0,
    usage: { turn: { ...EMPTY_USAGE }, session: { ...EMPTY_USAGE } },
    updated: 0,
  };
}

export function emptyView(summary: SessionSummary): SessionView {
  return {
    id: summary.id,
    summary,
    items: [],
    plan: [],
    approval: null,
    queue: [],
    running: [],
    started: {},
    lastEventId: 0,
    nextKey: 0,
    closed: false,
    loaded: false,
  };
}

function toolStatus(value: unknown): ToolStatus {
  return value === 'pending' || value === 'in_progress' || value === 'completed' || value === 'failed' ? value : 'completed';
}

function discussionStatus(value: unknown): DiscussionStatus {
  return value === 'running' || value === 'cancelled' || value === 'failed' ? value : 'done';
}

function planFromTodos(todos: unknown): PlanEntry[] {
  if (!Array.isArray(todos)) return [];
  return todos
    .filter((todo): todo is { content: string; status: string } => !!todo && typeof todo.content === 'string')
    .map((todo) => ({ content: todo.content, status: typeof todo.status === 'string' ? todo.status : 'pending' }));
}

function summaryOf(data: Partial<SessionSummary> & Record<string, unknown>): Partial<SessionSummary> {
  const rest = { ...data };
  delete rest.session_id;
  delete rest.transcript;
  delete rest.todos;
  delete rest.pending_approval;
  delete rest.subagents;
  delete rest.event_id;
  return rest;
}

/** A view rebuilt from a snapshot (on connect, after rewind or a lost replay). */
export function fromSnapshot(snapshot: SessionSnapshot, now: number, previous?: SessionView): SessionView {
  const base = emptySummary(snapshot.id, snapshot.workspace);
  const view: SessionView = {
    ...emptyView({ ...base, ...summaryOf(snapshot as unknown as SessionSummary & Record<string, unknown>) } as SessionSummary),
    lastEventId: typeof snapshot.event_id === 'number' ? snapshot.event_id : 0,
    loaded: true,
  };
  if (!view.summary.workspace && snapshot.cwd) view.summary.workspace = snapshot.cwd;
  const transcript = Array.isArray(snapshot.transcript) ? snapshot.transcript : [];
  // The last `queued` user entries have not started yet; the one before them
  // runs while the session is running.
  const userIndexes = transcript.flatMap((entry, index) => (entry.role === 'user' ? [index] : []));
  const queuedCount = Math.max(0, Math.min(snapshot.queued ?? 0, userIndexes.length));
  const queuedIndexes = new Set(userIndexes.slice(userIndexes.length - queuedCount));
  const runningIndex = snapshot.running ? userIndexes[userIndexes.length - queuedCount - 1] : undefined;
  transcript.forEach((entry, index) => {
    const key = `k${view.nextKey++}`;
    if (entry.role === 'user') {
      const record: QueuedPrompt = { turnId: entry.turn_id ?? '', text: entry.text ?? '', attachments: entry.attachments ?? [] };
      if (entry.fix_round) record.fixRound = entry.fix_round;
      if (queuedIndexes.has(index)) {
        view.queue.push(record);
        return;
      }
      view.items.push({ type: 'user', key, ...record });
      if (index === runningIndex && record.turnId) {
        view.running.push(record.turnId);
        view.started[record.turnId] = previous?.started[record.turnId] ?? now;
      }
    } else if (entry.role === 'assistant') {
      const by = authorOf(entry.author, entry.author_name, view);
      view.items.push({ type: 'assistant', key, text: entry.text ?? '', streaming: false, ...by, ...(entry.verdict ? { verdict: entry.verdict } : {}) });
    } else if (entry.role === 'discussion') {
      view.items.push({
        type: 'discussion',
        key,
        turnId: entry.turn_id ?? '',
        rounds: entry.rounds ?? 1,
        seats: Array.isArray(entry.members) ? entry.members : [],
        statements: Array.isArray(entry.statements) ? entry.statements.map((said) => ({ ...said })) : [],
        conclusion: entry.conclusion ?? '',
        status: discussionStatus(entry.status),
      });
    } else if (entry.role === 'tool') {
      view.items.push({
        type: 'tool',
        key,
        ...authorOf(entry.author, entry.author_name, view),
        call: {
          id: entry.tool_call_id ?? key,
          tool: entry.name ?? '',
          title: entry.title || entry.text || '',
          kind: (entry.kind as ToolKind) || 'other',
          status: toolStatus(entry.status),
          input: null,
          locations: [],
          content: [],
          meta: {},
        },
      });
    } else if (entry.role === 'system') {
      view.items.push({ type: 'compaction', key, text: entry.text ?? '' });
    }
  });
  view.plan = planFromTodos(snapshot.todos);
  view.approval = snapshot.pending_approval ?? null;
  for (const agent of Array.isArray(snapshot.subagents) ? snapshot.subagents : []) {
    if (agent && typeof agent.agent_id === 'string') view.items.push({ type: 'subagent', key: `k${view.nextKey++}`, agent });
  }
  return view;
}

/** Applies a batch of events; returns a new view when anything changed. */
export function applyEvents(view: SessionView, events: StreamEvent[], now: number): SessionView {
  let draft: SessionView | null = null;
  for (const event of events) {
    if (event.event === 'snapshot') {
      draft = fromSnapshot(event.data as SessionSnapshot, now, draft ?? view);
      continue;
    }
    if (!draft) {
      draft = { ...view, items: view.items.slice(), queue: view.queue.slice(), running: view.running.slice(), started: { ...view.started } };
    }
    if (event.id !== null && event.id <= draft.lastEventId && draft.loaded) continue;
    applyOne(draft, event, now);
    if (event.id !== null && event.id > draft.lastEventId) draft.lastEventId = event.id;
  }
  return draft ?? view;
}

/** The author fields for a member id, with its current name when known. */
function authorOf(author: unknown, name: unknown, view: SessionView): Authored {
  if (typeof author !== 'string' || !author) return {};
  const known = view.summary.members?.find((member) => member.id === author)?.name;
  return { author, authorName: known || (typeof name === 'string' ? name : '') || author };
}

function sameAuthor(item: Authored, author: string | undefined): boolean {
  return (item.author ?? '') === (author ?? '');
}

function lastIndexWhere(items: TimelineItem[], test: (item: TimelineItem) => boolean): number {
  for (let index = items.length - 1; index >= 0; index--) if (test(items[index])) return index;
  return -1;
}

/**
 * The tool card of this call in the running turn. Some providers number
 * calls per response (call_0, call_1...), so ids repeat across turns, and
 * across the members speaking in one turn: an older turn's card, or another
 * speaker's, must not be reused.
 */
function toolIndex(items: TimelineItem[], id: string, author: string | undefined): number {
  for (let index = items.length - 1; index >= 0; index--) {
    const item = items[index];
    if (item.type === 'user') return -1;
    if (item.type === 'tool' && item.call.id === id && sameAuthor(item, author)) return index;
  }
  return -1;
}

/** Ends the streaming text and thought blocks, as a new block starts. */
function closeStreams(view: SessionView, now: number, keep?: 'assistant' | 'thought'): void {
  for (let index = view.items.length - 1; index >= 0 && index >= view.items.length - 4; index--) {
    const item = view.items[index];
    if (item.type === 'assistant' && item.streaming && keep !== 'assistant') view.items[index] = { ...item, streaming: false };
    if (item.type === 'thought' && item.streaming && keep !== 'thought') view.items[index] = { ...item, streaming: false, endedAt: now };
  }
}

function key(view: SessionView): string {
  return `k${view.nextKey++}`;
}

function startTurn(view: SessionView, prompt: QueuedPrompt, now: number): void {
  view.items.push({ type: 'user', key: key(view), ...prompt });
  view.running.push(prompt.turnId);
  view.started[prompt.turnId] = now;
}

function applyOne(view: SessionView, event: StreamEvent, now: number): void {
  const data = (event.data ?? {}) as Record<string, unknown>;
  switch (event.event) {
    case 'user_message': {
      const prompt: QueuedPrompt = {
        turnId: typeof data.turn_id === 'string' ? data.turn_id : '',
        text: typeof data.text === 'string' ? data.text : '',
        attachments: Array.isArray(data.attachments) ? (data.attachments as AttachmentRecord[]) : [],
        ...(typeof data.fix_round === 'number' && data.fix_round > 0 ? { fixRound: data.fix_round } : {}),
      };
      if (view.items.some((item) => item.type === 'user' && item.turnId === prompt.turnId && prompt.turnId)) break;
      if (view.queue.some((queued) => queued.turnId === prompt.turnId && prompt.turnId)) break;
      // serve runs prompts one after another; later ones wait in the queue.
      if (view.running.length > 0 || view.queue.length > 0) view.queue.push(prompt);
      else startTurn(view, prompt, now);
      break;
    }
    case 'update':
      applyUpdate(view, data.update as SessionUpdate, now);
      break;
    case 'permission_request':
      view.approval = data as unknown as PermissionRequest;
      break;
    case 'permission_resolved':
      if (view.approval && view.approval.request_id === data.request_id) view.approval = null;
      break;
    case 'session_meta':
      view.summary = { ...view.summary, ...summaryOf(data as Partial<SessionSummary> & Record<string, unknown>) };
      break;
    case 'subagent': {
      const agent = data as unknown as SubagentEvent;
      if (typeof agent.agent_id !== 'string') break;
      const index = lastIndexWhere(view.items, (item) => item.type === 'subagent' && item.agent.agent_id === agent.agent_id);
      if (index >= 0) {
        const item = view.items[index] as Extract<TimelineItem, { type: 'subagent' }>;
        view.items[index] = { ...item, agent: { ...item.agent, ...agent } };
      } else {
        closeStreams(view, now);
        view.items.push({ type: 'subagent', key: key(view), agent });
      }
      break;
    }
    case 'member_turn': {
      const author = typeof data.member_id === 'string' ? data.member_id : '';
      if (!author) break;
      closeStreams(view, now);
      if (data.verdict === 'pass' || data.verdict === 'changes') {
        const index = lastIndexWhere(view.items, (item) => item.type === 'user' || (item.type === 'assistant' && item.author === author));
        const item = view.items[index];
        if (item?.type === 'assistant') view.items[index] = { ...item, verdict: data.verdict };
      }
      if (data.status === 'failed' || data.status === 'skipped') {
        const { authorName } = authorOf(author, data.name, view);
        view.items.push({
          type: 'member_note',
          key: key(view),
          author,
          authorName: authorName ?? author,
          status: data.status,
          error: typeof data.error === 'string' ? data.error : '',
        });
      }
      break;
    }
    case 'discussion':
      applyDiscussion(view, data as unknown as DiscussionEvent, now);
      break;
    case 'context_compacted':
      view.items.push({ type: 'compaction', key: key(view), text: typeof data.summary === 'string' ? data.summary : '' });
      break;
    case 'turn_done': {
      const turnId = typeof data.turn_id === 'string' ? data.turn_id : '';
      closeStreams(view, now);
      // Calls still open when the turn ends did not finish.
      for (let index = view.items.length - 1; index >= 0; index--) {
        const item = view.items[index];
        if (item.type === 'user') break;
        if (item.type === 'tool' && (item.call.status === 'in_progress' || item.call.status === 'pending')) {
          view.items[index] = { ...item, call: { ...item.call, status: data.status === 'completed' ? 'completed' : 'failed' } };
        }
      }
      const started = view.started[turnId];
      view.items.push({
        type: 'turn_end',
        key: key(view),
        turnId,
        status: (['completed', 'plan_ready', 'cancelled', 'failed'].includes(data.status as string) ? data.status : 'failed') as TurnStatus,
        tokens: typeof data.tokens === 'number' ? data.tokens : 0,
        error: typeof data.error === 'string' ? data.error : '',
        durationMs: started === undefined ? null : Math.max(0, now - started),
      });
      view.running = view.running.filter((id) => id !== turnId);
      delete view.started[turnId];
      view.approval = null;
      const next = view.queue.shift();
      if (next) startTurn(view, next, now);
      break;
    }
    case 'queue_cleared':
      view.queue = [];
      break;
    case 'session_closed':
      view.closed = true;
      view.approval = null;
      break;
    default:
      break;
  }
}

/** One step of a discussion, folded into its item. */
function applyDiscussion(view: SessionView, event: DiscussionEvent, now: number): void {
  if (event.type === 'start') {
    closeStreams(view, now);
    view.items.push({
      type: 'discussion',
      key: key(view),
      turnId: event.turn_id,
      rounds: event.rounds ?? 1,
      seats: Array.isArray(event.members) ? event.members : [],
      statements: [],
      conclusion: '',
      status: 'running',
    });
    return;
  }
  const index = lastIndexWhere(view.items, (item) => item.type === 'discussion' && item.turnId === event.turn_id);
  if (index < 0) return;
  const table = view.items[index] as Discussion;
  const change = (patch: Partial<Discussion>) => {
    view.items[index] = { ...table, ...patch };
  };
  const say = (patch: (said: DiscussionStatement) => Partial<DiscussionStatement>) =>
    change({
      statements: table.statements.map((said) => (said.round === event.round && said.member_id === event.member_id ? { ...said, ...patch(said) } : said)),
    });
  switch (event.type) {
    case 'round': {
      const round = event.round ?? 1;
      if (table.statements.some((said) => said.round === round)) return;
      const opening = table.seats.map((seat): DiscussionStatement => ({ round, member_id: seat.id, name: seat.name, text: '', status: 'speaking' }));
      change({ statements: [...table.statements, ...opening] });
      return;
    }
    case 'text':
      say((said) => ({ text: said.text + (event.text ?? ''), activity: undefined }));
      return;
    case 'activity':
      say(() => ({ text: '', activity: event.activity }));
      return;
    case 'done':
      say((said) => ({
        status: event.status === 'failed' || event.status === 'skipped' ? event.status : 'done',
        text: event.text ?? said.text,
        error: event.error,
        activity: undefined,
      }));
      return;
    case 'concluding':
      change({ status: 'concluding' });
      return;
    case 'conclusion':
      change({ status: 'concluding', conclusion: table.conclusion + (event.text ?? '') });
      return;
    case 'end':
      change({ status: discussionStatus(event.status), conclusion: event.conclusion ?? table.conclusion });
      return;
    default:
      return;
  }
}

function applyUpdate(view: SessionView, update: SessionUpdate | undefined, now: number): void {
  if (!update || typeof update !== 'object') return;
  // While a member speaks, its updates carry its id.
  const meta = (update as { _meta?: { author?: unknown } })._meta;
  const by = authorOf(meta?.author, '', view);
  switch (update.sessionUpdate) {
    case 'agent_message_chunk': {
      const text = update.content?.text ?? '';
      if (!text) return;
      const last = view.items[view.items.length - 1];
      if (last && last.type === 'assistant' && last.streaming && sameAuthor(last, by.author)) {
        closeStreams(view, now, 'assistant');
        view.items[view.items.length - 1] = { ...last, text: last.text + text };
      } else {
        closeStreams(view, now);
        view.items.push({ type: 'assistant', key: key(view), text, streaming: true, ...by });
      }
      return;
    }
    case 'agent_thought_chunk': {
      const text = update.content?.text ?? '';
      if (!text) return;
      const last = view.items[view.items.length - 1];
      if (last && last.type === 'thought' && last.streaming && sameAuthor(last, by.author)) {
        closeStreams(view, now, 'thought');
        view.items[view.items.length - 1] = { ...last, text: last.text + text };
      } else {
        closeStreams(view, now);
        view.items.push({ type: 'thought', key: key(view), text, streaming: true, startedAt: now, endedAt: null, ...by });
      }
      return;
    }
    case 'tool_call': {
      closeStreams(view, now);
      const index = toolIndex(view.items, update.toolCallId, by.author);
      const call: ToolCallView = {
        id: update.toolCallId,
        tool: update._meta?.tool ?? '',
        title: update.title ?? '',
        kind: update.kind ?? 'other',
        status: toolStatus(update.status ?? 'in_progress'),
        input: update.rawInput && typeof update.rawInput === 'object' ? update.rawInput : null,
        locations: Array.isArray(update.locations) ? update.locations : [],
        content: [],
        meta: update._meta ? { ...update._meta } : {},
      };
      if (index >= 0) {
        const item = view.items[index] as Extract<TimelineItem, { type: 'tool' }>;
        view.items[index] = { ...item, call: { ...item.call, ...call, content: item.call.content } };
      } else {
        view.items.push({ type: 'tool', key: key(view), call, ...by });
      }
      return;
    }
    case 'tool_call_update': {
      const index = toolIndex(view.items, update.toolCallId, by.author);
      if (index < 0) {
        view.items.push({
          type: 'tool',
          key: key(view),
          ...by,
          call: {
            id: update.toolCallId,
            tool: update._meta?.tool ?? '',
            title: update.title ?? '',
            kind: update.kind ?? 'other',
            status: toolStatus(update.status ?? 'completed'),
            input: null,
            locations: [],
            content: Array.isArray(update.content) ? update.content : [],
            meta: update._meta ? { ...update._meta } : {},
          },
        });
        return;
      }
      const item = view.items[index] as Extract<TimelineItem, { type: 'tool' }>;
      view.items[index] = {
        ...item,
        call: {
          ...item.call,
          status: update.status ? toolStatus(update.status) : item.call.status,
          title: update.title ?? item.call.title,
          kind: update.kind ?? item.call.kind,
          content: Array.isArray(update.content) ? update.content : item.call.content,
          meta: { ...item.call.meta, ...(update._meta ?? {}) },
        },
      };
      return;
    }
    case 'plan':
      view.plan = Array.isArray(update.entries) ? update.entries : [];
      return;
    case 'current_mode_update':
      if (update.currentModeId) view.summary = { ...view.summary, mode: update.currentModeId };
      return;
    default:
      return;
  }
}

/** The turn running now, if any. */
export function pendingTurn(view: SessionView): string | null {
  return view.running[0] ?? null;
}
