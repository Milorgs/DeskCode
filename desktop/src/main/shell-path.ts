// An app started from the Dock or Finder gets a bare PATH, without Homebrew
// or anything set up in the shell's startup files, so desk could not find the
// tools a terminal has. Ask the login shell once and use its PATH.
import { execFile } from 'node:child_process';
import path from 'node:path';

const MARK = '__DESKCODE_PATH__';

/** The PATH a login shell printed between two marks; '' when it did not. */
export function pathFrom(output: string): string {
  const parts = output.split(MARK);
  const found = parts.length >= 3 ? parts[1].trim() : '';
  return found.split(':').some((dir) => path.posix.isAbsolute(dir)) ? found : '';
}

export function adoptShellPath(env: NodeJS.ProcessEnv = process.env, platform = process.platform): Promise<void> {
  // A terminal has already set it up.
  if (platform !== 'darwin' || env.TERM_PROGRAM || env.DESK_DESKTOP_E2E === '1') return Promise.resolve();
  const shell = env.SHELL && path.isAbsolute(env.SHELL) ? env.SHELL : '/bin/zsh';
  return new Promise((resolve) => {
    execFile(shell, ['-ilc', `printf '%s%s%s' '${MARK}' "$PATH" '${MARK}'`], { timeout: 4_000, env: { ...env, TERM: 'dumb' } }, (_error, stdout) => {
      const found = pathFrom(String(stdout ?? ''));
      if (found) env.PATH = found;
      resolve();
    });
  });
}
