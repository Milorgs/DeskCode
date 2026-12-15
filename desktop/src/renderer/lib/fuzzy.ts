// Fuzzy matching for the command palette: every space-separated term must
// appear in order as a subsequence; whole substrings, word starts and runs
// of consecutive letters rank higher.

const BOUNDARY = /[\s/\\._\-:@#()[\]]/;

function termScore(term: string, text: string): number | null {
  const index = text.indexOf(term);
  if (index >= 0) {
    const atWord = index === 0 || BOUNDARY.test(text[index - 1]);
    return 100 + term.length * 10 + (atWord ? 40 : 0) - Math.min(index, 40);
  }
  let score = 0;
  let from = 0;
  let previous = -2;
  for (const char of term) {
    const found = text.indexOf(char, from);
    if (found < 0) return null;
    if (found === previous + 1) score += 8;
    if (found === 0 || BOUNDARY.test(text[found - 1])) score += 6;
    score += 1 - Math.min(found - from, 10) * 0.2;
    previous = found;
    from = found + 1;
  }
  return score;
}

/** Higher is better; null when some term does not match. An empty query scores 0. */
export function fuzzyScore(query: string, text: string): number | null {
  const terms = query.toLowerCase().split(/\s+/).filter(Boolean);
  const haystack = text.toLowerCase();
  let total = 0;
  for (const term of terms) {
    const score = termScore(term, haystack);
    if (score === null) return null;
    total += score;
  }
  return total;
}

/** Items matching the query, best first; ties keep their order. */
export function fuzzyFilter<T>(items: readonly T[], query: string, text: (item: T) => string, limit = 50): T[] {
  if (!query.trim()) return items.slice(0, limit);
  const scored: { item: T; score: number; index: number }[] = [];
  items.forEach((item, index) => {
    const score = fuzzyScore(query, text(item));
    if (score !== null) scored.push({ item, score, index });
  });
  scored.sort((a, b) => b.score - a.score || a.index - b.index);
  return scored.slice(0, limit).map((entry) => entry.item);
}
