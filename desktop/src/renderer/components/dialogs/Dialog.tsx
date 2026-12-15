import { X } from 'lucide-react';
import { useEffect, type ReactNode } from 'react';
import { useT } from '../../state/hooks';
import { IconButton } from '../common/IconButton';

/** A modal dialog: Esc or a click outside closes it. */
export function Dialog({
  title,
  onClose,
  children,
  footer,
  width = 'max-w-md',
  testId,
}: {
  title: ReactNode;
  onClose: () => void;
  children: ReactNode;
  footer?: ReactNode;
  width?: string;
  testId?: string;
}) {
  const t = useT();
  useEffect(() => {
    const onKey = (event: KeyboardEvent) => {
      if (event.key !== 'Escape' || event.isComposing) return;
      event.preventDefault();
      event.stopImmediatePropagation();
      onClose();
    };
    window.addEventListener('keydown', onKey, true);
    return () => window.removeEventListener('keydown', onKey, true);
  }, [onClose]);
  return (
    <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/30 p-6" onMouseDown={onClose} data-testid={testId}>
      <div
        role="dialog"
        aria-modal="true"
        className={`fade-in flex max-h-full w-full ${width} flex-col rounded-2xl border border-line bg-elevated shadow-card`}
        onMouseDown={(event) => event.stopPropagation()}
      >
        <div className="flex shrink-0 items-center justify-between border-b border-line px-5 py-3">
          <h2 className="text-[15px] font-semibold">{title}</h2>
          <IconButton label={t('common.close')} onClick={onClose}>
            <X size={16} />
          </IconButton>
        </div>
        <div className="min-h-0 overflow-y-auto">{children}</div>
        {footer && <div className="flex shrink-0 justify-end gap-2 border-t border-line px-5 py-3">{footer}</div>}
      </div>
    </div>
  );
}

export function DialogButton({
  children,
  onClick,
  primary,
  danger,
  disabled,
  autoFocus,
  testId,
}: {
  children: ReactNode;
  onClick: () => void;
  primary?: boolean;
  danger?: boolean;
  disabled?: boolean;
  autoFocus?: boolean;
  testId?: string;
}) {
  const style = danger
    ? 'bg-danger font-medium text-white hover:opacity-90'
    : primary
      ? 'bg-accent font-medium text-accent-fg hover:opacity-90'
      : 'text-muted hover:bg-hover';
  return (
    <button
      type="button"
      data-testid={testId}
      autoFocus={autoFocus}
      disabled={disabled}
      onClick={onClick}
      className={`rounded-lg px-3 py-1.5 text-[13px] disabled:opacity-50 ${style}`}
    >
      {children}
    </button>
  );
}
