import { Sparkles } from 'lucide-react';
import { useT } from '../state/hooks';
import { toast } from '../state/store';
import { ProviderForm } from './settings/ProviderForm';

/** First run without any model: set one up right here, no terminal needed. */
export function Onboarding() {
  const t = useT();
  return (
    <div className="flex min-w-0 flex-1 justify-center overflow-y-auto px-6 py-10" data-testid="onboarding">
      <div className="w-full max-w-lg">
        <div className="mb-1.5 flex items-center gap-2 text-xl font-semibold">
          <Sparkles size={20} className="text-accent" />
          {t('onboarding.title')}
        </div>
        <p className="mb-5 text-[13px] text-muted">{t('onboarding.body')}</p>
        <div className="rounded-2xl border border-line bg-elevated p-5 shadow-card">
          <ProviderForm makeActive submitLabel={t('onboarding.start')} onSaved={(provider) => toast('info', t('models.saved', { name: provider.name }))} />
        </div>
        <p className="mt-3 text-xs text-faint">{t('onboarding.shared')}</p>
      </div>
    </div>
  );
}
