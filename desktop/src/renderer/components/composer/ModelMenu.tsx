import { Check, ChevronDown, Cpu } from 'lucide-react';
import { useState } from 'react';
import { useT } from '../../state/hooks';
import { openSettings, setModel, useStore } from '../../state/store';
import { Popover } from '../common/Popover';

export function ModelMenu({ profile, model, disabled }: { profile: string; model: string; disabled?: boolean }) {
  const t = useT();
  const providers = useStore((state) => state.providers);
  const [open, setOpen] = useState(false);
  const list = providers?.providers ?? [];
  const current = list.find((item) => item.name === profile);
  const label = model || current?.model || profile || '—';
  return (
    <div className="relative min-w-0">
      <button
        type="button"
        data-testid="model-menu"
        disabled={disabled}
        title={t('model.title')}
        onClick={() => setOpen(!open)}
        className="inline-flex h-7 max-w-full items-center gap-1.5 rounded-full px-2.5 text-[12.5px] text-muted hover:bg-hover hover:text-fg disabled:hover:bg-transparent"
      >
        <Cpu size={13} className="shrink-0" />
        <span className="max-w-44 truncate">{label}</span>
        {list.length > 0 && <ChevronDown size={12} className="shrink-0 opacity-60" />}
      </button>
      <Popover open={open} onClose={() => setOpen(false)} className="w-80">
        <div className="px-2.5 pt-1 pb-1.5 text-[11px] text-faint">{t('model.continue')}</div>
        {list.length === 0 && <div className="px-2.5 py-1.5 text-[13px] text-muted">{t('model.none')}</div>}
        {list.map((item) => (
          <button
            key={item.name}
            type="button"
            role="menuitem"
            onClick={() => {
              setOpen(false);
              if (item.name !== profile) void setModel(item.name);
            }}
            className={`flex w-full items-center gap-2.5 rounded-lg px-2.5 py-1.5 text-left hover:bg-hover ${item.name === profile ? 'bg-subtle' : ''}`}
          >
            <span className="min-w-0 flex-1">
              <span className="block truncate text-[13px]">{item.model || item.name}</span>
              <span className="block truncate text-xs text-muted">
                {item.name} · {item.host}
                {item.reasoning_effort ? ` · ${item.reasoning_effort}` : ''}
              </span>
            </span>
            {item.name === profile && <Check size={14} className="shrink-0 text-accent" />}
          </button>
        ))}
        <div className="my-1 border-t border-line" />
        <button
          type="button"
          role="menuitem"
          data-testid="manage-models"
          onClick={() => {
            setOpen(false);
            openSettings('models');
          }}
          className="flex w-full items-center rounded-lg px-2.5 py-1.5 text-left text-[13px] text-muted hover:bg-hover hover:text-fg"
        >
          {t('models.manage')}
        </button>
      </Popover>
    </div>
  );
}
