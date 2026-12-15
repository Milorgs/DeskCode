import { Ellipsis, FileDiff, FileDown, FolderOpen, GitBranch, Info, Layers, PanelLeft, Pencil, RotateCcw, SquareTerminal, Trash, Users, X, WifiOff } from 'lucide-react';
import { useEffect, useMemo, useState } from 'react';
import { basename, tildePath } from '../../lib/format';
import { NARROW, useWindowWidth } from '../../lib/media';
import { SHORTCUTS } from '../../lib/shortcuts';
import { changedFiles } from '../../state/changes';
import type { SessionView } from '../../state/events';
import { useT } from '../../state/hooks';
import { closeSession, compact, exportConversation, renameSession, useStore } from '../../state/store';
import { askConfirm, openRewind, toggleDrawer, toggleSidebar, useUi, type DrawerTab } from '../../state/ui';
import { IconButton } from '../common/IconButton';
import { MenuItem, Popover } from '../common/Popover';
import { Spinner } from '../common/Spinner';
import { MemberAvatar } from '../members/MemberAvatar';

export function SessionHeader({ view }: { view: SessionView | null; }) {
  const t = useT();
  const draft = useStore((state) => state.draft);
  const home = useStore((state) => state.platform?.home ?? '');
  const busy = useStore((state) => (view ? state.busy[view.id] : undefined));
  const stream = useStore((state) => (view ? state.streams[view.id] : undefined));
  const [menu, setMenu] = useState(false);
  const [editing, setEditing] = useState(false);
  const [title, setTitle] = useState('');
  const workspace = view?.summary.workspace || draft?.workspace || '';
  const shownTitle = view ? view.summary.title || t('sidebar.untitled') : t('sidebar.newSession');
  const idle = !!view && view.running.length === 0 && view.queue.length === 0 && !view.closed;
  const drawerOpen = useUi((state) => state.drawerOpen);
  const drawerTab = useUi((state) => state.drawerTab);
  const renaming = useUi((state) => state.renaming);
  const narrow = useWindowWidth() < NARROW;
  const sidebar = useUi((state) => !narrow && state.sidebarOpen);
  const items = view?.items;
  const members = view?.summary.members ?? [];
  const edited = useMemo(() => (items ? changedFiles(items).length : 0), [items]);

  useEffect(() => {
    if (!renaming) return;
    useUi.setState({ renaming: false });
    if (!view) return;
    setTitle(view.summary.title);
    setEditing(true);
  }, [renaming, view]);

  const commitTitle = () => {
    setEditing(false);
    if (view && title.trim() && title.trim() !== view.summary.title) void renameSession(view.id, title);
  };

  return (
    <header className={`flex h-12 shrink-0 items-center gap-3 border-b px-4 ${view ? 'border-line' : 'border-transparent'}`} data-testid="session-header" data-first={!sidebar || undefined}>
      {!sidebar && (
        <IconButton label={`${t('sidebar.show')} (${SHORTCUTS.toggleSidebar})`} onClick={toggleSidebar} data-testid="sidebar-show" className="-ml-1.5">
          <PanelLeft size={16} />
        </IconButton>
      )}
      <div className="min-w-0 flex-1">
        {editing && view ? (
          <input
            autoFocus
            value={title}
            maxLength={200}
            onChange={(event) => setTitle(event.target.value)}
            onBlur={commitTitle}
            onKeyDown={(event) => {
              if (event.key === 'Enter') commitTitle();
              if (event.key === 'Escape') setEditing(false);
            }}
            className="w-full rounded-md border border-accent bg-bg px-2 py-0.5 text-[14px] font-medium outline-none"
          />
        ) : (
          <div
            className="truncate text-[14px] font-medium"
            data-testid="session-title"
            onDoubleClick={() => {
              if (!view) return;
              setTitle(view.summary.title);
              setEditing(true);
            }}
          >
            {shownTitle}
          </div>
        )}
      </div>
      {stream === 'reconnecting' && (
        <span className="flex items-center gap-1 text-xs text-warning">
          <WifiOff size={13} /> {t('session.reconnecting')}
        </span>
      )}
      {busy === 'compact' && (
        <span className="flex items-center gap-1.5 text-xs text-muted">
          <Spinner size={12} /> {t('session.compacting')}
        </span>
      )}
      {workspace && (
        <div className={`flex min-w-0 items-center gap-3 text-xs text-muted ${narrow ? 'hidden' : ''}`}>
          <span className="flex min-w-0 items-center gap-1" title={tildePath(workspace, home)}>
            <FolderOpen size={13} className="shrink-0" />
            <span className="truncate">{basename(workspace)}</span>
          </span>
          {view?.summary.branch && (
            <span className="flex min-w-0 items-center gap-1" title={view.summary.branch}>
              <GitBranch size={13} className="shrink-0" />
              <span className="max-w-40 truncate">{view.summary.branch}</span>
            </span>
          )}
        </div>
      )}
      <div className="flex shrink-0 items-center gap-0.5">
        <button
          type="button"
          data-tour="members"
          title={`${t('drawer.members')} (${SHORTCUTS.members})`}
          aria-label={t('drawer.members')}
          aria-pressed={drawerOpen && drawerTab === 'members'}
          data-testid="open-members"
          onClick={() => toggleDrawer('members')}
          className={`inline-flex h-7 items-center rounded-md text-muted hover:bg-hover hover:text-fg ${members.length > 0 ? 'px-1.5' : 'w-7 justify-center'} ${
            drawerOpen && drawerTab === 'members' ? 'bg-subtle text-fg' : ''
          }`}
        >
          {members.length > 0 ? (
            <span className="flex items-center gap-[3px]">
              {[{ id: '', name: 'DeskCode' }, ...members.slice(0, 3)].map((member) => (
                <MemberAvatar key={member.id || 'main'} id={member.id || undefined} name={member.name} size={18} main={!member.id} />
              ))}
              {members.length > 3 && <span className="ml-1 text-[11px] text-muted">+{members.length - 3}</span>}
            </span>
          ) : (
            <Users size={15} />
          )}
        </button>
        {([
          ['changes', FileDiff, SHORTCUTS.changes],
          ['terminal', SquareTerminal, SHORTCUTS.terminal],
          ['inspector', Info, SHORTCUTS.inspector],
        ] as const).map(([tab, Icon, shortcut]) => {
          const active = drawerOpen && drawerTab === (tab as DrawerTab);
          return (
            <IconButton
              key={tab}
              label={`${t(`drawer.${tab}`)} (${shortcut})`}
              data-testid={`open-${tab}`}
              aria-pressed={active}
              onClick={() => toggleDrawer(tab)}
              className={`relative ${active ? 'bg-subtle text-fg' : ''}`}
            >
              <Icon size={15} />
              {tab === 'changes' && edited > 0 && (
                <span className="absolute -top-0.5 -right-0.5 min-w-3.5 rounded-full bg-accent px-1 text-[9.5px] leading-[14px] font-semibold text-accent-fg" data-testid="changes-badge">
                  {edited}
                </span>
              )}
            </IconButton>
          );
        })}
      </div>
      {view && (
        <div className="relative">
          <IconButton label={t('session.menu')} onClick={() => setMenu(!menu)} data-testid="session-menu">
            <Ellipsis size={16} />
          </IconButton>
          <Popover open={menu} onClose={() => setMenu(false)} placement="bottom-end">
            <MenuItem
              icon={<Pencil size={14} />}
              label={t('session.rename')}
              onSelect={() => {
                setMenu(false);
                setTitle(view.summary.title);
                setEditing(true);
              }}
            />
            {idle && view.items.some((item) => item.type === 'user') && (
              <MenuItem
                icon={<RotateCcw size={14} />}
                label={t('cmd.rewind')}
                testId="menu-rewind"
                onSelect={() => {
                  setMenu(false);
                  openRewind(view.id, null);
                }}
              />
            )}
            {idle && view.summary.saved && (
              <MenuItem
                icon={<Layers size={14} />}
                label={t('session.compact')}
                onSelect={() => {
                  setMenu(false);
                  void compact(view.id);
                }}
              />
            )}
            {view.items.length > 0 && (
              <MenuItem
                icon={<FileDown size={14} />}
                label={t('session.export')}
                testId="menu-export"
                onSelect={() => {
                  setMenu(false);
                  void exportConversation(view.id);
                }}
              />
            )}
            <MenuItem
              icon={<X size={14} />}
              label={t('session.close')}
              onSelect={() => {
                setMenu(false);
                void closeSession(view.id, false);
              }}
            />
            {view.summary.saved && (
              <MenuItem
                icon={<Trash size={14} />}
                label={t('session.forget')}
                danger
                onSelect={() => {
                  setMenu(false);
                  askConfirm({
                    title: t('session.forget'),
                    body: t('session.forgetConfirm', { title: view.summary.title || shownTitle }),
                    confirm: t('session.forget'),
                    danger: true,
                    onConfirm: () => void closeSession(view.id, true),
                  });
                }}
              />
            )}
          </Popover>
        </div>
      )}
    </header>
  );
}
