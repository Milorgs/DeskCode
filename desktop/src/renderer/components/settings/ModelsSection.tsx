import { Pencil, Plus, Trash } from 'lucide-react';
import { useState } from 'react';
import type { Provider } from '../../../shared/protocol';
import { tildePath } from '../../lib/format';
import { useT } from '../../state/hooks';
import { deleteProvider, setActiveProvider, toast, useStore } from '../../state/store';
import { askConfirm } from '../../state/ui';
import { IconButton } from '../common/IconButton';
import { ProviderForm } from './ProviderForm';

type View = { kind: 'list' } | { kind: 'add' } | { kind: 'edit'; provider: Provider };

/** Saved model configurations: add, change, delete, choose the default. */
export function ModelsSection() {
  const t = useT();
  const providers = useStore((state) => state.providers);
  const platform = useStore((state) => state.platform);
  const [view, setView] = useState<View>({ kind: 'list' });

  if (view.kind !== 'list') {
    return (
      <ProviderForm
        editing={view.kind === 'edit' ? view.provider : null}
        onSaved={(provider) => {
          toast('info', t('models.saved', { name: provider.name }));
          setView({ kind: 'list' });
        }}
        onCancel={() => setView({ kind: 'list' })}
      />
    );
  }

  const list = providers?.providers ?? [];
  return (
    <div className="space-y-3" data-testid="models-section">
      {list.length === 0 ? (
        <p className="text-[13px] text-muted">{t('models.empty')}</p>
      ) : (
        <ul className="divide-y divide-line rounded-xl border border-line">
          {list.map((provider) => (
            <li key={provider.name} className="flex items-center gap-2 px-3 py-2.5" data-testid="model-row" data-name={provider.name}>
              <div className="min-w-0 flex-1">
                <div className="flex items-center gap-2 text-[13px] font-medium">
                  <span className="truncate">{provider.name}</span>
                  {provider.active && (
                    <span className="shrink-0 rounded-full bg-accent-soft px-1.5 text-[10.5px] leading-[18px] font-medium text-accent" data-testid="model-default">
                      {t('models.default')}
                    </span>
                  )}
                </div>
                <div className="truncate text-xs text-muted">
                  {provider.model || '—'} · {provider.host.replace(/^https?:\/\//, '')}
                </div>
              </div>
              {!provider.active && (
                <button
                  type="button"
                  onClick={() => void setActiveProvider(provider.name)}
                  className="shrink-0 rounded-md px-2 py-1 text-xs text-muted hover:bg-hover hover:text-fg"
                  data-testid="model-make-default"
                >
                  {t('models.makeDefault')}
                </button>
              )}
              <IconButton label={t('models.edit')} onClick={() => setView({ kind: 'edit', provider })} data-testid="model-edit">
                <Pencil size={14} />
              </IconButton>
              <IconButton
                label={t('models.delete')}
                data-testid="model-delete"
                onClick={() =>
                  askConfirm({
                    title: t('models.deleteTitle'),
                    body: t('models.deleteConfirm', { name: provider.name }),
                    confirm: t('models.delete'),
                    danger: true,
                    onConfirm: () => void deleteProvider(provider.name),
                  })
                }
              >
                <Trash size={14} />
              </IconButton>
            </li>
          ))}
        </ul>
      )}
      <div className="flex items-start justify-between gap-4">
        <p className="text-xs text-faint">{t('models.shared', { path: tildePath(platform?.configDir ?? '', platform?.home ?? '') })}</p>
        <button
          type="button"
          onClick={() => setView({ kind: 'add' })}
          className="inline-flex shrink-0 items-center gap-1 rounded-lg border border-line px-2.5 py-1.5 text-[12.5px] hover:bg-hover"
          data-testid="model-add"
        >
          <Plus size={13} />
          {t('models.add')}
        </button>
      </div>
    </div>
  );
}
