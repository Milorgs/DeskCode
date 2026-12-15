// What a review says: serve reads the verdict (src/members.cpp); the window
// shows it as a badge, so the line that states it is left out of the text.

const VERDICT_LINE = /^[\s#*>_`-]*(?:结论|verdict)[\s:：*_`-]*(通过|没有问题|无需修改|需要修改|需修改|不通过|未通过|有问题|pass|approved?|lgtm|no changes|changes|needs changes|request changes|not approved|fail)/i;

/** The review without its verdict line; text that has none comes back as it is. */
export function withoutVerdict(text: string): string {
  const lines = text.split('\n');
  let seen = 0;
  for (let index = 0; index < lines.length && seen < 6; index++) {
    if (!lines[index].trim()) continue;
    seen++;
    if (VERDICT_LINE.test(lines[index])) return [...lines.slice(0, index), ...lines.slice(index + 1)].join('\n').trim();
  }
  return text;
}

/** Whether a text still streaming in opens like a review (its first line may not be whole yet). */
export function opensAsReview(text: string): boolean {
  return /^[\s#*>_`-]*(?:结论|verdict)/i.test(text);
}
