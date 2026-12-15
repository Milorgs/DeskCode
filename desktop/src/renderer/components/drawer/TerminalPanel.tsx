import { Eraser, Power, RotateCcw, SquareTerminal } from 'lucide-react';
import { useEffect, useRef } from 'react';
import { basename, tildePath } from '../../lib/format';
import { attach, clear, focus, kill, restart } from '../../lib/terminals';
import { useT } from '../../state/hooks';
import { useStore } from '../../state/store';
import { useUi } from '../../state/ui';
import { IconButton } from '../common/IconButton';
import { Spinner } from '../common/Spinner';

const ERRORS: Record<string, 'terminal.unavailable' | 'terminal.tooMany' | 'terminal.noDirectory'> = {
  pty_unavailable: 'terminal.unavailable',
  too_many_terminals: 'terminal.tooMany',
  no_directory: 'terminal.noDirectory',
};

export function TerminalPanel({ workspace }: { workspace: string }) {
  const t = useT();
  const home = useStore((state) => state.platform?.home ?? '');
  const status = useUi((state) => (workspace ? state.terminals[workspace] : undefined));
  const host = useRef<HTMLDivElement>(null);

  useEffect(() => {
    if (!workspace || !host.current) return;
    const detach = attach(workspace, host.current);
    focus(workspace);
    return detach;
  }, [workspace]);

  if (!workspace) return <div className="p-6 text-center text-[13px] text-muted">{t('terminal.noWorkspace')}</div>;

  const running = status?.state === 'running';
  const error = status?.state === 'error' ? status.error ?? '' : '';
  return (
    <div className="flex h-full flex-col" data-testid="terminal-panel" data-state={status?.state ?? 'starting'}>
      <div className="flex shrink-0 items-center gap-2 px-3 py-2 text-xs text-muted">
        <SquareTerminal size={14} className="shrink-0" />
        <span className="shrink-0 font-medium text-fg">{status?.shell ? basename(status.shell) : t('drawer.terminal')}</span>
        <span className="min-w-0 truncate" title={workspace}>
          {tildePath(workspace, home)}
        </span>
        {status?.state === 'starting' && <Spinner size={12} />}
        <div className="flex-1" />
        <IconButton label={t('terminal.clear')} onClick={() => clear(workspace)} disabled={!running}>
          <Eraser size={14} />
        </IconButton>
        <IconButton label={t('terminal.restart')} data-testid="terminal-restart" onClick={() => restart(workspace)}>
          <RotateCcw size={14} />
        </IconButton>
        <IconButton label={t('terminal.kill')} data-testid="terminal-kill" onClick={() => kill(workspace)} disabled={!running}>
          <Power size={14} />
        </IconButton>
      </div>
      <div className="relative min-h-0 flex-1 border-t border-line bg-bg" onMouseDown={() => requestAnimationFrame(() => focus(workspace))}>
        <div ref={host} className="absolute inset-0" data-testid="terminal" />
        {error && (
          <div className="absolute inset-0 flex items-center justify-center bg-bg/95 p-6" data-testid="terminal-error">
            <div className="max-w-sm space-y-2 text-center text-[13px]">
              <div className="font-medium">{t('terminal.failed')}</div>
              <div className="selectable text-muted">{ERRORS[error] ? t(ERRORS[error]) : error}</div>
              <button
                type="button"
                onClick={() => restart(workspace)}
                className="rounded-lg border border-line px-3 py-1 text-[12.5px] hover:bg-hover"
              >
                {t('common.retry')}
              </button>
            </div>
          </div>
        )}
        {status?.state === 'exited' && (
          <div className="absolute right-3 bottom-3">
            <button
              type="button"
              data-testid="terminal-start"
              onClick={() => restart(workspace)}
              className="rounded-lg bg-accent px-3 py-1.5 text-[12.5px] font-medium text-accent-fg shadow-card hover:opacity-90"
            >
              {t('terminal.restart')}
            </button>
          </div>
        )}
      </div>
    </div>
  );
}
