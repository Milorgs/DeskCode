import { BookOpen, Bug, Check, ChevronDown, FlaskConical, Folder, FolderOpen, FolderPlus, GitCompare } from 'lucide-react';
import { useEffect, useState, type ReactNode } from 'react';
import { useShallow } from 'zustand/react/shallow';
import { basename, tildePath } from '../../lib/format';
import { aroundMark, dayPart, MARK } from '../../lib/greeting';
import { useT } from '../../state/hooks';
import { addWorkspace, composerKey, focusComposer, knownWorkspaces, moveDraft, setComposer, useStore } from '../../state/store';
import { useUi } from '../../state/ui';
import { Logo } from '../common/Logo';
import { MenuItem, Popover } from '../common/Popover';
import { MemberAvatar } from '../members/MemberAvatar';

/** The local hour, kept current while the screen stays open. */
function useHour(): number {
  const [hour, setHour] = useState(() => new Date().getHours());
  useEffect(() => {
    const timer = setInterval(() => setHour(new Date().getHours()), 60_000);
    return () => clearInterval(timer);
  }, []);
  return hour;
}

/** "Good evening, <login name>" beside the mark. */
export function Greeting() {
  const t = useT();
  const name = useStore((state) => state.platform?.user ?? '');
  const greeting = t(`start.greeting.${dayPart(useHour())}`);
  return (
    <h1 className="flex max-w-full items-center gap-3.5 text-[28px] leading-tight font-semibold tracking-tight text-fg" data-testid="start-greeting">
      <Logo size={40} />
      <span className="min-w-0 truncate">{name ? t('start.hello', { greeting, name }) : greeting}</span>
    </h1>
  );
}

/** Where the new conversation runs; another known workspace or a new folder can be picked. */
function WorkspacePicker({ workspace }: { workspace: string }) {
  const t = useT();
  const home = useStore((state) => state.platform?.home ?? '');
  const workspaces = useStore(useShallow(knownWorkspaces));
  const [open, setOpen] = useState(false);
  const pick = (dir: string) => {
    setOpen(false);
    moveDraft(dir);
    focusComposer();
  };
  return (
    <span className="relative mx-1 inline-flex align-middle">
      <button
        type="button"
        data-testid="start-workspace"
        title={`${t('start.workspace')} · ${tildePath(workspace, home)}`}
        aria-haspopup="menu"
        aria-expanded={open}
        onClick={() => setOpen(!open)}
        className={`inline-flex max-w-64 items-center gap-1.5 rounded-lg border px-2 py-0.5 text-[14px] font-medium text-fg hover:border-line-strong hover:bg-hover ${
          open ? 'border-line-strong bg-hover' : 'border-line bg-elevated'
        }`}
      >
        <FolderOpen size={14} className="shrink-0 text-accent" />
        <span className="truncate">{basename(workspace)}</span>
        <ChevronDown size={13} className={`shrink-0 text-muted transition-transform ${open ? 'rotate-180' : ''}`} />
      </button>
      <Popover open={open} onClose={() => setOpen(false)} placement="bottom-start" className="max-h-80 w-72 overflow-y-auto text-left">
        {workspaces.map((dir) => (
          <MenuItem
            key={dir}
            icon={dir === workspace ? <Check size={14} /> : <Folder size={14} />}
            label={basename(dir)}
            hint={tildePath(dir, home)}
            active={dir === workspace}
            testId="workspace-option"
            onSelect={() => pick(dir)}
          />
        ))}
        <div className="my-1 h-px bg-line" />
        <MenuItem
          icon={<FolderPlus size={14} />}
          label={t('sidebar.addWorkspace')}
          testId="workspace-add"
          onSelect={() => {
            setOpen(false);
            void addWorkspace();
          }}
        />
      </Popover>
    </span>
  );
}

/** Above the composer while a new conversation has not been sent: the greeting and where it runs. */
export function StartHero({ workspace }: { workspace: string }) {
  const t = useT();
  const [before, after] = aroundMark(t('empty.title', { name: MARK }));
  return (
    <div className="flex flex-[1_1_0%] flex-col items-center justify-end px-6 pb-7 text-center" data-testid="draft">
      <Greeting />
      <p className="mt-3 text-[15px] text-muted" data-testid="start-prompt">
        {before}
        <WorkspacePicker workspace={workspace} />
        {after}
      </p>
    </div>
  );
}

const NOBODY: never[] = [];
const SUGGESTIONS: { id: 'explain' | 'bugs' | 'tests' | 'review'; icon: ReactNode }[] = [
  { id: 'explain', icon: <BookOpen size={14} /> },
  { id: 'bugs', icon: <Bug size={14} /> },
  { id: 'tests', icon: <FlaskConical size={14} /> },
  { id: 'review', icon: <GitCompare size={14} /> },
];

/**
 * Below the composer on the start screen: ready-made requests that fill the
 * composer (nothing is sent), out of the way once something is typed.
 */
export function StartSuggestions() {
  const t = useT();
  const empty = useStore((state) => !(state.composer[composerKey(state)] ?? '').trim());
  const discussing = useUi((state) => !!state.table);
  const joining = useStore((state) => state.draft?.members ?? NOBODY);
  return (
    <div className="flex flex-[1.4_1_0%] flex-col items-center px-6 pt-4">
      {joining.length > 0 && !discussing && (
        <div className="mb-3 flex flex-wrap items-center justify-center gap-2 text-xs text-muted" data-testid="start-team">
          {joining.map((member) => (
            <span key={member.name} className="inline-flex items-center gap-1.5">
              <MemberAvatar id={`new:${member.name}`} name={member.name} size={18} />
              {member.name}
            </span>
          ))}
          <span className="text-faint">{t('members.auto')}</span>
        </div>
      )}
      <div className={`flex max-w-3xl flex-wrap justify-center gap-2 ${empty && !discussing ? '' : 'invisible'}`} data-testid="start-suggestions">
        {SUGGESTIONS.map(({ id, icon }) => (
          <button
            key={id}
            type="button"
            data-testid="start-suggestion"
            data-suggestion={id}
            onClick={() => {
              setComposer(composerKey(useStore.getState()), t(`start.suggest.${id}.prompt`));
              focusComposer();
            }}
            className="inline-flex items-center gap-2 rounded-full border border-line bg-elevated px-3.5 py-1.5 text-[13px] text-fg/85 hover:border-line-strong hover:bg-hover hover:text-fg"
          >
            <span className="text-muted">{icon}</span>
            {t(`start.suggest.${id}`)}
          </button>
        ))}
      </div>
    </div>
  );
}

/** No workspace yet: the greeting and a way to pick the first project folder. */
export function NoWorkspace() {
  const t = useT();
  return (
    <div className="flex flex-1 flex-col items-center justify-center px-6 pb-[8vh] text-center" data-testid="no-workspace">
      <Greeting />
      <p className="mt-3 text-[15px] text-muted">{t('empty.noWorkspace')}</p>
      <button
        type="button"
        onClick={() => void addWorkspace()}
        className="mt-6 inline-flex items-center gap-2 rounded-xl bg-accent px-4 py-2.5 text-[13.5px] font-medium text-accent-fg shadow-card hover:opacity-90"
      >
        <FolderPlus size={16} />
        {t('empty.pickWorkspace')}
      </button>
      <p className="mt-5 max-w-md text-[12.5px] leading-relaxed text-faint">{t('empty.subtitle')}</p>
    </div>
  );
}
