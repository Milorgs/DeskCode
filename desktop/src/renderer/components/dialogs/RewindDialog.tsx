import { RotateCcw } from 'lucide-react';
import { useEffect, useMemo, useState } from 'react';
import { relativePath } from '../../lib/format';
import { rewindChoices } from '../../state/changes';
import { useT } from '../../state/hooks';
import { rewind, useStore } from '../../state/store';
import { useUi } from '../../state/ui';
import { Dialog, DialogButton } from './Dialog';

/** Choose a prompt to rewind to: it and everything after it go, optionally with their file edits. */
export function RewindDialog() {
  const t = useT();
  const target = useUi((state) => state.rewind);
  const view = useStore((state) => (target ? state.sessions[target.session] : undefined));
  const items = view?.items;
  // Recomputed when the timeline changes, not on every usage update.
  const choices = useMemo(() => (view ? rewindChoices(view) : []), [items]);
  const [chosen, setChosen] = useState<string | null>(null);
  const [files, setFiles] = useState(true);
  const [busy, setBusy] = useState(false);

  useEffect(() => {
    if (!target) return;
    setChosen(target.turnId ?? null);
    setFiles(true);
    setBusy(false);
  }, [target]);

  if (!target || !view) return null;
  const close = () => useUi.setState({ rewind: null });
  const choice = choices.find((item) => item.turnId === chosen) ?? choices[0] ?? null;
  const idle = view.running.length === 0 && view.queue.length === 0 && !view.closed;
  const workspace = view.summary.workspace;

  const run = async () => {
    if (!choice || busy) return;
    setBusy(true);
    const ok = await rewind(view.id, choice.turnId, files && choice.files.length > 0);
    setBusy(false);
    if (ok) close();
  };

  return (
    <Dialog
      title={t('rewind.title')}
      onClose={close}
      width="max-w-lg"
      testId="rewind-dialog"
      footer={
        <>
          <DialogButton onClick={close}>{t('common.cancel')}</DialogButton>
          <DialogButton primary autoFocus testId="rewind-confirm" disabled={!choice || !idle || busy} onClick={() => void run()}>
            <span className="inline-flex items-center gap-1.5">
              <RotateCcw size={13} />
              {t('rewind.confirm')}
            </span>
          </DialogButton>
        </>
      }
    >
      <div className="space-y-3 px-5 py-4">
        {!idle && <p className="text-[13px] text-warning">{t('rewind.busy')}</p>}
        {choices.length === 0 ? (
          <p className="text-[13px] text-muted">{t('rewind.none')}</p>
        ) : (
          <>
            <p className="text-[13px] text-muted">{t('rewind.pick')}</p>
            <ul className="max-h-72 space-y-1.5 overflow-y-auto" data-testid="rewind-turns">
              {choices.map((item) => (
                <li key={item.turnId}>
                  <label
                    className={`flex cursor-pointer items-start gap-2.5 rounded-lg border px-3 py-2 ${
                      choice?.turnId === item.turnId ? 'border-accent bg-accent-soft' : 'border-line hover:bg-hover'
                    }`}
                  >
                    <input type="radio" name="rewind-turn" checked={choice?.turnId === item.turnId} onChange={() => setChosen(item.turnId)} className="mt-1" />
                    <span className="min-w-0 flex-1">
                      <span className="line-clamp-2 text-[13px] whitespace-pre-wrap break-words">{item.text}</span>
                      <span className="text-xs text-muted">
                        {t('rewind.turns', { count: item.turns })}
                        {item.files.length > 0 ? ` · ${t('rewind.fileCount', { count: item.files.length })}` : ''}
                      </span>
                    </span>
                  </label>
                </li>
              ))}
            </ul>
            <label className={`flex items-start gap-2 text-[13px] ${choice && choice.files.length > 0 ? '' : 'opacity-60'}`}>
              <input
                type="checkbox"
                data-testid="rewind-files"
                checked={files && !!choice && choice.files.length > 0}
                disabled={!choice || choice.files.length === 0}
                onChange={(event) => setFiles(event.target.checked)}
                className="mt-0.5"
              />
              <span className="min-w-0">
                {choice && choice.files.length > 0 ? t('rewind.restoreFiles') : t('rewind.noFiles')}
                {choice && choice.files.length > 0 && (
                  <span className="block truncate text-xs text-muted" title={choice.files.join('\n')}>
                    {choice.files.map((file) => relativePath(file, workspace)).join(t('thread.listSep'))}
                  </span>
                )}
              </span>
            </label>
            <p className="text-xs text-faint">{t('rewind.hint')}</p>
          </>
        )}
      </div>
    </Dialog>
  );
}
