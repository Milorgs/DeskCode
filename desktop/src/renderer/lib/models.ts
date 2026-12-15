// Helpers for the model form, following the terminal's "Add model" rules.

/** The two presets that are a protocol rather than a provider. */
const GENERIC = new Set(['openai', 'anthropic']);

/** A free name for a new configuration: the preset's slug (deepseek, deepseek-2, ...) or model-N. */
export function suggestName(presetId: string, taken: readonly string[]): string {
  if (presetId && !GENERIC.has(presetId)) {
    let name = presetId;
    for (let n = 2; taken.includes(name); n++) name = `${presetId}-${n}`;
    return name;
  }
  let n = 1;
  while (taken.includes(`model-${n}`)) n++;
  return `model-${n}`;
}

/**
 * A context window as typed: "200K", "1M", "128000". Empty or 0 means
 * automatic (null); anything else unreadable is undefined.
 */
export function parseWindow(text: string): number | null | undefined {
  const value = text.trim().replace(/[,_\s]/g, '');
  if (!value) return null;
  const match = /^(\d+(?:\.\d+)?)([kKmM]?)$/.exec(value);
  if (!match) return undefined;
  const factor = match[2].toLowerCase() === 'k' ? 1000 : match[2].toLowerCase() === 'm' ? 1_000_000 : 1;
  const tokens = Math.round(Number(match[1]) * factor);
  if (!Number.isFinite(tokens) || tokens > 2_000_000_000) return undefined;
  return tokens === 0 ? null : tokens;
}

/** 200000 → "200K", 1000000 → "1M"; other counts as they are. */
export function formatWindow(tokens: number): string {
  if (tokens % 1_000_000 === 0) return `${tokens / 1_000_000}M`;
  if (tokens % 1000 === 0) return `${tokens / 1000}K`;
  return String(tokens);
}
