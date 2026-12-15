import { ChevronsUpDown, CircleArrowUp, Cpu, Keyboard, Languages, Monitor, Moon, Power, RefreshCw, Settings, Signpost, Sun, SunMoon } from 'lucide-react';
import { useState, type ReactNode } from 'react';
import type { Language, Theme } from '../../../shared/ipc';
import { initial } from '../../lib/greeting';
import { SHORTCUTS } from '../../lib/shortcuts';
import { useT } from '../../state/hooks';
import { openSettings, quitApp, startDraft, toast, updateSettings, useStore } from '../../state/store';
import { useUi } from '../../state/ui';
import { MenuItem, Popover } from '../common/Popover';

/** A row of choices, the current one raised. */
function Segmented<T extends string>({
  value,
  options,
  onChange,
  testId,
}: {
  value: T;
  options: { value: T; label: ReactNode; title: string }[];
  onChange: (value: T) => void;
  testId: string;
}) {
  return (
    <div className="flex shrink-0 rounded-lg bg-subtle p-0.5" role="radiogroup">
      {options.map((option) => (
        <button
          key={option.value}
          type="button"
          role="radio"
          aria-checked={option.value === value}
          title={option.title}
          aria-label={option.title}
          data-testid={`${testId}-${option.value}`}
          onClick={() => onChange(option.value)}
          className={`inline-flex h-6 min-w-7 items-center justify-center rounded-md px-1.5 text-[11.5px] ${
            option.value === value ? 'bg-elevated text-fg shadow-sm' : 'text-muted hover:text-fg'
          }`}
        >
          {option.label}
        </button>
      ))}
    </div>
  );
}

/** "12-15 14:30", enough to tell today's copy from yesterday's. */
function buildStamp(time: number): string {
  const date = new Date(time);
  const two = (value: number) => String(value).padStart(2, '0');
  return `${date.getFullYear()}-${two(date.getMonth() + 1)}-${two(date.getDate())} ${two(date.getHours())}:${two(date.getMinutes())}`;
}

function MenuRow({ icon, label, children }: { icon: ReactNode; label: string; children: ReactNode }) {
  return (
    <div className="flex items-center gap-2.5 px-2.5 py-1 text-[13px]">
      <span className="shrink-0 text-muted">{icon}</span>
      <span className="min-w-0 flex-1 truncate">{label}</span>
      {children}
    </div>
  );
}

/**
 * The bottom-left corner: who is using DeskCode and whether desk serve is
 * there (the dot on the avatar), with settings, theme, language and Quit a
 * click away.
 */
export function AccountMenu() {
  const t = useT();
  const [open, setOpen] = useState(false);
  const daemon = useStore((state) => state.daemon);
  const user = useStore((state) => state.platform?.user ?? '');
  const version = useStore((state) => state.platform?.version ?? '');
  const theme = useStore((state) => state.settings?.theme ?? 'system');
  const language = useStore((state) => state.settings?.language ?? 'system');
  const built = useStore((state) => state.platform?.built ?? 0);
  const updateReady = useStore((state) => state.updateReady);
  const [checking, setChecking] = useState(false);
  const name = user || t('app.name');
  const status =
    daemon.state === 'ready' ? t('daemon.ready', { version: daemon.version ?? '' }) : daemon.state === 'error' ? t('daemon.error.title') : t('daemon.starting');
  const dot = daemon.state === 'ready' ? 'bg-success' : daemon.state === 'error' ? 'bg-danger' : 'bg-warning';
  const close = () => setOpen(false);
  const then = (action: () => void) => () => {
    close();
    action();
  };
  const check = async () => {
    setChecking(true);
    const result = await window.desk.checkForUpdate();
    setChecking(false);
    close();
    if (!result.ok) toast('error', t('update.failed'));
    else if (!result.data.newer) toast('info', t('update.latest', { version: result.data.current }));
    else {
      toast('info', t('update.newer', { version: result.data.latest }));
      void window.desk.openExternal(result.data.url);
    }
  };
  // The guide points at the start screen, so it opens there.
  const guide = () => {
    const state = useStore.getState();
    const workspace = state.draft?.workspace || (state.active && state.sessions[state.active]?.summary.workspace) || state.settings?.lastWorkspace || '';
    if (!state.draft && workspace) startDraft(workspace);
    setTimeout(() => useUi.setState({ touring: true }), 60);
  };
  return (
    <div className="shrink-0 px-2 pt-1 pb-2">
      {updateReady && (
        <div className="fade-in mb-1.5 flex items-center gap-2 rounded-xl bg-accent-soft py-1.5 pr-1.5 pl-2.5 text-[12.5px]" data-testid="update-ready">
          <CircleArrowUp size={14} className="shrink-0 text-accent" />
          <span className="min-w-0 flex-1 truncate">{t('update.ready')}</span>
          <button
            type="button"
            data-testid="update-restart"
            onClick={() => void window.desk.relaunch()}
            className="shrink-0 rounded-lg bg-accent px-2 py-0.5 text-xs font-medium text-accent-fg hover:opacity-90"
          >
            {t('update.restart')}
          </button>
        </div>
      )}
      <div className="relative" data-tour="account">
        <button
          type="button"
          data-testid="account"
          aria-haspopup="menu"
          aria-expanded={open}
          title={t('account.menu')}
          onClick={() => setOpen(!open)}
          className={`group/account flex w-full items-center gap-2.5 rounded-lg px-2 py-1.5 text-left hover:bg-hover ${open ? 'bg-hover' : ''}`}
        >
          <span className="relative shrink-0">
            <span className="flex h-8 w-8 items-center justify-center rounded-full bg-fg text-[13px] font-semibold text-bg" aria-hidden>
              {initial(name)}
            </span>
            <span
              data-testid="daemon-dot"
              data-state={daemon.state}
              className={`absolute -right-px -bottom-px h-2.5 w-2.5 rounded-full ring-2 ${open ? 'ring-hover' : 'ring-panel group-hover/account:ring-hover'} ${dot}`}
            />
          </span>
          <span className="min-w-0 flex-1">
            <span className="block truncate text-[13px] leading-5 font-medium" data-testid="account-name">
              {name}
            </span>
            <span className={`block truncate text-[11.5px] leading-4 ${daemon.state === 'error' ? 'text-danger' : 'text-muted'}`} data-testid="account-status">
              {status}
            </span>
          </span>
          <ChevronsUpDown size={14} className="shrink-0 text-faint" />
        </button>
        <Popover open={open} onClose={close} placement="top-start" className="right-0">
          <MenuItem icon={<Settings size={14} />} label={t('sidebar.settings')} keys={SHORTCUTS.settings} testId="open-settings" onSelect={then(() => openSettings())} />
          <MenuItem icon={<Cpu size={14} />} label={t('settings.tab.models')} testId="account-models" onSelect={then(() => openSettings('models'))} />
          <MenuItem
            icon={<Keyboard size={14} />}
            label={t('cmd.shortcuts')}
            keys={SHORTCUTS.shortcuts}
            testId="account-shortcuts"
            onSelect={then(() => useUi.setState({ shortcutsOpen: true }))}
          />
          <div className="my-1 h-px bg-line" />
          <MenuRow icon={<SunMoon size={14} />} label={t('settings.theme')}>
            <Segmented<Theme>
              value={theme}
              testId="account-theme"
              onChange={(value) => void updateSettings({ theme: value })}
              options={[
                { value: 'system', label: <Monitor size={13} />, title: t('settings.theme.system') },
                { value: 'light', label: <Sun size={13} />, title: t('settings.theme.light') },
                { value: 'dark', label: <Moon size={13} />, title: t('settings.theme.dark') },
              ]}
            />
          </MenuRow>
          <MenuRow icon={<Languages size={14} />} label={t('settings.language')}>
            <Segmented<Language>
              value={language}
              testId="account-language"
              onChange={(value) => void updateSettings({ language: value })}
              options={[
                { value: 'system', label: t('account.auto'), title: t('settings.language.system') },
                { value: 'zh', label: '中文', title: '中文' },
                { value: 'en', label: 'EN', title: 'English' },
              ]}
            />
          </MenuRow>
          <div className="my-1 h-px bg-line" />
          <MenuItem icon={<Signpost size={14} />} label={t('cmd.tour')} testId="account-tour" onSelect={then(guide)} />
          <MenuItem
            icon={<RefreshCw size={14} className={checking ? 'animate-spin' : ''} />}
            label={t(checking ? 'update.checking' : 'update.check')}
            testId="account-update"
            onSelect={() => !checking && void check()}
          />
          <MenuItem icon={<Power size={14} />} label={t('cmd.quit')} keys={SHORTCUTS.quit} testId="account-quit" onSelect={then(quitApp)} />
          <div className="px-2.5 pt-1 pb-0.5 text-[11px] text-faint" data-testid="account-versions">
            {t('account.versions', { app: version, engine: daemon.version ?? '—' })}
            {built > 0 && (
              <span className="block" data-testid="account-built">
                {t('account.built', { time: buildStamp(built) })}
              </span>
            )}
          </div>
        </Popover>
      </div>
    </div>
  );
}
