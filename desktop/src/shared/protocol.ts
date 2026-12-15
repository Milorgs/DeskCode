// Types for the desk serve protocol 2 (docs/serve-protocol.md) and the
// subset of ACP session updates it carries. Shared by the main process and
// the renderer; nothing here runs code.

export type Mode = 'ask' | 'edit' | 'plan' | 'full';
export const MODES: readonly Mode[] = ['ask', 'edit', 'plan', 'full'];

export interface UsageCounts {
  input: number;
  output: number;
  cache_read: number;
  total: number;
  cost?: number;
}

export type MemberPermission = 'chat' | 'read' | 'write';
export const MEMBER_PERMISSIONS: readonly MemberPermission[] = ['chat', 'read', 'write'];

/** Another AI invited into a session. */
export interface SessionMember {
  id: string;
  name: string;
  persona: string;
  /** The model configuration it speaks with. */
  profile: string;
  /** chat: talks only; read: reads the workspace; write: edits and runs commands. */
  permission: MemberPermission;
  /** Speaks after every request ("join the discussion"); otherwise only when named. */
  join: boolean;
  /** With join: speaks only after turns that changed files, and gives a verdict on them. */
  review?: boolean;
  /** When its review asks for changes, DeskCode makes them without being told (twice at most). */
  autofix?: boolean;
  usage?: UsageCounts;
  cost_label?: string;
}

/** The members' round under way: who speaks now and who still waits. */
export interface MemberRound {
  speaker: string;
  queue: string[];
}

/** Fields of a member to set; serve checks them. */
export interface MemberInput {
  name?: string;
  profile?: string;
  persona?: string;
  permission?: MemberPermission;
  join?: boolean;
  review?: boolean;
  autofix?: boolean;
}

/** What a review concludes. */
export type Verdict = 'pass' | 'changes';

/** The id DeskCode itself has among those who discuss. */
export const MAIN_SEAT = 'main';
export const DISCUSSION_ROUNDS = 3;

export interface DiscussionSeat {
  id: string;
  name: string;
  model?: string;
}

/** What one of them said in one round. */
export interface DiscussionStatement {
  round: number;
  member_id: string;
  name: string;
  text: string;
  status: 'speaking' | 'done' | 'failed' | 'skipped';
  error?: string;
  /** What it is looking at right now. */
  activity?: string;
}

export type DiscussionStatus = 'running' | 'done' | 'cancelled' | 'failed';

/** Steps of a discussion as they happen. */
export interface DiscussionEvent {
  session_id: string;
  turn_id: string;
  type: 'start' | 'round' | 'text' | 'activity' | 'done' | 'concluding' | 'conclusion' | 'end';
  round?: number;
  rounds?: number;
  members?: DiscussionSeat[];
  member_id?: string;
  text?: string;
  activity?: string;
  status?: string;
  error?: string;
  conclusion?: string;
}

/** How a prompt is handled besides running it. */
export interface PromptOptions {
  mode?: Mode;
  /** The members named in the prompt review this: a turn, "session" or "git". */
  review?: string;
  /** Several AIs discuss the prompt: member ids, MAIN_SEAT for DeskCode. */
  discuss?: { rounds: number; members: string[] };
}

/** A saved conversation whose text contains what was searched for. */
export interface SearchHit {
  id: string;
  title: string;
  workspace: string;
  updated: number;
  snippet: string;
}

export interface MemberTurnEvent {
  session_id: string;
  turn_id: string;
  member_id: string;
  name: string;
  status: 'done' | 'failed' | 'skipped';
  error?: string;
  verdict?: Verdict;
}

export interface SessionSummary {
  id: string;
  cwd?: string;
  workspace: string;
  mode: Mode;
  no_net: boolean;
  running: boolean;
  awaiting_approval: boolean;
  state: string;
  tokens: number;
  conversation_id: string;
  saved: boolean;
  title: string;
  branch: string;
  profile: string;
  model: string;
  reasoning_effort: string;
  /** -1 until the first request. */
  context_percent: number;
  queued: number;
  usage: { turn: UsageCounts; session: UsageCounts; cost_label?: string };
  updated: number;
  members?: SessionMember[];
  round?: MemberRound;
}

export interface AttachmentRecord {
  type: 'image' | 'file';
  name?: string;
  path?: string;
}

export interface TranscriptEntry {
  role: 'user' | 'assistant' | 'tool' | 'system' | 'discussion';
  text: string;
  turn_id?: string;
  attachments?: AttachmentRecord[];
  tool_call_id?: string;
  name?: string;
  title?: string;
  kind?: string;
  status?: string;
  /** The member that said or did this; absent for DeskCode. */
  author?: string;
  author_name?: string;
  verdict?: Verdict;
  /** A request a review sent by itself: the first or second time. */
  fix_round?: number;
  /** A discussion: who sat down, what everyone said, how DeskCode closed it. */
  rounds?: number;
  members?: DiscussionSeat[];
  statements?: DiscussionStatement[];
  conclusion?: string;
}

export interface Todo {
  content: string;
  status: string;
}

export interface PlanEntry {
  content: string;
  priority?: string;
  status: 'pending' | 'in_progress' | 'completed' | string;
}

export type Risk = 'read' | 'edit' | 'execute' | 'network' | 'desktop' | 'other';

export interface PermissionOption {
  optionId: string;
  name: string;
  kind: 'allow_once' | 'allow_always' | 'reject_once' | 'reject_always' | string;
}

export interface PermissionRequest {
  session_id: string;
  request_id: string;
  title: string;
  description: string;
  preview: string;
  tool_call_id: string;
  tool: string;
  kind: string;
  risk: Risk;
  options: PermissionOption[];
  /** The member asking; absent when DeskCode asks. */
  author?: string;
  author_name?: string;
}

export type SubagentStatus = 'started' | 'running' | 'completed' | 'failed' | 'cancelled';

export interface SubagentEvent {
  session_id?: string;
  agent_id: string;
  agent: string;
  status: SubagentStatus;
  prompt?: string;
  background?: boolean;
  readonly?: boolean;
  branch?: string;
  step?: number;
  tool?: string;
  title?: string;
  summary?: string;
  steps?: number;
  tokens?: number;
  usage?: { input: number; output: number; cache_read: number };
}

export interface SessionSnapshot extends SessionSummary {
  transcript: TranscriptEntry[];
  todos?: Todo[];
  pending_approval?: PermissionRequest;
  subagents: SubagentEvent[];
  event_id: number;
}

export type ToolKind = 'read' | 'edit' | 'delete' | 'move' | 'search' | 'execute' | 'think' | 'fetch' | 'switch_mode' | 'other';
export type ToolStatus = 'pending' | 'in_progress' | 'completed' | 'failed';

export interface TextContent {
  type: 'content';
  content: { type: 'text'; text: string };
}
export interface DiffContent {
  type: 'diff';
  path: string;
  /** null for a new file. */
  oldText: string | null;
  newText: string;
}
export type ToolContent = TextContent | DiffContent;

export interface ToolMeta {
  tool?: string;
  duration_ms?: number;
  exit_code?: number;
  running?: boolean;
  added?: number;
  removed?: number;
  truncated?: boolean;
  denied?: boolean;
  /** The member that made the call. */
  author?: string;
}

export interface ToolLocation {
  path: string;
  line?: number;
}

export type SessionUpdate =
  | { sessionUpdate: 'agent_message_chunk'; content: { type: 'text'; text: string }; _meta?: { author?: string } }
  | { sessionUpdate: 'agent_thought_chunk'; content: { type: 'text'; text: string }; _meta?: { author?: string } }
  | {
      sessionUpdate: 'tool_call';
      toolCallId: string;
      title: string;
      kind: ToolKind;
      status: ToolStatus;
      rawInput?: Record<string, unknown>;
      locations?: ToolLocation[];
      _meta?: ToolMeta;
    }
  | {
      sessionUpdate: 'tool_call_update';
      toolCallId: string;
      status?: ToolStatus;
      title?: string;
      kind?: ToolKind;
      content?: ToolContent[];
      _meta?: ToolMeta;
    }
  | { sessionUpdate: 'plan'; entries: PlanEntry[] }
  | { sessionUpdate: 'current_mode_update'; currentModeId: Mode };

export type TurnStatus = 'completed' | 'plan_ready' | 'cancelled' | 'failed';

export interface TurnDone {
  session_id: string;
  turn_id: string;
  status: TurnStatus;
  state: string;
  tokens: number;
  error?: string;
}

export interface UserMessageEvent {
  session_id: string;
  text: string;
  turn_id: string;
  attachments?: AttachmentRecord[];
}

/** One SSE event of a session, as the main process forwards it. */
export interface StreamEvent {
  session: string;
  /** SSE id; null for events the main process makes up. */
  id: number | null;
  event: string;
  // The payload is checked by the reducer that handles each event.
  data: any; // eslint-disable-line @typescript-eslint/no-explicit-any
}

export interface Health {
  ok: boolean;
  version: string;
  protocol?: number;
  capabilities?: string[];
  workspace: string;
  sandbox_backend?: string;
  sandbox_net_support?: boolean;
  pid?: number;
}

export interface WorkspaceInfo {
  workspace: string;
  conversations: number;
  updated: number;
  exists: boolean;
  default: boolean;
}

export interface HistoryEntry {
  id: string;
  title: string;
  workspace: string;
  profile?: string;
  model?: string;
  approval_mode?: string;
  updated: number;
  session_id?: string;
  in_use?: 'serve' | 'terminal' | 'unknown' | string;
}

export interface Provider {
  name: string;
  protocol: string;
  model: string;
  host: string;
  /** The address without credentials or query. */
  base_url?: string;
  has_key?: boolean;
  /** The budget in effect. */
  context_window: number;
  /** Set by hand; absent when automatic. */
  context_window_setting?: number;
  reasoning_effort?: string;
  active: boolean;
}

/** A ready-made provider entry, as the terminal's "Add model" offers. */
export interface ProviderPreset {
  /** The slug, or the protocol for the two generic entries. */
  id: string;
  label: string;
  protocol: 'openai' | 'anthropic';
  base_url: string;
  /** Suggested model; may be empty. */
  model: string;
  needs_key: boolean;
}

export interface ModelInfo {
  id: string;
  reported_context_window?: number;
}

/** A model configuration to add, or to change when original is set. */
export interface ProviderInput {
  profile: string;
  original?: string;
  preset?: string;
  protocol: 'openai' | 'anthropic';
  base_url: string;
  model: string;
  /** Absent: keep the saved key (only while the server stays the same). */
  api_key?: string;
  /** '' restores the provider's default. */
  reasoning_effort?: string;
  /** 0 restores automatic. */
  context_window?: number;
  reported_context_window?: number;
  make_active?: boolean;
}

export interface ProvidersResponse {
  active: string;
  providers: Provider[];
}

export interface McpServerStatus {
  name: string;
  source: 'config' | 'plugin' | string;
  transport: 'stdio' | 'http' | string;
  host?: string;
  disabled: boolean;
  oauth: boolean;
  status: 'disabled' | 'not_started' | 'connected' | 'not_connected' | string;
  tools?: number;
  resources?: number;
  prompts?: number;
}

export interface CommandInfo {
  name: string;
  description?: string;
  shadowed?: boolean;
}

export interface CommandsResponse {
  skills: CommandInfo[];
  commands: CommandInfo[];
  builtin: CommandInfo[];
}

export type PromptAttachment = { type: 'image'; data: string; name?: string } | { type: 'file'; path: string };

export interface CreateSessionOptions {
  cwd?: string;
  mode?: Mode;
  no_net?: boolean;
  profile?: string;
  title?: string;
  resume?: string;
}

export interface ChangeEntry {
  path: string;
  /** unchanged: created and removed again within the session. */
  status: 'added' | 'modified' | 'deleted' | 'unchanged';
  added?: number;
  removed?: number;
  binary?: boolean;
  /** Unified diff, when one file was asked for. */
  diff?: string;
  truncated?: boolean;
}

/** One line of `git status`: paths are relative to the repository root. */
export interface GitFile {
  path: string;
  /** Status letters of the index and the work tree ('?' for untracked). */
  index: string;
  worktree: string;
  from?: string;
  added?: number;
  removed?: number;
}

export interface GitState {
  available: boolean;
  /** Why the repository was not read. */
  reason?: string;
  toplevel?: string;
  branch?: string;
  files?: GitFile[];
  path?: string;
  diff?: string;
  staged_diff?: string;
  error?: string;
}

export interface RewindResult {
  prompt: string;
  removed_turns: number;
  files_summary?: string;
}
