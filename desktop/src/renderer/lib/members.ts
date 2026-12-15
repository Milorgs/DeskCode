// Rules and looks shared by everything that shows members: the name rules
// mirror serve's (src/members.cpp), so a form can explain a refusal before
// sending it.
import type { SessionMember } from '../../shared/protocol';
import type { MessageKey } from '../i18n';

export const NAME_LIMIT = 24;

/** What is wrong with a member name; null when serve would take it. */
export function memberNameProblem(name: string, others: SessionMember[]): MessageKey | null {
  const trimmed = name.trim();
  if (!trimmed) return 'members.nameRequired';
  if (Array.from(trimmed).length > NAME_LIMIT) return 'members.nameTooLong';
  for (const char of trimmed) {
    const ascii = char.charCodeAt(0) < 0x80;
    // Punctuation would end an @mention early, so it is refused here too.
    if (ascii ? !/[A-Za-z0-9_-]/.test(char) : /[\s\p{P}]/u.test(char)) return 'members.nameChars';
  }
  if (trimmed.toLowerCase() === 'deskcode') return 'members.nameReserved';
  if (others.some((member) => member.name.toLowerCase() === trimmed.toLowerCase())) return 'members.nameTaken';
  return null;
}

// Hues that stay apart from each other and from the accent, in both themes.
const HUES = [205, 155, 28, 335, 265, 185, 95, 5];

/**
 * A member's hue, from its name: the same colour before and after it joins,
 * and in every conversation. FNV-1a, from a start that keeps the ready-made
 * roles apart in both languages.
 */
export function memberHue(name: string): number {
  let hash = 2166136267;
  for (let index = 0; index < name.length; index++) hash = Math.imul(hash ^ name.charCodeAt(index), 16777619) >>> 0;
  return HUES[((hash ^ (hash >>> 15)) >>> 0) % HUES.length];
}

/** The first letter of a name: a whole character, upper case for Latin. */
export function initial(name: string): string {
  const first = Array.from(name.trim())[0] ?? '?';
  return first.toUpperCase();
}
