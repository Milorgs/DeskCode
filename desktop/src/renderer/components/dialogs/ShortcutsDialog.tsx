import { Fragment } from 'react';
import { isMac } from '../../lib/platform';
import { LOCAL_KEYS, SHORTCUTS, shown, type ShortcutId } from '../../lib/shortcuts';
import { useT } from '../../state/hooks';
import { useUi } from '../../state/ui';
import { Dialog } from './Dialog';

function Keys({ keys }: { keys: string }) {
  // "⇧⌘D" is one sign on macOS; elsewhere each key gets its own.
  if (isMac) return <kbd>{keys}</kbd>;
  return (
    <span className="flex shrink-0 items-center gap-1">
      {keys.split('+').map((key, index) => (
        <Fragment key={index}>
          {index > 0 && <span className="text-[11px] text-faint">+</span>}
          <kbd>{key === 'Up' ? '↑' : key === 'Down' ? '↓' : key}</kbd>
        </Fragment>
      ))}
    </span>
  );
}

const GLOBAL: ShortcutId[] = [
  'palette',
  'newSession',
  'focusComposer',
  'discuss',
  'find',
  'previousSession',
  'nextSession',
  'toggleSidebar',
  'toggleDrawer',
  'members',
  'changes',
  'terminal',
  'inspector',
  'settings',
  'shortcuts',
  'quit',
];

export function ShortcutsDialog() {
  const t = useT();
  const open = useUi((state) => state.shortcutsOpen);
  if (!open) return null;
  const close = () => useUi.setState({ shortcutsOpen: false });
  const groups: { title: string; rows: { keys: string; label: string }[] }[] = [
    { title: t('shortcuts.global'), rows: GLOBAL.map((id) => ({ keys: SHORTCUTS[id], label: t(`shortcut.${id}`) })) },
    ...(['composer', 'approval', 'terminal'] as const).map((area) => ({
      title: t(`shortcuts.${area}`),
      rows: LOCAL_KEYS.filter((entry) => entry.label === area).map((entry) => ({
        keys: shown(entry.keys),
        label: t(`shortcut.local.${entry.what}` as 'shortcut.local.send'),
      })),
    })),
  ];
  return (
    <Dialog title={t('shortcuts.title')} onClose={close} width="max-w-2xl" testId="shortcuts-dialog">
      <div className="grid grid-cols-2 gap-x-8 gap-y-5 px-5 py-4">
        {groups.map((group) => (
          <section key={group.title} className="space-y-1.5">
            <h3 className="text-xs font-semibold text-muted">{group.title}</h3>
            {group.rows.map((row, index) => (
              <div key={index} className="flex items-center justify-between gap-3 text-[13px]">
                <span>{row.label}</span>
                <Keys keys={row.keys} />
              </div>
            ))}
          </section>
        ))}
        <p className="col-span-2 text-xs text-faint">{t('shortcuts.terminalNote')}</p>
      </div>
    </Dialog>
  );
}
