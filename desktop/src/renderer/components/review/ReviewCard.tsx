import { CircleCheck, CornerDownRight, TriangleAlert } from 'lucide-react';
import type { Verdict } from '../../../shared/protocol';
import { withoutVerdict } from '../../lib/review';
import { useT } from '../../state/hooks';
import { applyReview } from '../../state/store';
import { Markdown } from '../thread/Markdown';

/** A member's review of the changes: the verdict first, then what it found. */
export function ReviewCard({ text, streaming, verdict, author, actionable }: { text: string; streaming: boolean; verdict?: Verdict; author: string; actionable: boolean }) {
  const t = useT();
  const body = withoutVerdict(text);
  const passed = verdict === 'pass';
  return (
    <div
      className={`rounded-2xl border px-4 pt-3 pb-3.5 ${verdict ? (passed ? 'border-success/35' : 'border-warning/45') : 'border-line'} bg-elevated`}
      data-testid="review"
      data-verdict={verdict ?? ''}
    >
      <div className="mb-1 flex items-center gap-2">
        <span className="text-xs text-muted">{t('review.title')}</span>
        {verdict && (
          <span
            className={`fade-in inline-flex items-center gap-1 rounded-full px-2 py-0.5 text-xs font-medium ${passed ? 'bg-success/12 text-success' : 'bg-warning-soft text-warning'}`}
          >
            {passed ? <CircleCheck size={12} /> : <TriangleAlert size={12} />}
            {t(passed ? 'review.pass' : 'review.changes')}
          </span>
        )}
      </div>
      {body && <Markdown text={body} streaming={streaming} />}
      {actionable && verdict === 'changes' && (
        <button
          type="button"
          data-testid="review-apply"
          onClick={() => void applyReview(author)}
          className="mt-2.5 inline-flex items-center gap-1.5 rounded-xl bg-accent px-3 py-1.5 text-[13px] font-medium text-accent-fg hover:opacity-90"
        >
          <CornerDownRight size={14} />
          {t('review.apply')}
        </button>
      )}
    </div>
  );
}
