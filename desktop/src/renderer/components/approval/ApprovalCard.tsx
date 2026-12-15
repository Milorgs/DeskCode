import { FilePen, Globe, Monitor, ShieldExclamationPoint, SquareTerminal } from 'lucide-react';
import { useEffect, useRef, useState } from 'react';
import type { PermissionRequest } from '../../../shared/protocol';
import { looksLikeDiff, parsePreviewDiff } from '../../lib/diff';
import { editableFocused, modalOpen } from '../../lib/dom';
import { useT } from '../../state/hooks';
import { approve, useStore } from '../../state/store';
import { MemberAvatar } from '../members/MemberAvatar';
import { DiffView } from '../thread/DiffView';

/** A text field other than the (empty) composer has the keyboard. */
function otherFieldFocused(): boolean {
  return editableFocused() && (document.activeElement as HTMLElement).dataset.testid !== 'composer-input';
}

/** Inline approval: Y allows, A always allows, Esc rejects; a reason can go with a rejection. */
export function ApprovalCard({ request, sessionId }: { request: PermissionRequest; sessionId: string }) {
  const t = useT();
  const busy = useStore((state) => state.busy[sessionId] === 'approve');
  const composerEmpty = useStore((state) => !(state.composer[sessionId] ?? '').trim());
  const [feedback, setFeedback] = useState('');
  const card = useRef<HTMLDivElement>(null);
  const always = request.options?.find((option) => option.kind === 'allow_always');
  const risk = request.risk || 'other';
  const Icon = risk === 'execute' ? SquareTerminal : risk === 'edit' ? FilePen : risk === 'network' ? Globe : risk === 'desktop' ? Monitor : ShieldExclamationPoint;
  const preview = request.preview || request.description || '';
  const compact = risk === 'edit' ? parsePreviewDiff(preview) : null;
  const unified = risk === 'edit' && !compact && looksLikeDiff(preview);

  // Take the keyboard unless something is being typed.
  useEffect(() => {
    if (composerEmpty && !otherFieldFocused()) card.current?.focus();
  }, [request.request_id, composerEmpty]);

  useEffect(() => {
    const onKey = (event: KeyboardEvent) => {
      if (busy || event.ctrlKey || event.metaKey || event.altKey || event.isComposing || modalOpen()) return;
      const typing = editableFocused();
      if (event.key === 'Escape' && (!typing || document.activeElement === card.current?.querySelector('input'))) {
        event.preventDefault();
        void approve('reject', feedback.trim() || undefined);
        return;
      }
      if (typing) return;
      const key = event.key.toLowerCase();
      if (key === 'y') {
        event.preventDefault();
        void approve('allow');
      } else if (key === 'a' && always) {
        event.preventDefault();
        void approve(always.optionId);
      }
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
  }, [busy, always, feedback]);

  const title = t(`approval.title.${risk}`);
  const alwaysLabel = risk === 'execute' ? t('approval.allowAlwaysShell') : risk === 'edit' ? t('approval.allowAlwaysEdit') : t('approval.allowAlways');

  return (
    <div
      ref={card}
      tabIndex={-1}
      data-testid="approval"
      className="fade-in overflow-hidden rounded-xl border border-warning/40 bg-elevated shadow-card outline-none"
    >
      <div className="flex items-center gap-2 border-b border-line bg-warning-soft px-3.5 py-2 text-[13px]">
        <Icon size={15} className="text-warning" />
        <span className="font-medium">{title}</span>
        {request.title && request.title !== title && <span className="min-w-0 truncate text-muted">· {request.title}</span>}
        {request.author && (
          <span className="ml-auto flex shrink-0 items-center gap-1.5 text-xs text-muted" data-testid="approval-author">
            <MemberAvatar id={request.author} name={request.author_name || request.author} size={16} />
            {t('approval.byMember', { name: request.author_name || request.author })}
          </span>
        )}
      </div>
      <div className="space-y-3 px-3.5 py-3">
        {compact && compact.summary && <div className="selectable text-[13px] font-medium">{compact.summary}</div>}
        {preview &&
          (compact ? (
            <DiffView hunks={compact.hunks} className="max-h-80 overflow-y-auto" />
          ) : unified ? (
            <DiffView unified={preview} className="max-h-80 overflow-y-auto" />
          ) : (
            <pre className="selectable max-h-64 overflow-auto rounded-lg border border-line bg-subtle px-3 py-2 font-mono text-[12.5px] leading-[1.55] whitespace-pre-wrap">
              {preview}
            </pre>
          ))}
        <div className="flex flex-wrap items-center gap-2">
          <button
            type="button"
            data-testid="approve-allow"
            disabled={busy}
            onClick={() => void approve('allow')}
            className="rounded-lg bg-accent px-3 py-1.5 text-[13px] font-medium text-accent-fg hover:opacity-90 disabled:opacity-50"
          >
            {t('approval.allow')} <kbd className="ml-1 font-sans text-[11px] opacity-70">Y</kbd>
          </button>
          {always && (
            <button
              type="button"
              data-testid="approve-always"
              disabled={busy}
              onClick={() => void approve(always.optionId)}
              className="rounded-lg border border-line-strong px-3 py-1.5 text-[13px] hover:bg-hover disabled:opacity-50"
            >
              {alwaysLabel} <kbd className="ml-1 font-sans text-[11px] text-faint">A</kbd>
            </button>
          )}
          <button
            type="button"
            data-testid="approve-reject"
            disabled={busy}
            onClick={() => void approve('reject', feedback.trim() || undefined)}
            className="rounded-lg px-3 py-1.5 text-[13px] text-muted hover:bg-hover hover:text-fg disabled:opacity-50"
          >
            {t('approval.reject')} <kbd className="ml-1 font-sans text-[11px] text-faint">Esc</kbd>
          </button>
        </div>
        <form
          className="flex items-center gap-2"
          onSubmit={(event) => {
            event.preventDefault();
            if (feedback.trim()) void approve('reject', feedback.trim());
          }}
        >
          <input
            data-testid="approve-feedback"
            value={feedback}
            maxLength={4096}
            onChange={(event) => setFeedback(event.target.value)}
            placeholder={t('approval.feedback')}
            className="min-w-0 flex-1 rounded-lg border border-line bg-bg px-3 py-1.5 text-[13px] outline-none placeholder:text-faint focus:border-accent"
          />
          {feedback.trim() && (
            <button type="submit" disabled={busy} className="rounded-lg border border-line-strong px-3 py-1.5 text-[13px] hover:bg-hover">
              {t('approval.sendFeedback')}
            </button>
          )}
        </form>
      </div>
    </div>
  );
}
