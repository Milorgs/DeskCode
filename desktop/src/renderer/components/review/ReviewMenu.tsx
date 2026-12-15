import { Cpu, ScanSearch } from 'lucide-react';
import { useState, type ReactNode } from 'react';
import type { SessionView } from '../../state/events';
import { useT } from '../../state/hooks';
import { requestReview, useStore } from '../../state/store';
import { MenuItem, Popover } from '../common/Popover';
import { Switch } from '../common/Switch';
import { MemberAvatar } from '../members/MemberAvatar';

/**
 * "Get a review": a member, or any configured model, looks at changes and
 * gives a verdict. scope is a turn, "session" or "git".
 */
export function ReviewMenu({
  view,
  scope,
  placement = 'top-start',
  className = 'inline-flex items-center gap-1 rounded-md px-1.5 py-0.5 text-xs text-muted hover:bg-hover hover:text-fg',
  children,
}: {
  view: SessionView;
  scope: string;
  placement?: 'top-start' | 'top-end' | 'bottom-start' | 'bottom-end';
  className?: string;
  children?: ReactNode;
}) {
  const t = useT();
  const providers = useStore((state) => state.providers?.providers ?? []);
  const [open, setOpen] = useState(false);
  const [always, setAlways] = useState(false);
  const members = view.summary.members ?? [];
  const busy = view.running.length > 0 || view.summary.running || view.closed;
  // Another model than the one that wrote the changes comes first.
  const models = [...providers].sort((a, b) => Number(a.name === view.summary.profile) - Number(b.name === view.summary.profile));
  const start = (by: Parameters<typeof requestReview>[1]) => {
    setOpen(false);
    void requestReview(scope, by);
  };
  return (
    <span className="relative inline-flex">
      <button type="button" disabled={busy} data-testid="review-ask" onClick={() => setOpen(!open)} className={`${className} disabled:opacity-40`}>
        {children ?? (
          <>
            <ScanSearch size={13} />
            {t('review.ask')}
          </>
        )}
      </button>
      <Popover open={open} onClose={() => setOpen(false)} placement={placement} className="w-64">
        {members.length > 0 && (
          <>
            <div className="px-2.5 pt-1 pb-1 text-[11px] text-faint">{t('review.members')}</div>
            {members.map((member) => (
              <MenuItem
                key={member.id}
                icon={<MemberAvatar id={member.id} name={member.name} size={18} />}
                label={member.name}
                hint={providers.find((provider) => provider.name === member.profile)?.model ?? member.profile}
                testId="review-member"
                onSelect={() => start({ member: member.id })}
              />
            ))}
            <div className="my-1 h-px bg-line" />
          </>
        )}
        <div className="px-2.5 pt-1 pb-1 text-[11px] text-faint">{t('review.models')}</div>
        <div className="max-h-56 overflow-y-auto">
          {models.map((provider) => (
            <MenuItem key={provider.name} icon={<Cpu size={14} />} label={provider.model} hint={provider.name} testId="review-model" onSelect={() => start({ profile: provider.name, always })} />
          ))}
        </div>
        <div className="my-1 h-px bg-line" />
        <div className="flex items-center gap-2 px-2.5 py-1.5 text-[12.5px]">
          <span className="min-w-0 flex-1 text-muted">{t('review.always')}</span>
          <Switch checked={always} onChange={setAlways} label={t('review.always')} testId="review-always" />
        </div>
      </Popover>
    </span>
  );
}
