import { Check, Copy } from 'lucide-react';
import { useState } from 'react';
import { useT } from '../../state/hooks';

export function CopyButton({ text, className = '', testId }: { text: string; className?: string; testId?: string }) {
  const t = useT();
  const [copied, setCopied] = useState(false);
  return (
    <button
      type="button"
      title={copied ? t('common.copied') : t('common.copy')}
      aria-label={t('common.copy')}
      data-testid={testId}
      className={`inline-flex items-center gap-1 rounded px-1.5 py-0.5 text-[11px] text-faint hover:bg-hover hover:text-fg ${className}`}
      onClick={() => {
        void window.desk.copyText(text).then(() => {
          setCopied(true);
          setTimeout(() => setCopied(false), 1500);
        });
      }}
    >
      {copied ? <Check size={12} /> : <Copy size={12} />}
      <span>{copied ? t('common.copied') : t('common.copy')}</span>
    </button>
  );
}
