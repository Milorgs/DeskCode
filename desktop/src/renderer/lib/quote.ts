// Quoting a reply into the composer: the reply becomes a Markdown block
// quote, with who said it when it was a member.

/** Quotes past this many characters are cut; the reply stays in the thread. */
export const QUOTE_LIMIT = 4000;

/** The text as a Markdown block quote, after an optional header line ("架构师 说："). */
export function quoteText(text: string, header?: string): string {
  let body = text.trim();
  if (body.length > QUOTE_LIMIT) body = `${body.slice(0, QUOTE_LIMIT).trimEnd()}…`;
  const lines = body.split('\n').map((line) => (line.trim() ? `> ${line}` : '>'));
  return [...(header ? [`> ${header}`] : []), ...lines].join('\n');
}

/** What the composer holds after adding a quote: earlier text, the quote, then room to write. */
export function withQuote(current: string, quote: string): string {
  const before = current.replace(/\s+$/, '');
  return `${before ? `${before}\n\n` : ''}${quote}\n\n`;
}
