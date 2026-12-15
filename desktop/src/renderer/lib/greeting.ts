// The greeting on the start screen and the initial in the account corner.

export type DayPart = 'morning' | 'forenoon' | 'noon' | 'afternoon' | 'evening' | 'night';

/** Part of the day for a local hour (0-23), as Chinese greetings divide it. */
export function dayPart(hour: number): DayPart {
  if (hour >= 5 && hour < 9) return 'morning';
  if (hour >= 9 && hour < 12) return 'forenoon';
  if (hour >= 12 && hour < 14) return 'noon';
  if (hour >= 14 && hour < 18) return 'afternoon';
  if (hour >= 18 && hour < 23) return 'evening';
  return 'night';
}

/** First letter of a name, upper-cased, for an avatar; '' for an empty name. */
export function initial(name: string): string {
  const first = Array.from(name.trim())[0] ?? '';
  return first.toUpperCase();
}

/** Stands in for a placeholder that a control fills: aroundMark(t('key', { name: MARK })). */
export const MARK = '\u0000';

/** A translated sentence cut where MARK went, so a control can sit there. */
export function aroundMark(text: string): [string, string] {
  const index = text.indexOf(MARK);
  if (index < 0) return [text, ''];
  return [text.slice(0, index), text.slice(index + MARK.length)];
}
