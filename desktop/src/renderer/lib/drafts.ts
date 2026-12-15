// Text typed and not sent, kept across restarts. New conversations are kept
// by workspace ("draft:<dir>"), open ones by their saved conversation
// ("conv:<id>"), since a session gets another id every time it is opened.

const KEY = 'deskcode.drafts';
const LIMIT = 60;
const MAX_CHARS = 200_000;

export function loadDrafts(storage: Pick<Storage, 'getItem'> = localStorage): Record<string, string> {
  try {
    const saved = JSON.parse(storage.getItem(KEY) ?? '{}') as Record<string, unknown>;
    const drafts: Record<string, string> = {};
    for (const [key, text] of Object.entries(saved)) {
      if (typeof text === 'string' && text && /^(draft|conv):/.test(key)) drafts[key] = text;
    }
    return drafts;
  } catch {
    return {};
  }
}

/** Keeps the latest texts; very long ones (a pasted log) are left out. */
export function saveDrafts(drafts: Record<string, string>, storage: Pick<Storage, 'setItem'> = localStorage): void {
  const kept = Object.entries(drafts)
    .filter(([, text]) => text.trim() && text.length <= MAX_CHARS)
    .slice(-LIMIT);
  try {
    storage.setItem(KEY, JSON.stringify(Object.fromEntries(kept)));
  } catch {
    // Storage full or unavailable: the text just does not outlive the window.
  }
}
