// Which copy of the app runs, and whether a newer one is there: installed
// over this one while it runs (a restart switches to it), or released on
// GitHub (asked only when the user wants to know).
import { app, net } from 'electron';
import fs from 'node:fs';
import path from 'node:path';
import type { ApiResult, UpdateCheck } from '../shared/ipc';

const RELEASES = 'https://github.com/Milorgs/DeskCode/releases';
const LATEST = 'https://api.github.com/repos/Milorgs/DeskCode/releases/latest';

/** The file that changes with every build: the bundled main process, or the archive it is in. */
function bundle(): string {
  const root = app.getAppPath();
  return root.endsWith('.asar') ? root : path.join(root, 'out', 'main', 'index.js');
}

function stamp(file: string): { ino: number; mtimeMs: number } | null {
  try {
    // Electron answers for paths inside an archive; the archive itself is asked for directly.
    const stat = fs.statSync(file);
    return { ino: stat.ino, mtimeMs: stat.mtimeMs };
  } catch {
    return null;
  }
}

/** Read at startup: what is on disk later may be a newer copy. */
const started = stamp(bundle());

export function buildTime(): number {
  return started ? Math.round(started.mtimeMs) : 0;
}

/** Calls back once the running copy has been replaced on disk. */
export function watchForNewCopy(ready: () => void, intervalMs = 15_000): () => void {
  if (!started) return () => undefined;
  const timer = setInterval(() => {
    const now = stamp(bundle());
    // Missing means an installation is under way: look again later.
    if (!now || (now.ino === started.ino && now.mtimeMs === started.mtimeMs)) return;
    clearInterval(timer);
    ready();
  }, intervalMs);
  timer.unref();
  return () => clearInterval(timer);
}

/** 1 when a is newer than b, -1 when older, 0 when the same: "2.10.0" is newer than "2.9.1". */
export function compareVersions(a: string, b: string): number {
  const parts = (version: string) => version.replace(/^v/, '').split(/[.-]/).map((part) => Number.parseInt(part, 10) || 0);
  const left = parts(a);
  const right = parts(b);
  for (let index = 0; index < Math.max(left.length, right.length); index++) {
    const difference = (left[index] ?? 0) - (right[index] ?? 0);
    if (difference !== 0) return Math.sign(difference);
  }
  return 0;
}

export async function checkForUpdate(current: string): Promise<ApiResult<UpdateCheck>> {
  try {
    const response = await net.fetch(LATEST, { headers: { Accept: 'application/vnd.github+json', 'User-Agent': 'DeskCode-Desktop' }, signal: AbortSignal.timeout(15_000) });
    if (!response.ok) return { ok: false, status: response.status, error: `GitHub: HTTP ${response.status}` };
    const release = (await response.json()) as { tag_name?: unknown };
    const latest = typeof release.tag_name === 'string' ? release.tag_name.replace(/^v/, '') : '';
    if (!/^\d+(\.\d+)*/.test(latest)) return { ok: false, status: 0, error: 'GitHub: no release found' };
    return { ok: true, status: 200, data: { current, latest, newer: compareVersions(latest, current) > 0, url: `${RELEASES}/latest` } };
  } catch {
    return { ok: false, status: 0, error: 'unreachable' };
  }
}
