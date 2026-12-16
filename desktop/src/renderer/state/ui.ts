// Window layout and dialogs: which drawer tab is open, the palette, the
// rewind and confirmation dialogs, and the state of each terminal. Layout
// choices are remembered between runs.
import { create } from 'zustand';
import { NARROW } from '../lib/media';

export type DrawerTab = 'members' | 'changes' | 'terminal' | 'inspector';
export const DRAWER_TABS: readonly DrawerTab[] = ['members', 'changes', 'terminal', 'inspector'];
export type DiffLayout = 'unified' | 'split';
export type ChangeSource = 'session' | 'git';

export interface ConfirmRequest {
  title: string;
  body: string;
  confirm: string;
  danger?: boolean;
  onConfirm: () => void;
}

export interface TerminalStatus {
  state: 'starting' | 'running' | 'exited' | 'error';
  shell: string;
  exitCode?: number;
  /** pty_unavailable, too_many_terminals, no_directory, or a message. */
  error?: string;
}

/** A discussion about to start. Everyone in the conversation takes part but those in `out`, by name. */
export interface Table {
  out: string[];
  /** Brought in while choosing; changing one's mind takes them out of the conversation again. */
  added: string[];
  rounds: number;
}

export interface UiState {
  drawerOpen: boolean;
  drawerTab: DrawerTab;
  drawerWidth: number;
  diffLayout: DiffLayout;
  changeSource: ChangeSource;
  /** The command palette's starting query; null while it is closed. */
  palette: string | null;
  shortcutsOpen: boolean;
  /** Rewind dialog: the session, and the turn chosen first (null: the last). */
  rewind: { session: string; turnId: string | null } | null;
  confirm: ConfirmRequest | null;
  /** Asks the session header to start editing the title (from the palette). */
  renaming: boolean;
  /** Asks the members panel to open its invite form (from the palette). */
  addingMember: boolean;
  /** By workspace. */
  terminals: Record<string, TerminalStatus>;
  /** The next message opens a discussion; null: it goes to DeskCode. */
  table: Table | null;
  sidebarOpen: boolean;
  /** In a narrow window: the sidebar lies over the conversation right now. */
  sidebarOver: boolean;
  /** The bar that finds text in the conversation. */
  finding: boolean;
  /** The guided tour is on screen. */
  touring: boolean;
}

const PREFS_KEY = 'deskcode.layout';
export const DRAWER_MIN = 320;
export const DRAWER_DEFAULT = 520;

type Prefs = Pick<UiState, 'drawerOpen' | 'drawerTab' | 'drawerWidth' | 'diffLayout' | 'changeSource' | 'sidebarOpen'>;

function loadPrefs(): Partial<Prefs> {
  try {
    const saved = JSON.parse(localStorage.getItem(PREFS_KEY) ?? '{}') as Partial<Prefs>;
    const prefs: Partial<Prefs> = {};
    if (typeof saved.drawerOpen === 'boolean') prefs.drawerOpen = saved.drawerOpen;
    if (saved.drawerTab && DRAWER_TABS.includes(saved.drawerTab)) prefs.drawerTab = saved.drawerTab;
    if (typeof saved.drawerWidth === 'number' && saved.drawerWidth >= DRAWER_MIN && saved.drawerWidth < 4000) prefs.drawerWidth = saved.drawerWidth;
    if (saved.diffLayout === 'unified' || saved.diffLayout === 'split') prefs.diffLayout = saved.diffLayout;
    if (saved.changeSource === 'session' || saved.changeSource === 'git') prefs.changeSource = saved.changeSource;
    if (typeof saved.sidebarOpen === 'boolean') prefs.sidebarOpen = saved.sidebarOpen;
    return prefs;
  } catch {
    return {};
  }
}

export const useUi = create<UiState>(() => ({
  drawerOpen: false,
  drawerTab: 'changes',
  drawerWidth: DRAWER_DEFAULT,
  diffLayout: 'unified',
  changeSource: 'session',
  palette: null,
  shortcutsOpen: false,
  rewind: null,
  confirm: null,
  renaming: false,
  addingMember: false,
  terminals: {},
  table: null,
  sidebarOpen: true,
  sidebarOver: false,
  finding: false,
  touring: false,
  ...loadPrefs(),
}));

useUi.subscribe((state, previous) => {
  const keys: (keyof Prefs)[] = ['drawerOpen', 'drawerTab', 'drawerWidth', 'diffLayout', 'changeSource', 'sidebarOpen'];
  if (keys.every((key) => state[key] === previous[key])) return;
  const prefs: Prefs = {
    drawerOpen: state.drawerOpen,
    drawerTab: state.drawerTab,
    drawerWidth: state.drawerWidth,
    diffLayout: state.diffLayout,
    changeSource: state.changeSource,
    sidebarOpen: state.sidebarOpen,
  };
  try {
    localStorage.setItem(PREFS_KEY, JSON.stringify(prefs));
  } catch {
    // Storage full or unavailable: the layout is just not remembered.
  }
});

const set = useUi.setState;

export function openDrawer(tab: DrawerTab): void {
  set({ drawerOpen: true, drawerTab: tab });
}

/** Without a tab: show or hide the drawer. With one: show that tab, or hide it if it is showing. */
export function toggleDrawer(tab?: DrawerTab): void {
  const state = useUi.getState();
  if (!tab) set({ drawerOpen: !state.drawerOpen });
  else if (state.drawerOpen && state.drawerTab === tab) set({ drawerOpen: false });
  else set({ drawerOpen: true, drawerTab: tab });
}

export function toggleSidebar(): void {
  if (window.innerWidth < NARROW) set((state) => ({ sidebarOver: !state.sidebarOver }));
  else set((state) => ({ sidebarOpen: !state.sidebarOpen }));
}

export function closeDrawer(): void {
  set({ drawerOpen: false });
}

export function setDrawerWidth(width: number): void {
  const max = Math.max(DRAWER_MIN, window.innerWidth - 480);
  set({ drawerWidth: Math.round(Math.min(max, Math.max(DRAWER_MIN, width))) });
}

/** Opens the members tab with the form to invite one. */
export function inviteMember(): void {
  set({ drawerOpen: true, drawerTab: 'members', addingMember: true });
}

export function openPalette(query = ''): void {
  set({ palette: query });
}

export function askConfirm(request: ConfirmRequest): void {
  set({ confirm: request });
}

export function openRewind(session: string, turnId: string | null): void {
  set({ rewind: { session, turnId } });
}

export function setTerminalStatus(workspace: string, status: TerminalStatus): void {
  set((state) => ({ terminals: { ...state.terminals, [workspace]: status } }));
}
