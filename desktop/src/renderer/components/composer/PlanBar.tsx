import { ChevronDown, Circle, CircleCheck, CircleDot, ListTodo } from 'lucide-react';
import { useState } from 'react';
import type { PlanEntry } from '../../../shared/protocol';
import { useT } from '../../state/hooks';

/** Progress of the agent's checklist, above the composer. */
export function PlanBar({ entries }: { entries: PlanEntry[] }) {
  const t = useT();
  const [open, setOpen] = useState(false);
  if (entries.length === 0) return null;
  const done = entries.filter((entry) => entry.status === 'completed').length;
  const current = entries.find((entry) => entry.status === 'in_progress');
  const percent = Math.round((done / entries.length) * 100);
  return (
    <div className="mb-2 overflow-hidden rounded-xl border border-line bg-elevated" data-testid="plan-bar">
      <button type="button" onClick={() => setOpen(!open)} className="flex w-full items-center gap-2 px-3 py-1.5 text-left text-[12.5px]">
        <ListTodo size={14} className="shrink-0 text-muted" />
        <span className="font-medium">{t('plan.title')}</span>
        <span className="text-faint">{t('plan.progress', { done, total: entries.length })}</span>
        <span className="min-w-0 flex-1 truncate text-muted">
          {current ? t('plan.current', { task: current.content }) : done === entries.length ? t('plan.done') : ''}
        </span>
        <span className="h-1 w-20 shrink-0 overflow-hidden rounded-full bg-subtle">
          <span className="block h-full rounded-full bg-accent transition-all" style={{ width: `${percent}%` }} />
        </span>
        <ChevronDown size={13} className={`shrink-0 text-faint transition-transform ${open ? 'rotate-180' : ''}`} />
      </button>
      {open && (
        <ul className="space-y-1 border-t border-line px-3 py-2 text-[13px]">
          {entries.map((entry, index) => (
            <li key={index} className="flex items-start gap-2">
              {entry.status === 'completed' ? (
                <CircleCheck size={14} className="mt-0.5 shrink-0 text-success" />
              ) : entry.status === 'in_progress' ? (
                <CircleDot size={14} className="mt-0.5 shrink-0 text-accent" />
              ) : (
                <Circle size={14} className="mt-0.5 shrink-0 text-faint" />
              )}
              <span className={entry.status === 'completed' ? 'text-muted line-through' : ''}>{entry.content}</span>
            </li>
          ))}
        </ul>
      )}
    </div>
  );
}
