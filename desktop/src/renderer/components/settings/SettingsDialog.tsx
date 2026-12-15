import { X } from 'lucide-react';
import { useEffect, useState } from 'react';
import type { Language, Theme } from '../../../shared/ipc';
import { useT } from '../../state/hooks';
import { updateSettings, useStore } from '../../state/store';
import { IconButton } from '../common/IconButton';
import { Switch } from '../common/Switch';
import { ModelsSection } from './ModelsSection';

function Field({ label, children }: { label: string; children: React.ReactNode }) {
  return (
    <label className="block">
      <span className="mb-1 block text-xs font-medium text-muted">{label}</span>
      {children}
    </label>
  );
}

const selectClass = 'w-full rounded-lg border border-line bg-bg px-2.5 py-1.5 text-[13px] outline-none focus:border-accent';

export function SettingsDialog() {
  const t = useT();
  const open = useStore((state) => state.settingsOpen);
  const tab = useStore((state) => state.settingsTab);
  const daemonReady = useStore((state) => state.daemon.state === 'ready');
  const settings = useStore((state) => state.settings);
  const [mode, setMode] = useState<'managed' | 'external'>('managed');
  const [url, setUrl] = useState('');
  const [token, setToken] = useState('');
  const [platform, setPlatform] = useState<'auto' | 'x11'>('auto');

  useEffect(() => {
    if (!open || !settings) return;
    setMode(settings.connection.mode);
    setUrl(settings.connection.url);
    setToken('');
    setPlatform(settings.platform);
  }, [open, settings]);

  useEffect(() => {
    if (!open) return;
    const onKey = (event: KeyboardEvent) => {
      // A confirmation on top handles its own Esc.
      if (event.key === 'Escape' && !event.defaultPrevented) useStore.setState({ settingsOpen: false });
    };
    window.addEventListener('keydown', onKey);
    return () => window.removeEventListener('keydown', onKey);
  }, [open]);

  if (!open || !settings) return null;
  const close = () => useStore.setState({ settingsOpen: false });
  const connectionChanged = mode !== settings.connection.mode || url !== settings.connection.url || token !== '';
  const platformChanged = platform !== settings.platform;

  const save = async () => {
    const patch: Parameters<typeof updateSettings>[0] = { platform };
    if (connectionChanged) patch.connection = { mode, url, ...(token ? { token } : {}) };
    const next = await updateSettings(patch);
    if (!next) return;
    if (platformChanged) {
      await window.desk.relaunch();
      return;
    }
    close();
  };

  return (
    <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/30 p-6" onMouseDown={close} data-testid="settings">
      <div
        role="dialog"
        aria-modal="true"
        className="fade-in flex max-h-full w-full max-w-lg flex-col rounded-2xl border border-line bg-elevated shadow-card"
        onMouseDown={(event) => event.stopPropagation()}
      >
        <div className="flex shrink-0 items-center gap-3 border-b border-line px-5 py-3">
          <h2 className="text-[15px] font-semibold">{t('settings.title')}</h2>
          <div className="flex rounded-lg bg-subtle p-0.5" role="tablist">
            {(['models', 'general'] as const).map((id) => (
              <button
                key={id}
                type="button"
                role="tab"
                aria-selected={tab === id}
                data-testid={`settings-tab-${id}`}
                onClick={() => useStore.setState({ settingsTab: id })}
                className={`rounded-md px-2.5 py-0.5 text-[12.5px] ${tab === id ? 'bg-elevated font-medium text-fg shadow-card' : 'text-muted hover:text-fg'}`}
              >
                {t(`settings.tab.${id}`)}
              </button>
            ))}
          </div>
          <div className="flex-1" />
          <IconButton label={t('common.close')} onClick={close}>
            <X size={16} />
          </IconButton>
        </div>
        {tab === 'models' ? (
          <div className="min-h-0 overflow-y-auto px-5 py-4">
            {daemonReady ? <ModelsSection /> : <p className="text-[13px] text-muted">{t('models.needsServe')}</p>}
          </div>
        ) : (
          <>
            <div className="min-h-0 space-y-5 overflow-y-auto px-5 py-4">
              <section className="space-y-2.5">
                <h3 className="text-[13px] font-semibold">{t('settings.connection')}</h3>
                <label className="flex items-start gap-2 text-[13px]">
                  <input type="radio" checked={mode === 'managed'} onChange={() => setMode('managed')} className="mt-1" />
                  {t('settings.managed')}
                </label>
                <label className="flex items-start gap-2 text-[13px]">
                  <input type="radio" checked={mode === 'external'} onChange={() => setMode('external')} className="mt-1" />
                  {t('settings.external')}
                </label>
                {mode === 'external' && (
                  <div className="space-y-2.5 pl-6">
                    <Field label={t('settings.url')}>
                      <input value={url} onChange={(event) => setUrl(event.target.value)} className={selectClass} placeholder="http://127.0.0.1:7890" />
                    </Field>
                    <Field label={t('settings.token')}>
                      <input
                        type="password"
                        value={token}
                        onChange={(event) => setToken(event.target.value)}
                        className={selectClass}
                        placeholder={settings.connection.hasToken ? t('settings.tokenKeep') : ''}
                      />
                    </Field>
                    {settings.connection.hasToken && !settings.connection.tokenStored && <p className="text-xs text-warning">{t('settings.tokenMemory')}</p>}
                  </div>
                )}
              </section>
              <section className="space-y-2.5">
                <h3 className="text-[13px] font-semibold">{t('settings.display')}</h3>
                <div className="grid grid-cols-2 gap-3">
                  <Field label={t('settings.theme')}>
                    <select
                      value={settings.theme}
                      onChange={(event) => void updateSettings({ theme: event.target.value as Theme })}
                      className={selectClass}
                      data-testid="theme-select"
                    >
                      <option value="system">{t('settings.theme.system')}</option>
                      <option value="light">{t('settings.theme.light')}</option>
                      <option value="dark">{t('settings.theme.dark')}</option>
                    </select>
                  </Field>
                  <Field label={t('settings.language')}>
                    <select
                      value={settings.language}
                      onChange={(event) => void updateSettings({ language: event.target.value as Language })}
                      className={selectClass}
                    >
                      <option value="system">{t('settings.language.system')}</option>
                      <option value="zh">中文</option>
                      <option value="en">English</option>
                    </select>
                  </Field>
                </div>
                <Field label={t('settings.platform')}>
                  <select value={platform} onChange={(event) => setPlatform(event.target.value as 'auto' | 'x11')} className={selectClass}>
                    <option value="auto">{t('settings.platform.auto')}</option>
                    <option value="x11">{t('settings.platform.x11')}</option>
                  </select>
                </Field>
                {platformChanged && <p className="text-xs text-warning">{t('settings.platformRestart')}</p>}
              </section>
              <section className="space-y-3">
                <h3 className="text-[13px] font-semibold">{t('settings.background')}</h3>
                <div className="flex items-center gap-3">
                  <div className="min-w-0 flex-1">
                    <div className="text-[13px]">{t('settings.closeToTray')}</div>
                    <div className="text-xs text-faint">{t('settings.closeToTrayHint')}</div>
                  </div>
                  <Switch
                    checked={settings.closeToTray}
                    onChange={(closeToTray) => void updateSettings({ closeToTray })}
                    label={t('settings.closeToTray')}
                    testId="settings-close-to-tray"
                  />
                </div>
                <div className="flex items-center gap-3">
                  <div className="min-w-0 flex-1">
                    <div className="text-[13px]">{t('settings.notifications')}</div>
                    <div className="text-xs text-faint">{t('settings.notificationsHint')}</div>
                  </div>
                  <Switch
                    checked={settings.notifications}
                    onChange={(notifications) => void updateSettings({ notifications })}
                    label={t('settings.notifications')}
                    testId="settings-notifications"
                  />
                </div>
              </section>
            </div>
            <div className="flex shrink-0 justify-end gap-2 border-t border-line px-5 py-3">
              <button type="button" onClick={close} className="rounded-lg px-3 py-1.5 text-[13px] text-muted hover:bg-hover">
                {t('common.cancel')}
              </button>
              <button
                type="button"
                onClick={() => void save()}
                className="rounded-lg bg-accent px-3 py-1.5 text-[13px] font-medium text-accent-fg hover:opacity-90"
              >
                {platformChanged ? t('common.restart') : connectionChanged ? t('settings.applyReconnect') : t('common.save')}
              </button>
            </div>
          </>
        )}
      </div>
    </div>
  );
}
