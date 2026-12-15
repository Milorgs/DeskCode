import {
  Cpu,
  FileDiff,
  FolderOpen,
  FolderPlus,
  Info,
  Keyboard,
  Languages,
  Layers,
  MessageSquare,
  MessageSquarePlus,
  Monitor,
  Moon,
  Pencil,
  RotateCcw,
  Search,
  Settings,
  Square,
  SquareTerminal,
  Sun,
  WifiOff,
  Wifi,
  X,
  History,
  PanelRight,
  UserPlus,
  Users,
  FileDown,
  Power,
  MessagesSquare,
  TextSearch,
  Signpost,
} from 'lucide-react';
import { useEffect, useMemo, useRef, useState, type ReactNode } from 'react';
import { MODES, type HistoryEntry, type SearchHit } from '../../../shared/protocol';
import { basename } from '../../lib/format';
import { fuzzyFilter } from '../../lib/fuzzy';
import { SHORTCUTS } from '../../lib/shortcuts';
import { useT } from '../../state/hooks';
import {
  activeView,
  activeWorkspace,
  addWorkspace,
  cancel,
  closeSession,
  compact,
  exportConversation,
  focusComposer,
  knownWorkspaces,
  openSettings,
  quitApp,
  resumeConversation,
  selectSession,
  sessionOrder,
  setMode,
  setModel,
  startDraft,
  toggleNetwork,
  updateSettings,
  useStore,
  openTable,
} from '../../state/store';
import { inviteMember, openDrawer, openRewind, toggleDrawer, useUi } from '../../state/ui';

type Group = 'sessions' | 'commands' | 'history' | 'content' | 'workspaces';
const GROUPS: Group[] = ['sessions', 'commands', 'history', 'content', 'workspaces'];
/** Entries per group while nothing is typed. */
const IDLE_LIMIT: Record<Group, number> = { sessions: 8, commands: 40, history: 6, content: 0, workspaces: 6 };

interface Entry {
  key: string;
  group: Group;
  label: string;
  detail?: string;
  /** Where the words were found. */
  snippet?: string;
  hint?: string;
  keywords?: string;
  icon: ReactNode;
  run: () => void;
}

const iconSize = 15;

/** Ctrl+K: jump to a session or conversation, or run a command. */
export function CommandPalette() {
  const initial = useUi((state) => state.palette);
  if (initial === null) return null;
  return <Palette initial={initial} />;
}

function Palette({ initial }: { initial: string }) {
  const t = useT();
  const [query, setQuery] = useState(initial);
  const [selected, setSelected] = useState(0);
  const list = useRef<HTMLDivElement>(null);
  const state = useStore();
  const close = () => useUi.setState({ palette: null });

  const entries = useMemo(() => {
    const view = activeView(state);
    const workspace = activeWorkspace(state);
    const out: Entry[] = [];
    const add = (entry: Entry) => out.push(entry);

    // Open sessions, the active one last (switching to it does nothing).
    for (const id of sessionOrder(state)) {
      const session = state.sessions[id];
      if (!session || id === state.active) continue;
      add({
        key: `s:${id}`,
        group: 'sessions',
        label: session.summary.title || t('sidebar.untitled'),
        detail: basename(session.summary.workspace),
        icon: <MessageSquare size={iconSize} />,
        run: () => selectSession(id),
      });
    }

    const command = (key: string, label: string, icon: ReactNode, run: () => void, hint?: string, keywords?: string) =>
      add({ key: `c:${key}`, group: 'commands', label, icon, run, hint, keywords });
    if (workspace) command('new', t('cmd.newSession'), <MessageSquarePlus size={iconSize} />, () => startDraft(workspace), SHORTCUTS.newSession, 'new clear');
    command('workspace', t('cmd.addWorkspace'), <FolderPlus size={iconSize} />, () => void addWorkspace(), undefined, 'folder open');
    command('members', t('cmd.members'), <Users size={iconSize} />, () => openDrawer('members'), SHORTCUTS.members, 'members ai team');
    if (view || state.draft) command('invite', t('cmd.inviteMember'), <UserPlus size={iconSize} />, inviteMember, undefined, 'member add invite ai');
    if (view && view.items.length > 0) command('export', t('cmd.export'), <FileDown size={iconSize} />, () => void exportConversation(view.id), undefined, 'export markdown save');
    if (view || state.draft) command('discuss', t('cmd.discuss'), <MessagesSquare size={iconSize} />, () => openTable(), SHORTCUTS.discuss, 'discuss ai roundtable meeting');
    if (view) command('find', t('cmd.find'), <TextSearch size={iconSize} />, () => useUi.setState({ finding: true }), SHORTCUTS.find, 'find search');
    command('changes', t('cmd.changes'), <FileDiff size={iconSize} />, () => openDrawer('changes'), SHORTCUTS.changes, 'diff git');
    command('terminal', t('cmd.terminal'), <SquareTerminal size={iconSize} />, () => openDrawer('terminal'), SHORTCUTS.terminal, 'shell');
    command('inspector', t('cmd.inspector'), <Info size={iconSize} />, () => openDrawer('inspector'), SHORTCUTS.inspector, 'mcp usage');
    command('drawer', t('cmd.toggleDrawer'), <PanelRight size={iconSize} />, () => toggleDrawer(), SHORTCUTS.toggleDrawer, 'panel');
    if (view || state.draft) {
      const current = view?.summary.mode ?? state.draft?.mode;
      for (const mode of MODES) {
        if (mode === current) continue;
        command(`mode:${mode}`, t('cmd.mode', { mode: t(`mode.${mode}`) }), <Layers size={iconSize} />, () => void setMode(mode), undefined, `mode ${mode}`);
      }
      const noNet = view?.summary.no_net ?? state.draft?.noNet ?? false;
      command('net', noNet ? t('composer.net') : t('composer.noNet'), noNet ? <Wifi size={iconSize} /> : <WifiOff size={iconSize} />, () => void toggleNetwork(), undefined, 'network');
      const profile = view?.summary.profile ?? state.draft?.profile ?? '';
      for (const provider of state.providers?.providers ?? []) {
        if (provider.name === profile) continue;
        command(
          `model:${provider.name}`,
          t('cmd.model', { model: provider.model || provider.name }),
          <Cpu size={iconSize} />,
          () => void setModel(provider.name),
          undefined,
          `model ${provider.name} ${provider.host}`,
        );
      }
    }
    if (view && !view.closed) {
      const idle = view.running.length === 0 && view.queue.length === 0;
      if (!idle) command('stop', t('cmd.stop'), <Square size={iconSize} />, () => void cancel(), undefined, 'cancel');
      if (idle && view.items.some((item) => item.type === 'user')) {
        command('rewind', t('cmd.rewind'), <RotateCcw size={iconSize} />, () => openRewind(view.id, null), undefined, 'rewind undo');
      }
      if (idle && view.summary.saved) command('compact', t('session.compact'), <Layers size={iconSize} />, () => void compact(view.id), undefined, 'compact');
      command('rename', t('session.rename'), <Pencil size={iconSize} />, () => useUi.setState({ renaming: true }), undefined, 'rename title');
      command('close', t('session.close'), <X size={iconSize} />, () => void closeSession(view.id, false), undefined, 'close');
    }
    const theme = state.settings?.theme ?? 'system';
    for (const [value, icon] of [
      ['system', <Monitor key="m" size={iconSize} />],
      ['light', <Sun key="s" size={iconSize} />],
      ['dark', <Moon key="d" size={iconSize} />],
    ] as const) {
      if (value !== theme) command(`theme:${value}`, t('cmd.theme', { theme: t(`settings.theme.${value}`) }), icon, () => void updateSettings({ theme: value }), undefined, `theme ${value}`);
    }
    const language = state.settings?.language ?? 'system';
    for (const [value, name] of [
      ['system', t('settings.language.system')],
      ['zh', '中文'],
      ['en', 'English'],
    ] as const) {
      if (value !== language) command(`lang:${value}`, t('cmd.language', { language: name }), <Languages size={iconSize} />, () => void updateSettings({ language: value }), undefined, `language ${value}`);
    }
    command('models', t('cmd.models'), <Cpu size={iconSize} />, () => openSettings('models'), undefined, 'model provider api key');
    command('settings', t('cmd.settings'), <Settings size={iconSize} />, () => openSettings(), SHORTCUTS.settings, 'preferences');
    command('shortcuts', t('cmd.shortcuts'), <Keyboard size={iconSize} />, () => useUi.setState({ shortcutsOpen: true }), SHORTCUTS.shortcuts, 'keys keyboard');
    if (state.draft) command('tour', t('cmd.tour'), <Signpost size={iconSize} />, () => useUi.setState({ touring: true }), undefined, 'tour guide help');
    command('quit', t('cmd.quit'), <Power size={iconSize} />, () => quitApp(), SHORTCUTS.quit, 'quit exit tray background');

    // Saved conversations that are not open.
    const known = knownWorkspaces(state);
    for (const dir of known) {
      for (const entry of state.history[dir] ?? []) {
        if (entry.session_id && state.sessions[entry.session_id]) continue;
        add({
          key: `h:${entry.id}`,
          group: 'history',
          label: entry.title || t('sidebar.untitled'),
          detail: basename(entry.workspace),
          icon: <History size={iconSize} />,
          run: () => void resumeConversation(entry),
        });
      }
    }
    for (const dir of known) {
      add({
        key: `w:${dir}`,
        group: 'workspaces',
        label: t('sidebar.newIn', { name: basename(dir) }),
        detail: dir,
        icon: <FolderOpen size={iconSize} />,
        run: () => startDraft(dir),
      });
    }
    return out;
  }, [state, t]);

  // Words inside saved conversations, looked up by serve once typing pauses.
  const [hits, setHits] = useState<SearchHit[]>([]);
  useEffect(() => {
    const wanted = query.trim();
    if (wanted.length < 2) {
      setHits([]);
      return;
    }
    let stale = false;
    const timer = setTimeout(() => {
      void window.desk.search(wanted).then((result) => {
        if (!stale) setHits(result.ok ? result.data.results : []);
      });
    }, 180);
    return () => {
      stale = true;
      clearTimeout(timer);
    };
  }, [query]);

  const shown = useMemo(() => {
    const result: Entry[] = [];
    const listed = new Set(state.order.map((id) => state.sessions[id]?.summary.conversation_id));
    for (const group of GROUPS) {
      if (group === 'content') {
        for (const hit of query.trim().length < 2 ? [] : hits.slice(0, 12)) {
          const open = state.order.find((id) => state.sessions[id]?.summary.conversation_id === hit.id);
          result.push({
            key: `t:${hit.id}`,
            group,
            label: hit.title || t('sidebar.untitled'),
            snippet: hit.snippet,
            detail: basename(hit.workspace),
            icon: <TextSearch size={iconSize} />,
            run: () => {
              if (open && listed.has(hit.id)) selectSession(open);
              else void resumeConversation({ id: hit.id, title: hit.title, workspace: hit.workspace, updated: hit.updated } as HistoryEntry);
            },
          });
        }
        continue;
      }
      const members = entries.filter((entry) => entry.group === group);
      const matched = fuzzyFilter(members, query, (entry) => `${entry.label} ${entry.detail ?? ''} ${entry.keywords ?? ''}`, query.trim() ? 20 : IDLE_LIMIT[group]);
      result.push(...matched);
    }
    return result;
  }, [entries, query, hits, state, t]);

  useEffect(() => setSelected(0), [query]);
  useEffect(() => {
    list.current?.querySelector('[data-selected="true"]')?.scrollIntoView({ block: 'nearest' });
  }, [selected]);

  const run = (entry: Entry | undefined) => {
    if (!entry) return;
    close();
    entry.run();
    // After a jump the keyboard goes to the input box; commands place it themselves.
    if (entry.group !== 'commands') focusComposer();
  };

  const onKeyDown = (event: React.KeyboardEvent<HTMLInputElement>) => {
    if (event.nativeEvent.isComposing) return;
    if (event.key === 'ArrowDown' || (event.ctrlKey && event.key === 'n')) {
      event.preventDefault();
      setSelected((value) => Math.min(shown.length - 1, value + 1));
    } else if (event.key === 'ArrowUp' || (event.ctrlKey && event.key === 'p')) {
      event.preventDefault();
      setSelected((value) => Math.max(0, value - 1));
    } else if (event.key === 'Enter') {
      event.preventDefault();
      run(shown[selected]);
    } else if (event.key === 'Escape') {
      event.preventDefault();
      event.stopPropagation();
      close();
    }
  };

  let lastGroup: Group | null = null;
  return (
    <div className="fixed inset-0 z-50 flex items-start justify-center bg-black/20 px-6 pt-[12vh]" onMouseDown={close} data-testid="palette">
      <div
        role="dialog"
        aria-modal="true"
        className="fade-in flex max-h-[64vh] w-full max-w-xl flex-col overflow-hidden rounded-2xl border border-line bg-elevated shadow-card"
        onMouseDown={(event) => event.stopPropagation()}
      >
        <div className="flex items-center gap-2.5 border-b border-line px-4">
          <Search size={16} className="shrink-0 text-muted" />
          <input
            autoFocus
            value={query}
            onChange={(event) => setQuery(event.target.value)}
            onKeyDown={onKeyDown}
            placeholder={t('palette.placeholder')}
            className="h-12 min-w-0 flex-1 bg-transparent text-[14px] outline-none placeholder:text-faint"
            data-testid="palette-input"
          />
        </div>
        <div ref={list} className="min-h-0 overflow-y-auto p-1.5" role="listbox">
          {shown.length === 0 && <div className="px-3 py-6 text-center text-[13px] text-muted">{t('palette.empty')}</div>}
          {shown.map((entry, index) => {
            const header = entry.group !== lastGroup ? <div className="px-3 pt-2 pb-1 text-[11px] font-medium text-faint">{t(`palette.${entry.group}`)}</div> : null;
            lastGroup = entry.group;
            return (
              <div key={entry.key}>
                {header}
                <button
                  type="button"
                  role="option"
                  aria-selected={index === selected}
                  data-selected={index === selected}
                  data-testid="palette-item"
                  onMouseMove={() => setSelected(index)}
                  onClick={() => run(entry)}
                  className={`flex w-full items-center gap-2.5 rounded-lg px-3 py-1.5 text-left text-[13px] ${index === selected ? 'bg-subtle' : ''}`}
                >
                  <span className="shrink-0 text-muted">{entry.icon}</span>
                  <span className="min-w-0 flex-1">
                    <span className="block truncate">{entry.label}</span>
                    {entry.snippet && <span className="block truncate text-xs text-muted">{entry.snippet}</span>}
                  </span>
                  {entry.detail && <span className="max-w-[40%] shrink-0 truncate text-xs text-faint">{entry.detail}</span>}
                  {entry.hint && <kbd>{entry.hint}</kbd>}
                </button>
              </div>
            );
          })}
        </div>
        <div className="border-t border-line px-4 py-1.5 text-[11px] text-faint">{t('palette.hint')}</div>
      </div>
    </div>
  );
}
