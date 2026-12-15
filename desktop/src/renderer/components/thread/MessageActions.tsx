import { Quote } from 'lucide-react';
import { useT } from '../../state/hooks';
import { quoteIntoComposer } from '../../state/store';
import { CopyButton } from './CopyButton';

/** Under a reply: copy it, or quote it into the composer. Shown on hover, and always for the latest reply. */
export function MessageActions({ text, author, always }: { text: string; author?: string; always: boolean }) {
  const t = useT();
  return (
    <div
      className={`mt-1 -ml-1.5 flex items-center gap-0.5 transition-opacity ${
        always ? 'opacity-100' : 'opacity-0 group-focus-within/msg:opacity-100 group-hover/msg:opacity-100'
      }`}
      data-testid="message-actions"
    >
      <CopyButton text={text} testId="message-copy" />
      <button
        type="button"
        data-testid="message-quote"
        title={t('thread.quote')}
        onClick={() => quoteIntoComposer(text, author)}
        className="inline-flex items-center gap-1 rounded px-1.5 py-0.5 text-[11px] text-faint hover:bg-hover hover:text-fg"
      >
        <Quote size={12} />
        <span>{t('thread.quote')}</span>
      </button>
    </div>
  );
}
