// Labels for tool calls in the user's language. serve's titles are English
// ("Read src/x.cpp"); with the tool's name and input the card says the same
// thing in Chinese or English, with paths relative to the workspace.
import type { MessageKey, Translate } from '../i18n';
import type { ToolCallView } from '../state/events';
import { clip, relativePath } from './format';

export interface ToolLabel {
  text: string;
  /** Shown in a monospace font (commands). */
  mono: boolean;
}

function str(value: unknown): string {
  return typeof value === 'string' ? value : '';
}

/** Tool name from the title when serve did not send one (older servers). */
export function inferTool(title: string): string {
  const prefixes: [string, string][] = [
    ['Read ', 'read_file'],
    ['List ', 'list_files'],
    ['Outline ', 'code_outline'],
    ['Search the web: ', 'web_search'],
    ['Search "', 'search_text'],
    ['Edit ', 'edit_file'],
    ['Write ', 'write_file'],
    ['Fetch ', 'web_fetch'],
    ['Update plan', 'todo_write'],
    ['Submit plan', 'submit_plan'],
  ];
  for (const [prefix, tool] of prefixes) if (title.startsWith(prefix)) return tool;
  return '';
}

/** Input fields recovered from an English title (snapshots carry no input). */
function inputFromTitle(tool: string, title: string): Record<string, unknown> {
  const rest = title.slice(title.indexOf(' ') + 1);
  switch (tool) {
    case 'read_file':
    case 'list_files':
    case 'code_outline':
    case 'edit_file':
    case 'multi_edit':
    case 'write_file':
      return { path: rest };
    case 'run_shell':
      return { command: title };
    case 'web_fetch':
      return { url: rest };
    case 'search_text': {
      const match = /^Search "(.*)" in (.*)$/.exec(title);
      return match ? { query: match[1], path: match[2] } : {};
    }
    default:
      return {};
  }
}

export function toolName(call: ToolCallView): string {
  return call.tool || inferTool(call.title);
}

export function toolPath(call: ToolCallView, workspace: string): string {
  const tool = toolName(call);
  const input = call.input ?? inputFromTitle(tool, call.title);
  const path = str(input.path) || call.locations[0]?.path || '';
  return path ? relativePath(path, workspace) : '';
}

export function toolLabel(call: ToolCallView, workspace: string, t: Translate): ToolLabel {
  const tool = toolName(call);
  const input = call.input ?? inputFromTitle(tool, call.title);
  const path = toolPath(call, workspace) || '.';
  const plain = (text: string): ToolLabel => ({ text, mono: false });
  switch (tool) {
    case 'read_file':
    case 'list_files':
    case 'code_outline':
    case 'edit_file':
    case 'multi_edit':
    case 'write_file':
      return plain(t(`tool.${tool}` as MessageKey, { path }));
    case 'search_text':
      return plain(t('tool.search_text', { query: clip(str(input.query), 60) }));
    case 'run_shell':
      return { text: clip(str(input.command) || call.title, 160), mono: true };
    case 'web_fetch':
      return plain(t('tool.web_fetch', { url: clip(str(input.url), 80) }));
    case 'web_search':
      return plain(t('tool.web_search', { query: clip(str(input.query), 60) }));
    case 'todo_write':
    case 'submit_plan':
    case 'shell_output':
    case 'shell_kill':
    case 'subagent_output':
      return plain(t(`tool.${tool}` as MessageKey));
    case 'delegate_task':
      return plain(`${t('tool.delegate_task', { agent: str(input.agent) || 'coder' })} ${clip(str(input.prompt), 60)}`.trim());
    case 'delegate_research':
      return plain(t('tool.delegate_research', { question: clip(str(input.question), 60) }));
    case 'skill':
      return plain(t('tool.skill', { name: str(input.name) }));
    case 'lsp':
      return plain(`${t('tool.lsp', { action: str(input.action) })} ${path}`.trim());
    default:
      if (tool.startsWith('desktop_')) return plain(`${t('tool.desktop')} · ${tool.slice(8)}`);
      if (tool.startsWith('mcp_')) return plain(`${t('tool.mcp')} · ${tool.slice(4)}`);
      return plain(call.title || tool || '…');
  }
}

/** Text of a call's output content (commands, errors). */
export function toolText(call: ToolCallView): string {
  return call.content
    .map((item) => (item.type === 'content' ? item.content?.text ?? '' : ''))
    .filter(Boolean)
    .join('\n');
}
