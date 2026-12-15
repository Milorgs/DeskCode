import { ChevronDown, Ellipsis, FileDown, FolderPlus, PanelLeft, Pencil, Plus, Search, Trash, X } from 'lucide-react';
import { useEffect, useState, type ReactNode } from 'react';
import { useShallow } from 'zustand/react/shallow';
import type { HistoryEntry } from '../../../shared/protocol';
import { basename, tildePath } from '../../lib/format';
import { NARROW, useWindowWidth } from '../../lib/media';
import { SHORTCUTS } from '../../lib/shortcuts';
import type { SessionView } from '../../state/events';
import { useT } from '../../state/hooks';
import {
  activeWorkspace,
  addWorkspace,
  closeSession,
  exportConversation,
  forgetConversation,
  knownWorkspaces,
  removeWorkspace,
  resumeConversation,
  selectSession,
  startDraft,
  useStore,
} from '../../state/store';
import { askConfirm, openPalette, toggleSidebar, useUi } from '../../state/ui';
import { IconButton } from '../common/IconButton';
import { Logo } from '../common/Logo';
import { MenuItem, Popover } from '../common/Popover';
import { Spinner } from '../common/Spinner';
import { AccountMenu } from './AccountMenu';

const HISTORY_SHOWN = 6;
/** Shared empty list: a new [] per render would make the store selector unstable. */
const NO_HISTORY: HistoryEntry[] = [];

const ROW = 'flex w-full min-w-0 items-center gap-2 rounded-lg py-[7px] pr-8 pl-2.5 text-left text-[13.5px] leading-5';

/** An action at the top of the sidebar: icon, label, and its key on hover. */
function NavItem({
  icon,
  label,
  keys,
  active,
  disabled,
  onClick,
  testId,
}: {
  icon: ReactNode;
  label: string;
  keys?: string;
  active?: boolean;
  disabled?: boolean;
  onClick: () => void;
  testId: string;
}) {
  return (
    <button
      type="button"
      data-testid={testId}
      disabled={disabled}
      onClick={onClick}
      className={`group/nav flex w-full items-center gap-2.5 rounded-lg px-2.5 py-[7px] text-left text-[13.5px] disabled:opacity-50 ${
        active ? 'bg-hover font-medium text-fg' : 'text-fg/85 hover:bg-hover hover:text-fg'
      }`}
    >
      <span className="flex w-4 shrink-0 justify-center text-muted">{icon}</span>
      <span className="min-w-0 flex-1 truncate">{label}</span>
      {keys && <kbd className="shrink-0 text-[11px] text-faint opacity-0 transition-opacity group-hover/nav:opacity-100">{keys}</kbd>}
    </button>
  );
}

/** The "···" of a row: shown on hover, and always on the selected row. */
function RowMenu({ shown, children }: { shown: boolean; children: (close: () => void) => ReactNode }) {
  const t = useT();
  const [open, setOpen] = useState(false);
  return (
    <div className="absolute top-1/2 right-1 -translate-y-1/2">
      <IconButton
        label={t('common.more')}
        data-testid="row-menu"
        className={`h-6 w-6 ${shown || open ? 'opacity-100' : 'opacity-0 group-hover/row:opacity-100 group-focus-within/row:opacity-100'}`}
        onClick={() => setOpen(!open)}
      >
        <Ellipsis size={15} />
      </IconButton>
      <Popover open={open} onClose={() => setOpen(false)} placement="bottom-end">
        {children(() => setOpen(false))}
      </Popover>
    </div>
  );
}

function forgetAsk(title: string, onConfirm: () => void, t: ReturnType<typeof useT>): void {
  askConfirm({
    title: t('session.forget'),
    body: t('session.forgetConfirm', { title }),
    confirm: t('session.forget'),
    danger: true,
    onConfirm,
  });
}

function SessionRow({ view, active }: { view: SessionView; active: boolean }) {
  const t = useT();
  const running = view.running.length > 0 || view.summary.running;
  const waiting = !!view.approval || view.summary.awaiting_approval;
  const title = view.summary.title || t('sidebar.untitled');
  return (
    <div className="group/row relative">
      <button
        type="button"
        data-testid="session-row"
        data-session={view.id}
        aria-current={active ? 'page' : undefined}
        onClick={() => selectSession(view.id)}
        className={`${ROW} ${active ? 'bg-hover font-medium text-fg' : 'text-fg/90 hover:bg-hover/70'}`}
      >
        <span className="min-w-0 flex-1 truncate">{title}</span>
        {waiting ? (
          <span className="flex shrink-0 items-center gap-1 text-[11px] text-warning" title={t('sidebar.awaiting')}>
            <span className="h-1.5 w-1.5 rounded-full bg-warning" />
            {t('sidebar.awaiting')}
          </span>
        ) : (
          running && <Spinner size={12} className="shrink-0 text-accent" />
        )}
      </button>
      <RowMenu shown={active}>
        {(close) => (
          <>
            <MenuItem
              icon={<Pencil size={14} />}
              label={t('session.rename')}
              onSelect={() => {
                close();
                selectSession(view.id);
                useUi.setState({ renaming: true });
              }}
            />
            {view.items.length > 0 && (
              <MenuItem
                icon={<FileDown size={14} />}
                label={t('session.export')}
                onSelect={() => {
                  close();
                  void exportConversation(view.id);
                }}
              />
            )}
            <MenuItem
              icon={<X size={14} />}
              label={t('session.close')}
              onSelect={() => {
                close();
                void closeSession(view.id, false);
              }}
            />
            {view.summary.saved && (
              <MenuItem
                icon={<Trash size={14} />}
                label={t('session.forget')}
                danger
                onSelect={() => {
                  close();
                  forgetAsk(title, () => void closeSession(view.id, true), t);
                }}
              />
            )}
          </>
        )}
      </RowMenu>
    </div>
  );
}

function HistoryRow({ entry }: { entry: HistoryEntry }) {
  const t = useT();
  const busy = entry.in_use && !entry.session_id;
  const reason = busy ? t(`sidebar.inUse.${entry.in_use === 'terminal' ? 'terminal' : entry.in_use === 'serve' ? 'serve' : 'unknown'}`) : '';
  const title = entry.title || t('sidebar.untitled');
  return (
    <div className="group/row relative">
      <button
        type="button"
        data-testid="history-row"
        disabled={!!busy}
        title={reason || title}
        onClick={() => void resumeConversation(entry)}
        className={`${ROW} text-fg/75 hover:bg-hover/70 hover:text-fg disabled:opacity-50 disabled:hover:bg-transparent`}
      >
        <span className="min-w-0 flex-1 truncate">{title}</span>
        {busy && <span className="shrink-0 text-[11px] text-faint">{t('sidebar.inUseShort')}</span>}
      </button>
      {!busy && (
        <RowMenu shown={false}>
          {(close) => (
            <MenuItem
              icon={<Trash size={14} />}
              danger
              label={t('session.forget')}
              onSelect={() => {
                close();
                forgetAsk(title, () => void forgetConversation(entry), t);
              }}
            />
          )}
        </RowMenu>
      )}
    </div>
  );
}

function WorkspaceSection({ workspace, current }: { workspace: string; current: boolean }) {
  const t = useT();
  const home = useStore((state) => state.platform?.home ?? '');
  const views = useStore(useShallow((state) => state.order.map((id) => state.sessions[id]).filter((view) => view && view.summary.workspace === workspace)));
  const active = useStore((state) => state.active);
  const history = useStore((state) => state.history[workspace] ?? NO_HISTORY);
  const saved = useStore((state) => state.settings?.workspaces.includes(workspace) ?? false);
  // Workspaces known only from history start folded.
  const [open, setOpen] = useState(saved || current || views.length > 0);
  const [all, setAll] = useState(false);
  const [menu, setMenu] = useState(false);
  const openIds = new Set(views.map((view) => view.summary.conversation_id).filter(Boolean));
  const past = history.filter((entry) => !openIds.has(entry.id) && !(entry.session_id && views.some((view) => view.id === entry.session_id)));
  const shown = all ? past : past.slice(0, HISTORY_SHOWN);
  useEffect(() => {
    if (current) setOpen(true);
  }, [current]);

  return (
    <section className="mt-3 first:mt-1" data-testid="workspace" data-workspace={workspace}>
      <div className="group/ws flex items-center gap-1 pr-1">
        <button
          type="button"
          onClick={() => setOpen(!open)}
          aria-expanded={open}
          title={tildePath(workspace, home)}
          className={`flex min-w-0 items-center gap-1 rounded-md px-2.5 py-1 text-left text-[12.5px] ${current ? 'text-fg/80' : 'text-muted'} hover:text-fg`}
        >
          <span className="truncate">{basename(workspace)}</span>
          <ChevronDown size={13} className={`shrink-0 opacity-70 transition-transform ${open ? '' : '-rotate-90'}`} />
        </button>
        <div className="ml-auto flex shrink-0 items-center opacity-0 transition-opacity group-focus-within/ws:opacity-100 group-hover/ws:opacity-100">
          <IconButton label={t('sidebar.newIn', { name: basename(workspace) })} className="h-6 w-6" onClick={() => startDraft(workspace)} data-testid="new-in-workspace">
            <Plus size={14} />
          </IconButton>
          {saved && (
            <div className="relative">
              <IconButton label={t('common.more')} className="h-6 w-6" onClick={() => setMenu(!menu)}>
                <Ellipsis size={14} />
              </IconButton>
              <Popover open={menu} onClose={() => setMenu(false)} placement="bottom-end">
                <MenuItem
                  label={t('sidebar.removeWorkspace')}
                  onSelect={() => {
                    setMenu(false);
                    void removeWorkspace(workspace);
                  }}
                />
              </Popover>
            </div>
          )}
        </div>
      </div>
      {open && (
        <div className="mt-0.5 space-y-px">
          {views.map((view) => (
            <SessionRow key={view.id} view={view} active={view.id === active} />
          ))}
          {shown.map((entry) => (
            <HistoryRow key={entry.id} entry={entry} />
          ))}
          {views.length === 0 && past.length === 0 && (
            <button type="button" onClick={() => startDraft(workspace)} className="w-full rounded-lg px-2.5 py-1.5 text-left text-[12.5px] text-faint hover:text-fg">
              {t('sidebar.empty')}
            </button>
          )}
          {!all && past.length > HISTORY_SHOWN && (
            <button type="button" onClick={() => setAll(true)} className="w-full rounded-lg px-2.5 py-1 text-left text-xs text-faint hover:text-fg">
              {t('sidebar.showMore', { count: past.length - HISTORY_SHOWN })}
            </button>
          )}
        </div>
      )}
    </section>
  );
}

export function Sidebar() {
  const t = useT();
  const workspaces = useStore(useShallow(knownWorkspaces));
  const current = useStore(activeWorkspace);
  // A new conversation that has not been sent yet: "new" is where you are.
  const drafting = useStore((state) => !state.active && !!state.draft);
  const narrow = useWindowWidth() < NARROW;
  const shown = useUi((state) => (narrow ? state.sidebarOver : state.sidebarOpen));
  // Over the conversation it has done its job once something was picked.
  const place = useStore((state) => state.active ?? state.draft?.workspace ?? '');
  useEffect(() => useUi.setState({ sidebarOver: false }), [place, narrow]);
  if (!shown) return null;
  return (
    <>
    {narrow && <div className="fixed inset-0 z-40 bg-black/25" onMouseDown={toggleSidebar} data-testid="sidebar-backdrop" />}
    <aside className={`flex w-64 shrink-0 flex-col border-r border-line bg-panel ${narrow ? 'fade-in fixed inset-y-0 left-0 z-50 shadow-card' : ''}`} data-testid="sidebar">
      <div className="sidebar-head flex h-12 shrink-0 items-center gap-2 pr-2 pl-3">
        <Logo size={24} />
        <span className="flex-1 text-[14px] font-semibold tracking-tight">{t('app.name')}</span>
        <IconButton label={`${t('sidebar.hide')} (${SHORTCUTS.toggleSidebar})`} onClick={toggleSidebar} data-testid="sidebar-hide">
          <PanelLeft size={15} />
        </IconButton>
      </div>
      <nav className="space-y-px px-2 pb-1">
        <NavItem
          icon={<Plus size={16} />}
          label={t('sidebar.newSession')}
          keys={SHORTCUTS.newSession}
          active={drafting}
          disabled={!current}
          onClick={() => current && startDraft(current)}
          testId="new-session"
        />
        <NavItem icon={<Search size={15} />} label={t('sidebar.search')} keys={SHORTCUTS.palette} onClick={() => openPalette()} testId="nav-search" />
        <NavItem icon={<FolderPlus size={15} />} label={t('sidebar.addWorkspace')} onClick={() => void addWorkspace()} testId="add-workspace" />
      </nav>
      <div className="min-h-0 flex-1 overflow-y-auto px-2 pb-3">
        {workspaces.length === 0 && <p className="px-2.5 py-3 text-[13px] text-muted">{t('sidebar.noWorkspaces')}</p>}
        {workspaces.map((workspace) => (
          <WorkspaceSection key={workspace} workspace={workspace} current={workspace === current} />
        ))}
      </div>
      <AccountMenu />
    </aside>
    </>
  );
}
