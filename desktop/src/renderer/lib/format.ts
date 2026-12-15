// Small formatting helpers shared by the views.

// Paths come from the machine desk runs on: Windows ones use "\\", and a
// drive ("C:\\") is their root.
const WINDOWS = /^(?:[A-Za-z]:[\\/]|\\\\)/;

function lastSeparator(path: string): number {
  return WINDOWS.test(path) ? Math.max(path.lastIndexOf('/'), path.lastIndexOf('\\')) : path.lastIndexOf('/');
}

function trimEnd(path: string): string {
  return WINDOWS.test(path) ? path.replace(/[\\/]+$/, '') : path.replace(/\/+$/, '');
}

export function basename(path: string): string {
  const trimmed = trimEnd(path);
  const index = lastSeparator(trimmed);
  return index >= 0 ? trimmed.slice(index + 1) || '/' : trimmed;
}

export function dirname(path: string): string {
  const trimmed = trimEnd(path);
  const index = lastSeparator(trimmed);
  return index > 0 ? trimmed.slice(0, index) : '/';
}

/** Path relative to the workspace when it is inside it, else as given. */
export function relativePath(path: string, workspace: string): string {
  if (!workspace || !path) return path;
  if (path === workspace) return '.';
  const base = trimEnd(workspace);
  const next = path[base.length];
  const separator = next === '/' || (next === '\\' && WINDOWS.test(workspace));
  return path.startsWith(base) && separator ? path.slice(base.length + 1) : path;
}

/** "~/x" for paths under the home directory. */
export function tildePath(path: string, home: string): string {
  if (home && (path === home || path.startsWith(`${home}/`) || (WINDOWS.test(home) && path.startsWith(`${home}\\`)))) return `~${path.slice(home.length)}`;
  return path;
}

export function formatDuration(ms: number): string {
  if (!Number.isFinite(ms) || ms < 0) return '';
  if (ms < 1000) return `${(ms / 1000).toFixed(1)}s`;
  const seconds = Math.round(ms / 1000);
  if (seconds < 60) return `${seconds}s`;
  const minutes = Math.floor(seconds / 60);
  const rest = seconds % 60;
  if (minutes < 60) return `${minutes}m${String(rest).padStart(2, '0')}s`;
  const hours = Math.floor(minutes / 60);
  return `${hours}h${String(minutes % 60).padStart(2, '0')}m`;
}

export function formatTokens(count: number): string {
  if (!Number.isFinite(count) || count < 0) return '0';
  if (count < 1000) return String(Math.round(count));
  if (count < 1_000_000) return `${(count / 1000).toFixed(count < 10_000 ? 1 : 0)}k`;
  return `${(count / 1_000_000).toFixed(1)}M`;
}

/** Shortens long single-line text for titles. */
export function clip(text: string, max: number): string {
  const line = text.replace(/\s+/g, ' ').trim();
  return line.length > max ? `${line.slice(0, max - 1)}…` : line;
}
