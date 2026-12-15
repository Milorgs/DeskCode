import { ChevronDown, Hand, ListChecks, PencilLine, Zap } from 'lucide-react';
import { useState, type ComponentType } from 'react';
import type { Mode } from '../../../shared/protocol';
import { useT } from '../../state/hooks';
import { MenuItem, Popover } from '../common/Popover';

export const MODE_STYLE: Record<Mode, { icon: ComponentType<{ size?: number; className?: string }>; tone: string }> = {
  ask: { icon: Hand, tone: 'text-muted bg-subtle' },
  edit: { icon: PencilLine, tone: 'text-accent bg-accent-soft' },
  plan: { icon: ListChecks, tone: 'text-plan bg-plan-soft' },
  full: { icon: Zap, tone: 'text-warning bg-warning-soft' },
};

/** Shift+Tab cycles through these; full auto is only chosen from the menu. */
export const MODE_CYCLE: Mode[] = ['ask', 'edit', 'plan'];

export function ModeMenu({ mode, onChange }: { mode: Mode; onChange: (mode: Mode) => void }) {
  const t = useT();
  const [open, setOpen] = useState(false);
  const style = MODE_STYLE[mode];
  const Icon = style.icon;
  return (
    <div className="relative shrink-0" data-tour="mode">
      <button
        type="button"
        data-testid="mode-pill"
        data-mode={mode}
        title={`${t(`mode.${mode}.hint`)} · ${t('mode.cycle')}`}
        onClick={() => setOpen(!open)}
        className={`inline-flex h-7 items-center gap-1.5 rounded-full px-2.5 text-[12.5px] font-medium whitespace-nowrap ${style.tone}`}
      >
        <Icon size={13} />
        {t(`mode.${mode}`)}
        <ChevronDown size={12} className="opacity-60" />
      </button>
      <Popover open={open} onClose={() => setOpen(false)} className="w-72">
        {(['ask', 'edit', 'plan', 'full'] as Mode[]).map((item) => {
          const ItemIcon = MODE_STYLE[item].icon;
          return (
            <MenuItem
              key={item}
              testId={`mode-${item}`}
              icon={<ItemIcon size={14} />}
              label={t(`mode.${item}`)}
              hint={t(`mode.${item}.hint`)}
              active={item === mode}
              onSelect={() => {
                setOpen(false);
                onChange(item);
              }}
            />
          );
        })}
      </Popover>
    </div>
  );
}
