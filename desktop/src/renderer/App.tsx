import { CircleX, Info, X } from 'lucide-react';
import { useEffect } from 'react';
import { Composer } from './components/composer/Composer';
import { DaemonScreen } from './components/DaemonScreen';
import { Onboarding } from './components/Onboarding';
import { ConfirmDialog } from './components/dialogs/ConfirmDialog';
import { RewindDialog } from './components/dialogs/RewindDialog';
import { ShortcutsDialog } from './components/dialogs/ShortcutsDialog';
import { Drawer } from './components/drawer/Drawer';
import { CommandPalette } from './components/palette/CommandPalette';
import { SettingsDialog } from './components/settings/SettingsDialog';
import { Sidebar } from './components/sidebar/Sidebar';
import { NoWorkspace, StartHero, StartSuggestions } from './components/start/StartScreen';
import { FindBar } from './components/thread/FindBar';
import { SessionHeader } from './components/thread/SessionHeader';
import { Thread } from './components/thread/Thread';
import { Tour, useFirstTour } from './components/tour/Tour';
import { inTerminal, modalOpen } from './lib/dom';
import { shortcutFor, type ShortcutId } from './lib/shortcuts';
import { useT } from './state/hooks';
import {
  activeView,
  activeWorkspace,
  dismissToast,
  focusComposer,
  needsModel,
  openTable,
  quitApp,
  selectAdjacentSession,
  startDraft,
  useStore,
} from './state/store';
import { openPalette, toggleDrawer, toggleSidebar, useUi } from './state/ui';

function Toasts() {
  const toasts = useStore((state) => state.toasts);
  return (
    <div className="pointer-events-none fixed top-14 right-4 z-[60] flex w-96 flex-col gap-2">
      {toasts.map((item) => (
        <div
          key={item.id}
          data-testid="toast"
          className={`fade-in pointer-events-auto flex items-start gap-2 rounded-xl border bg-elevated px-3 py-2.5 text-[13px] shadow-card ${
            item.kind === 'error' ? 'border-danger/40' : 'border-line'
          }`}
        >
          {item.kind === 'error' ? <CircleX size={15} className="mt-0.5 shrink-0 text-danger" /> : <Info size={15} className="mt-0.5 shrink-0 text-accent" />}
          <span className="selectable min-w-0 flex-1">{item.text}</span>
          <button type="button" onClick={() => dismissToast(item.id)} className="shrink-0 text-faint hover:text-fg">
            <X size={14} />
          </button>
        </div>
      ))}
    </div>
  );
}

function Main() {
  const t = useT();
  const view = useStore(activeView);
  const draft = useStore((state) => state.draft);
  const workspace = useStore(activeWorkspace);
  const ready = useStore((state) => state.daemon.state === 'ready');
  const firstRun = useStore(needsModel);
  const configured = useStore((state) => (state.providers?.providers.length ?? 0) > 0);
  useFirstTour(ready && configured && !view && !!draft);
  if (!ready) return <DaemonScreen />;
  if (firstRun) return <Onboarding />;
  if (!view && !draft) return <NoWorkspace />;
  // A new conversation has the composer in the middle, between the greeting and
  // ready-made requests; once sent it moves to the bottom. The composer keeps
  // its place among the children, so it is the same one either way.
  return (
    <div className="relative flex min-w-0 flex-1">
      <div className="relative flex min-w-0 flex-1 flex-col">
        <SessionHeader view={view} />
        {view ? (
          <div className="relative flex min-h-0 flex-1 flex-col">
            <FindBar revision={view.items} />
            <Thread view={view} />
          </div>
        ) : (
          <StartHero workspace={draft!.workspace} />
        )}
        {view?.closed && <div className="pb-2 text-center text-xs text-faint">{t('session.closed')}</div>}
        <Composer hero={!view} />
        {!view && <StartSuggestions />}
      </div>
      <Drawer view={view} workspace={workspace} />
    </div>
  );
}

function runShortcut(id: ShortcutId): void {
  switch (id) {
    case 'palette':
      openPalette();
      break;
    case 'newSession': {
      const workspace = activeWorkspace(useStore.getState());
      if (workspace) startDraft(workspace);
      focusComposer();
      break;
    }
    case 'settings':
      useStore.setState({ settingsOpen: true });
      break;
    case 'shortcuts':
      useUi.setState({ shortcutsOpen: true });
      break;
    case 'toggleDrawer':
      toggleDrawer();
      break;
    case 'members':
    case 'changes':
    case 'terminal':
    case 'inspector': {
      const ui = useUi.getState();
      const closing = ui.drawerOpen && ui.drawerTab === id;
      toggleDrawer(id);
      if (closing) focusComposer();
      break;
    }
    case 'previousSession':
      selectAdjacentSession(-1);
      break;
    case 'nextSession':
      selectAdjacentSession(1);
      break;
    case 'focusComposer':
      focusComposer();
      break;
    case 'discuss':
      openTable(true);
      break;
    case 'find':
      if (activeView(useStore.getState())) useUi.setState({ finding: true });
      break;
    case 'toggleSidebar':
      toggleSidebar();
      break;
    case 'quit':
      quitApp();
      break;
  }
}

export function App() {
  const lang = useStore((state) => state.lang);
  useEffect(() => {
    document.documentElement.lang = lang === 'zh' ? 'zh-CN' : 'en';
  }, [lang]);

  useEffect(() => {
    const onKey = (event: KeyboardEvent) => {
      if (event.isComposing || event.defaultPrevented || modalOpen()) return;
      if (useStore.getState().settingsOpen) return;
      const id = shortcutFor(event, inTerminal(event.target));
      if (!id) return;
      event.preventDefault();
      runShortcut(id);
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
  }, []);

  return (
    <div className="flex h-full" data-testid="app">
      <Sidebar />
      <Main />
      <SettingsDialog />
      <RewindDialog />
      <ConfirmDialog />
      <ShortcutsDialog />
      <CommandPalette />
      <Tour />
      <Toasts />
    </div>
  );
}
