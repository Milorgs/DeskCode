import { CircleCheck, CircleStop, CircleX, FileDiff, ListChecks, Play, RotateCw } from 'lucide-react';
import type { TurnStatus } from '../../../shared/protocol';
import { formatDuration, formatTokens } from '../../lib/format';
import { useT } from '../../state/hooks';
import type { SessionView } from '../../state/events';
import { approvePlan } from '../../state/store';
import { openDrawer, useUi } from '../../state/ui';
import { ReviewMenu } from '../review/ReviewMenu';

export function TurnFooter({
  status,
  tokens,
  durationMs,
  error,
  last,
  files = 0,
  view,
  turnId,
  onRetry,
}: {
  status: TurnStatus;
  tokens: number;
  durationMs: number | null;
  error: string;
  last: boolean;
  /** How many files the turn changed: it offers to show them, and a review of them. */
  files?: number;
  view?: SessionView;
  turnId?: string;
  /** Offered on the last turn when it failed or was stopped. */
  onRetry?: () => void;
}) {
  const t = useT();
  const Icon = status === 'completed' ? CircleCheck : status === 'plan_ready' ? ListChecks : status === 'cancelled' ? CircleStop : CircleX;
  const tone = status === 'completed' ? 'text-success' : status === 'plan_ready' ? 'text-plan' : status === 'cancelled' ? 'text-faint' : 'text-danger';
  const parts = [t(`thread.turn.${status}`)];
  if (durationMs !== null) parts.push(formatDuration(durationMs));
  if (tokens > 0) parts.push(t('thread.tokens', { count: formatTokens(tokens) }));
  return (
    <div className="space-y-2" data-testid="turn-footer" data-status={status}>
      <div className="flex items-center gap-1.5 text-xs text-faint">
        <Icon size={13} className={tone} />
        <span>{parts.join(' · ')}</span>
        {onRetry && (
          <button
            type="button"
            data-testid="turn-retry"
            onClick={onRetry}
            className="ml-1 inline-flex items-center gap-1 rounded-md px-1.5 py-0.5 text-muted hover:bg-hover hover:text-fg"
          >
            <RotateCw size={12} />
            {t('thread.retry')}
          </button>
        )}
        {files > 0 && view && (
          <span className="ml-1 flex items-center gap-0.5" data-testid="turn-changes">
            <button
              type="button"
              title={t('review.view')}
              data-testid="turn-view-changes"
              onClick={() => {
                useUi.setState({ changeSource: 'session' });
                openDrawer('changes');
              }}
              className="inline-flex items-center gap-1 rounded-md px-1.5 py-0.5 text-muted hover:bg-hover hover:text-fg"
            >
              <FileDiff size={13} />
              {t('review.files', { count: files })}
            </button>
            {turnId && <ReviewMenu view={view} scope={turnId} />}
          </span>
        )}
      </div>
      {error && status !== 'cancelled' && (
        <div className="selectable rounded-lg border border-danger/30 bg-danger-soft px-3 py-2 text-[13px] text-danger">{error}</div>
      )}
      {status === 'plan_ready' && last && (
        <button
          type="button"
          data-testid="approve-plan"
          onClick={() => void approvePlan()}
          className="inline-flex items-center gap-1.5 rounded-lg bg-plan px-3 py-1.5 text-[13px] font-medium text-white hover:opacity-90"
        >
          <Play size={13} />
          {t('thread.approvePlan')}
        </button>
      )}
    </div>
  );
}
