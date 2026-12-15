import { CircleX, RotateCcw, Settings } from 'lucide-react';
import { useT } from '../state/hooks';
import { useStore } from '../state/store';
import { Spinner } from './common/Spinner';

/** Shown instead of the workspace while desk serve is starting or failed. */
export function DaemonScreen() {
  const t = useT();
  const daemon = useStore((state) => state.daemon);
  if (daemon.state !== 'error') {
    return (
      <div className="flex flex-1 items-center justify-center text-muted" data-testid="daemon-starting">
        <Spinner size={18} className="mr-2" />
        {daemon.mode === 'external' ? t('daemon.connecting') : t('daemon.starting')}
      </div>
    );
  }
  const reason = daemon.reason ?? 'unreachable';
  return (
    <div className="flex flex-1 items-center justify-center p-8" data-testid="daemon-error">
      <div className="w-full max-w-lg rounded-2xl border border-line bg-elevated p-6 shadow-card">
        <div className="flex items-center gap-2 text-[15px] font-semibold">
          <CircleX size={18} className="text-danger" />
          {t('daemon.error.title')}
        </div>
        <p className="selectable mt-3 text-[13.5px] text-muted">{t(`daemon.error.${reason}`, { error: daemon.error ?? '' })}</p>
        {daemon.log && daemon.log.length > 0 && (
          <details className="mt-3">
            <summary className="cursor-default text-xs text-faint">{t('daemon.log')}</summary>
            <pre className="selectable mt-2 max-h-48 overflow-auto rounded-lg bg-subtle p-2 font-mono text-[11.5px] whitespace-pre-wrap">{daemon.log.join('\n')}</pre>
          </details>
        )}
        <div className="mt-5 flex gap-2">
          <button
            type="button"
            onClick={() => void window.desk.restartDaemon()}
            className="inline-flex items-center gap-1.5 rounded-lg bg-accent px-3 py-1.5 text-[13px] font-medium text-accent-fg hover:opacity-90"
          >
            <RotateCcw size={14} />
            {t('common.retry')}
          </button>
          <button
            type="button"
            onClick={() => useStore.setState({ settingsOpen: true, settingsTab: 'general' })}
            className="inline-flex items-center gap-1.5 rounded-lg border border-line-strong px-3 py-1.5 text-[13px] hover:bg-hover"
          >
            <Settings size={14} />
            {t('daemon.openSettings')}
          </button>
        </div>
      </div>
    </div>
  );
}
