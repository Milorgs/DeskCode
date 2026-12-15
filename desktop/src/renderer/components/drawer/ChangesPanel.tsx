import { Columns2, FileDiff, GitBranch, RefreshCw, Rows2 } from 'lucide-react';
import { useEffect, useState } from 'react';
import { basename, dirname } from '../../lib/format';
import { changeRevision, gitState, type FileState } from '../../state/changes';
import type { SessionView } from '../../state/events';
import { useT } from '../../state/hooks';
import { errorText } from '../../state/store';
import { useUi, type ChangeSource } from '../../state/ui';
import { ReviewMenu } from '../review/ReviewMenu';
import { IconButton } from '../common/IconButton';
import { Spinner } from '../common/Spinner';
import { DiffView } from '../thread/DiffView';

interface Row {
  path: string;
  state: FileState;
  added?: number;
  removed?: number;
  binary?: boolean;
  from?: string;
}

interface Listing {
  rows: Row[];
  branch?: string;
  /** Why there is nothing to list (not a repository, git refused, a failed call). */
  note?: string;
}

interface Diff {
  path: string;
  unified?: string;
  staged?: string;
  binary?: boolean;
  truncated?: boolean;
  error?: string;
}

const STATE_STYLE: Record<FileState, { letter: string; className: string }> = {
  added: { letter: 'A', className: 'text-diff-add' },
  untracked: { letter: 'U', className: 'text-diff-add' },
  modified: { letter: 'M', className: 'text-warning' },
  deleted: { letter: 'D', className: 'text-diff-del' },
  renamed: { letter: 'R', className: 'text-accent' },
  conflict: { letter: '!', className: 'text-danger' },
};

async function loadListing(view: SessionView, source: ChangeSource): Promise<Listing> {
  if (source === 'session') {
    const result = await window.desk.changes(view.id);
    if (!result.ok) return { rows: [], note: errorText(result) };
    return {
      rows: result.data.files
        .filter((file) => file.status !== 'unchanged')
        .map((file) => ({ path: file.path, state: file.status as FileState, added: file.added, removed: file.removed, binary: file.binary })),
    };
  }
  const result = await window.desk.git(view.id);
  if (!result.ok) return { rows: [], note: errorText(result) };
  if (!result.data.available) return { rows: [], note: result.data.reason ?? '' };
  return {
    branch: result.data.branch,
    rows: (result.data.files ?? []).map((file) => ({ path: file.path, state: gitState(file), added: file.added, removed: file.removed, from: file.from })),
  };
}

async function loadDiff(view: SessionView, source: ChangeSource, path: string): Promise<Diff> {
  if (source === 'session') {
    const result = await window.desk.changes(view.id, path);
    if (!result.ok) return { path, error: errorText(result) };
    const file = result.data.files[0];
    return { path, unified: file?.diff ?? '', binary: file?.binary, truncated: file?.truncated };
  }
  const result = await window.desk.git(view.id, path);
  if (!result.ok) return { path, error: errorText(result) };
  if (result.data.error) return { path, error: result.data.error };
  return { path, unified: result.data.diff ?? '', staged: result.data.staged_diff ?? '' };
}

export function ChangesPanel({ view }: { view: SessionView | null }) {
  const t = useT();
  const source = useUi((state) => state.changeSource);
  const layout = useUi((state) => state.diffLayout);
  const revision = view ? changeRevision(view) : '';
  const [listing, setListing] = useState<Listing | null>(null);
  const [selected, setSelected] = useState<string | null>(null);
  const [diff, setDiff] = useState<Diff | null>(null);
  const [tick, setTick] = useState(0);
  const id = view?.id;

  useEffect(() => {
    setListing(null);
    setSelected(null);
    setDiff(null);
  }, [id, source]);

  useEffect(() => {
    if (!view) return;
    let cancelled = false;
    void loadListing(view, source).then((next) => {
      if (cancelled) return;
      setListing(next);
      setSelected((current) => (current && next.rows.some((row) => row.path === current) ? current : (next.rows[0]?.path ?? null)));
    });
    return () => {
      cancelled = true;
    };
    // The view object changes with every event; reload only when work finished.
  }, [id, source, revision, tick]);

  useEffect(() => {
    if (!view || !selected) {
      setDiff(null);
      return;
    }
    let cancelled = false;
    void loadDiff(view, source, selected).then((next) => {
      if (!cancelled) setDiff(next);
    });
    return () => {
      cancelled = true;
    };
  }, [id, source, selected, revision, tick]);

  if (!view) {
    return <div className="p-6 text-center text-[13px] text-muted">{t('changes.noSession')}</div>;
  }

  const rows = listing?.rows ?? [];
  const sourceButton = (value: ChangeSource, label: string) => (
    <button
      type="button"
      data-testid={`changes-source-${value}`}
      onClick={() => useUi.setState({ changeSource: value })}
      className={`rounded-md px-2.5 py-1 text-[12.5px] ${source === value ? 'bg-elevated font-medium text-fg shadow-card' : 'text-muted hover:text-fg'}`}
    >
      {label}
    </button>
  );

  return (
    <div className="flex h-full flex-col" data-testid="changes-panel">
      <div className="flex shrink-0 items-center gap-2 px-3 py-2">
        <div className="flex rounded-lg bg-subtle p-0.5">
          {sourceButton('session', t('changes.session'))}
          {sourceButton('git', t('changes.git'))}
        </div>
        {source === 'git' && listing?.branch && (
          <span className="flex min-w-0 items-center gap-1 text-xs text-muted" title={listing.branch}>
            <GitBranch size={12} className="shrink-0" />
            <span className="truncate">{listing.branch}</span>
          </span>
        )}
        <div className="flex-1" />
        {rows.length > 0 && <ReviewMenu view={view} scope={source} placement="bottom-end" />}
        <IconButton
          label={layout === 'split' ? t('changes.unified') : t('changes.split')}
          data-testid="diff-layout"
          onClick={() => useUi.setState({ diffLayout: layout === 'split' ? 'unified' : 'split' })}
        >
          {layout === 'split' ? <Rows2 size={15} /> : <Columns2 size={15} />}
        </IconButton>
        <IconButton label={t('changes.refresh')} onClick={() => setTick((value) => value + 1)}>
          <RefreshCw size={14} />
        </IconButton>
      </div>
      {listing === null ? (
        <div className="flex items-center justify-center gap-2 p-6 text-[13px] text-muted">
          <Spinner size={14} /> {t('common.loading')}
        </div>
      ) : rows.length === 0 ? (
        <div className="p-6 text-center text-[13px] text-muted" data-testid="changes-empty">
          {listing.note || (source === 'session' ? t('changes.empty') : t('changes.gitEmpty'))}
        </div>
      ) : (
        <>
          <ul className="max-h-[38%] shrink-0 overflow-y-auto border-y border-line py-1" data-testid="changes-list">
            {rows.map((row) => {
              const style = STATE_STYLE[row.state] ?? STATE_STYLE.modified;
              const dir = row.path.includes('/') ? dirname(row.path) : '';
              return (
                <li key={row.path}>
                  <button
                    type="button"
                    data-testid="change-row"
                    data-path={row.path}
                    onClick={() => setSelected(row.path)}
                    title={row.from ? `${row.from} → ${row.path}` : row.path}
                    className={`flex w-full items-center gap-2 px-3 py-1 text-left text-[13px] hover:bg-hover ${selected === row.path ? 'bg-subtle' : ''}`}
                  >
                    <span className={`w-3 shrink-0 text-center font-mono text-[11px] font-semibold ${style.className}`} title={t(`changes.state.${row.state}`)}>
                      {style.letter}
                    </span>
                    <span className="min-w-0 flex-1 truncate">
                      <span>{basename(row.path)}</span>
                      {dir && <span className="ml-1.5 text-xs text-faint">{dir}</span>}
                    </span>
                    {!row.binary && (row.added !== undefined || row.removed !== undefined) && (
                      <span className="shrink-0 font-mono text-[11.5px]">
                        <span className="text-diff-add">+{row.added ?? 0}</span> <span className="text-diff-del">−{row.removed ?? 0}</span>
                      </span>
                    )}
                  </button>
                </li>
              );
            })}
          </ul>
          <div className="min-h-0 flex-1 overflow-y-auto p-3" data-testid="changes-diff">
            {!diff ? (
              <div className="flex items-center gap-2 text-[13px] text-muted">
                <Spinner size={14} /> {t('common.loading')}
              </div>
            ) : (
              <DiffBody diff={diff} layout={layout} />
            )}
          </div>
        </>
      )}
    </div>
  );
}

function DiffBody({ diff, layout }: { diff: Diff; layout: 'unified' | 'split' }) {
  const t = useT();
  if (diff.error) return <div className="text-[13px] text-danger">{diff.error}</div>;
  if (diff.binary) return <div className="text-[13px] text-muted">{t('changes.binary')}</div>;
  const sections = [
    { key: 'staged', label: t('changes.staged'), text: diff.staged ?? '' },
    { key: 'unstaged', label: t('changes.unstaged'), text: diff.unified ?? '' },
  ].filter((section) => section.text.trim());
  if (sections.length === 0) return <div className="text-[13px] text-muted">{t('changes.noDiff')}</div>;
  const labelled = sections.length > 1 || (diff.staged ?? '').trim() !== '';
  return (
    <div className="space-y-3">
      <div className="flex items-center gap-1.5 text-xs text-muted">
        <FileDiff size={13} />
        <span className="selectable truncate font-mono">{diff.path}</span>
      </div>
      {sections.map((section) => (
        <div key={section.key} className="space-y-1.5">
          {labelled && <div className="text-xs font-medium text-muted">{section.label}</div>}
          <DiffView unified={section.text} layout={layout} />
        </div>
      ))}
      {diff.truncated && <div className="text-xs text-warning">{t('changes.truncated')}</div>}
    </div>
  );
}
