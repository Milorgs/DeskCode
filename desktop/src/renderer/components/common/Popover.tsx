import { useEffect, useRef, type ReactNode } from 'react';

/** A floating panel anchored to its parent (which must be position: relative). */
export function Popover({
  open,
  onClose,
  children,
  placement = 'top-start',
  className = '',
}: {
  open: boolean;
  onClose: () => void;
  children: ReactNode;
  placement?: 'top-start' | 'top-end' | 'bottom-start' | 'bottom-end';
  className?: string;
}) {
  const ref = useRef<HTMLDivElement>(null);
  useEffect(() => {
    if (!open) return;
    const down = (event: MouseEvent) => {
      const parent = ref.current?.parentElement;
      if (parent && !parent.contains(event.target as Node)) onClose();
    };
    const key = (event: KeyboardEvent) => {
      if (event.key === 'Escape') {
        event.stopPropagation();
        onClose();
      }
    };
    window.addEventListener('mousedown', down);
    window.addEventListener('keydown', key, true);
    return () => {
      window.removeEventListener('mousedown', down);
      window.removeEventListener('keydown', key, true);
    };
  }, [open, onClose]);
  if (!open) return null;
  const position = {
    'top-start': 'bottom-full left-0 mb-1.5',
    'top-end': 'bottom-full right-0 mb-1.5',
    'bottom-start': 'top-full left-0 mt-1.5',
    'bottom-end': 'top-full right-0 mt-1.5',
  }[placement];
  return (
    <div
      ref={ref}
      className={`fade-in absolute z-40 min-w-48 rounded-xl border border-line bg-elevated p-1 shadow-card ${position} ${className}`}
      role="menu"
    >
      {children}
    </div>
  );
}

export function MenuItem({
  icon,
  label,
  hint,
  keys,
  active,
  danger,
  onSelect,
  testId,
}: {
  icon?: ReactNode;
  label: ReactNode;
  hint?: ReactNode;
  /** A keyboard shortcut, shown at the right. */
  keys?: string;
  active?: boolean;
  danger?: boolean;
  onSelect: () => void;
  testId?: string;
}) {
  return (
    <button
      type="button"
      role="menuitem"
      data-testid={testId}
      onClick={onSelect}
      className={`flex w-full items-start gap-2.5 rounded-lg px-2.5 py-1.5 text-left text-[13px] hover:bg-hover ${
        active ? 'bg-subtle' : ''
      } ${danger ? 'text-danger' : 'text-fg'}`}
    >
      {icon && <span className="mt-0.5 shrink-0 text-muted">{icon}</span>}
      <span className="min-w-0 flex-1">
        <span className="block truncate">{label}</span>
        {hint && <span className="block text-xs text-muted">{hint}</span>}
      </span>
      {keys && <kbd className="mt-px shrink-0 font-sans text-[11px] text-faint">{keys}</kbd>}
    </button>
  );
}
