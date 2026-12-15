import { FileDiff, Info, SquareTerminal, Users, X } from 'lucide-react';
import { lazy, Suspense, useState, type PointerEvent as ReactPointerEvent } from 'react';
import { CONVERSATION, NARROW, SIDEBAR, useWindowWidth } from '../../lib/media';
import { SHORTCUTS } from '../../lib/shortcuts';
import type { SessionView } from '../../state/events';
import { useT } from '../../state/hooks';
import { closeDrawer, DRAWER_DEFAULT, DRAWER_MIN, openDrawer, setDrawerWidth, useUi, type DrawerTab } from '../../state/ui';
import { IconButton } from '../common/IconButton';
import { ChangesPanel } from './ChangesPanel';
import { InspectorPanel } from './InspectorPanel';
import { MembersPanel } from './MembersPanel';

// xterm is large; load it the first time a terminal opens.
const TerminalPanel = lazy(() => import('./TerminalPanel').then((module) => ({ default: module.TerminalPanel })));

const TABS: { tab: DrawerTab; icon: typeof FileDiff; shortcut: string }[] = [
  { tab: 'members', icon: Users, shortcut: SHORTCUTS.members },
  { tab: 'changes', icon: FileDiff, shortcut: SHORTCUTS.changes },
  { tab: 'terminal', icon: SquareTerminal, shortcut: SHORTCUTS.terminal },
  { tab: 'inspector', icon: Info, shortcut: SHORTCUTS.inspector },
];

/** The right-hand drawer: members, changes, a terminal and session details. */
export function Drawer({ view, workspace }: { view: SessionView | null; workspace: string }) {
  const t = useT();
  const open = useUi((state) => state.drawerOpen);
  const tab = useUi((state) => state.drawerTab);
  const width = useUi((state) => state.drawerWidth);
  const sidebar = useUi((state) => state.sidebarOpen);
  const available = useWindowWidth();
  const [dragging, setDragging] = useState(false);
  if (!open) return null;
  const room = available - (sidebar && available >= NARROW ? SIDEBAR : 0);
  // Not enough room for both: it lies over the conversation, which stays as wide as it was.
  const over = room - DRAWER_MIN < CONVERSATION;

  const startDrag = (event: ReactPointerEvent<HTMLDivElement>) => {
    event.preventDefault();
    const startX = event.clientX;
    const startWidth = width;
    setDragging(true);
    const move = (moved: PointerEvent) => setDrawerWidth(startWidth + (startX - moved.clientX));
    const up = () => {
      window.removeEventListener('pointermove', move);
      window.removeEventListener('pointerup', up);
      setDragging(false);
    };
    window.addEventListener('pointermove', move);
    window.addEventListener('pointerup', up);
  };

  return (
    <aside
      className={`flex flex-col border-l border-line bg-panel ${over ? 'fade-in absolute inset-y-0 right-0 z-30 shadow-card' : 'relative shrink-0'} ${dragging ? 'select-none' : ''}`}
      style={{ width: over ? Math.min(width, available - 56) : Math.min(width, room - CONVERSATION) }}
      data-testid="drawer"
      data-over={over || undefined}
      data-tab={tab}
    >
      <div
        className="drawer-handle absolute inset-y-0 -left-1 z-10 w-2"
        data-dragging={dragging}
        onPointerDown={startDrag}
        onDoubleClick={() => setDrawerWidth(DRAWER_DEFAULT)}
        title={t('drawer.resize')}
      />
      <div className="flex h-12 shrink-0 items-center gap-1 border-b border-line px-2" role="tablist">
        {TABS.map(({ tab: id, icon: Icon, shortcut }) => (
          <button
            key={id}
            type="button"
            role="tab"
            aria-selected={tab === id}
            data-testid={`drawer-tab-${id}`}
            title={`${t(`drawer.${id}`)} (${shortcut})`}
            onClick={() => openDrawer(id)}
            className={`flex items-center gap-1.5 rounded-lg px-2.5 py-1.5 text-[13px] whitespace-nowrap ${
              tab === id ? 'bg-subtle font-medium text-fg' : 'text-muted hover:bg-hover hover:text-fg'
            }`}
          >
            <Icon size={14} />
            {t(`drawer.${id}`)}
          </button>
        ))}
        <div className="flex-1" />
        <IconButton label={t('drawer.close')} onClick={closeDrawer} data-testid="drawer-close">
          <X size={16} />
        </IconButton>
      </div>
      <div className="relative min-h-0 flex-1">
        {tab === 'members' && <MembersPanel view={view} />}
        {tab === 'changes' && <ChangesPanel view={view} />}
        {tab === 'terminal' && (
          <Suspense fallback={null}>
            <TerminalPanel workspace={workspace} />
          </Suspense>
        )}
        {tab === 'inspector' && <InspectorPanel view={view} />}
      </div>
    </aside>
  );
}
