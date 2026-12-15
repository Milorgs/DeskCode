// Files dropped on the window or picked in a dialog: images are attached,
// files of the workspace are mentioned with @, anything else is refused.
import { relativePath } from './format';

export const IMAGE_TYPES = ['image/png', 'image/jpeg', 'image/webp', 'image/gif'];

/** The @mention of a file, quoted when its path has spaces; null outside the workspace. */
export function mentionOf(path: string, workspace: string): string | null {
  // Windows paths compare with one kind of slash and without letter case.
  const windows = /^[A-Za-z]:[\\/]/.test(workspace);
  const plain = (value: string) => (windows ? value.replace(/\\/g, '/') : value);
  const file = plain(path);
  const root = plain(workspace);
  const inside = windows ? relativePath(file.toLowerCase(), root.toLowerCase()) : relativePath(file, root);
  if (!file || inside === '.' || inside === (windows ? file.toLowerCase() : file)) return null;
  const relative = file.slice(file.length - inside.length);
  return relative.includes(' ') ? `@"${relative}"` : `@${relative}`;
}

/** Adds words to a text at the caret, with spaces around them; returns the text and the new caret. */
export function insertWords(text: string, caret: number, words: string): { text: string; caret: number } {
  const before = text.slice(0, caret);
  const after = text.slice(caret);
  const left = before && !/\s$/.test(before) ? ' ' : '';
  const right = /^\s/.test(after) ? '' : ' ';
  const inserted = left + words + right;
  return { text: before + inserted + after, caret: before.length + inserted.length };
}
