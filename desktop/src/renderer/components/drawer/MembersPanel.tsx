import { Bookmark, ChevronDown, Cpu, Eye, Layers, MessageCircle, MessagesSquare, PenLine, Pencil, Plus, Trash2, X } from 'lucide-react';
import { useEffect, useMemo, useState, type ReactNode } from 'react';
import type { SavedMember } from '../../../shared/ipc';
import { MODES, type MemberPermission, type Mode, type SessionMember } from '../../../shared/protocol';
import { formatTokens } from '../../lib/format';
import { memberNameProblem, NAME_LIMIT } from '../../lib/members';
import { ROLES } from '../../lib/seats';
import type { SessionView } from '../../state/events';
import { useT } from '../../state/hooks';
import { addMember, forgetMember, openTable, removeMember, saveMember, setMode, setModel, skipMember, toast, updateMember, useStore } from '../../state/store';
import { askConfirm, useUi } from '../../state/ui';
import { MenuItem, Popover } from '../common/Popover';
import { Switch } from '../common/Switch';
import { MemberAvatar, memberHue } from '../members/MemberAvatar';

const inputClass =
  'w-full rounded-lg border border-line bg-bg px-2.5 py-1.5 text-[13px] outline-none placeholder:text-faint focus:border-accent disabled:opacity-60';

const PERMISSIONS: { id: MemberPermission; icon: typeof Eye }[] = [
  { id: 'chat', icon: MessageCircle },
  { id: 'read', icon: Eye },
  { id: 'write', icon: PenLine },
];

/** When a member speaks: after every turn, only about changes, or only when named. */
type When = 'always' | 'review' | 'named';
const WHEN: Record<When, { join: boolean; review: boolean }> = {
  always: { join: true, review: false },
  review: { join: true, review: true },
  named: { join: false, review: false },
};

function whenOf(member: { join: boolean; review?: boolean }): When {
  return !member.join ? 'named' : member.review ? 'review' : 'always';
}

function WhenChoice({ value, onChange, disabled }: { value: When; onChange: (value: When) => void; disabled?: boolean }) {
  const t = useT();
  return (
    <div>
      <div className="grid grid-cols-3 gap-1 rounded-lg bg-subtle p-0.5" role="radiogroup" aria-label={t('members.when')}>
        {(['always', 'review', 'named'] as const).map((id) => (
          <button
            key={id}
            type="button"
            role="radio"
            aria-checked={value === id}
            disabled={disabled}
            title={t(`members.when.${id}.hint`)}
            data-testid={`member-when-${id}`}
            onClick={() => value !== id && onChange(id)}
            className={`truncate rounded-md px-1.5 py-1 text-xs ${value === id ? 'bg-elevated font-medium text-fg shadow-card' : 'text-muted hover:text-fg'}`}
          >
            {t(`members.when.${id}`)}
          </button>
        ))}
      </div>
      <div className="mt-1 px-0.5 text-xs text-faint">{t(`members.when.${value}.hint`)}</div>
    </div>
  );
}

/** A small button that opens a menu under it; the menu gets a way to close itself. */
function Chip({
  label,
  icon,
  tone = 'bg-subtle text-muted hover:text-fg',
  title,
  testId,
  disabled,
  children,
}: {
  label: ReactNode;
  icon?: ReactNode;
  tone?: string;
  title: string;
  testId: string;
  disabled?: boolean;
  children: (close: () => void) => ReactNode;
}) {
  const [open, setOpen] = useState(false);
  return (
    <span className="relative inline-flex min-w-0">
      <button
        type="button"
        title={title}
        aria-haspopup="menu"
        aria-expanded={open}
        disabled={disabled}
        data-testid={testId}
        onClick={() => setOpen(!open)}
        className={`inline-flex min-w-0 items-center gap-1 rounded-md px-1.5 py-px text-[11px] disabled:opacity-60 ${tone}`}
      >
        {icon}
        <span className="truncate">{label}</span>
        <ChevronDown size={10} className="shrink-0 opacity-60" />
      </button>
      <Popover open={open} onClose={() => setOpen(false)} placement="bottom-start" className="w-64">
        {children(() => setOpen(false))}
      </Popover>
    </span>
  );
}

/** What a member may do; changed right here. */
function PermissionChip({ permission, onChange }: { permission: MemberPermission; onChange: (permission: MemberPermission) => void }) {
  const t = useT();
  const entry = PERMISSIONS.find((item) => item.id === permission) ?? PERMISSIONS[1];
  const Icon = entry.icon;
  return (
    <Chip
      label={t(`members.permission.${permission}`)}
      icon={<Icon size={11} className="shrink-0" />}
      tone={permission === 'write' ? 'bg-warning-soft text-warning hover:brightness-95' : undefined}
      title={t('members.changePermission')}
      testId="member-permission"
    >
      {(close) =>
        PERMISSIONS.map(({ id, icon: ItemIcon }) => (
          <MenuItem
            key={id}
            icon={<ItemIcon size={14} />}
            label={t(`members.permission.${id}`)}
            hint={t(`members.permission.${id}.hint`)}
            active={id === permission}
            testId={`member-permission-option-${id}`}
            onSelect={() => {
              close();
              if (id !== permission) onChange(id);
            }}
          />
        ))
      }
    </Chip>
  );
}

/** Which model configuration someone speaks with; changed right here. */
function ModelChip({ profile, model, onChange, testId }: { profile: string; model: string; onChange: (profile: string) => void; testId: string }) {
  const t = useT();
  const providers = useStore((state) => state.providers?.providers);
  return (
    <Chip label={model || profile || t('members.noModel')} icon={<Cpu size={11} className="shrink-0" />} title={t('members.changeModel')} testId={testId}>
      {(close) => (
        <>
          {(providers ?? []).map((provider) => (
            <MenuItem
              key={provider.name}
              label={provider.model}
              hint={provider.name}
              active={provider.name === profile}
              testId="model-option"
              onSelect={() => {
                close();
                if (provider.name !== profile) onChange(provider.name);
              }}
            />
          ))}
          {(providers ?? []).length === 0 && <div className="px-2.5 py-1.5 text-xs text-muted">{t('members.noModel')}</div>}
        </>
      )}
    </Chip>
  );
}

/** What DeskCode may do without asking: the session's approval mode. */
function ModeChip({ mode, onChange }: { mode: Mode; onChange: (mode: Mode) => void }) {
  const t = useT();
  return (
    <Chip
      label={t(`mode.${mode}`)}
      icon={<Layers size={11} className="shrink-0" />}
      tone={mode === 'full' ? 'bg-warning-soft text-warning hover:brightness-95' : mode === 'plan' ? 'bg-plan-soft text-plan' : undefined}
      title={t('members.changeMode')}
      testId="main-mode"
    >
      {(close) =>
        MODES.map((id) => (
          <MenuItem
            key={id}
            label={t(`mode.${id}`)}
            hint={t(`mode.${id}.hint`)}
            active={id === mode}
            testId={`main-mode-option-${id}`}
            onSelect={() => {
              close();
              if (id !== mode) onChange(id);
            }}
          />
        ))
      }
    </Chip>
  );
}

function Field({ label, children, hint }: { label: string; children: ReactNode; hint?: ReactNode }) {
  return (
    <div>
      <div className="mb-1 text-xs font-medium text-muted">{label}</div>
      {children}
      {hint && <div className="mt-1 text-xs text-faint">{hint}</div>}
    </div>
  );
}

/** Adds a member, or changes one. */
function MemberForm({
  member,
  members,
  defaultProfile,
  onDone,
}: {
  member: SessionMember | null;
  members: SessionMember[];
  defaultProfile: string;
  onDone: () => void;
}) {
  const t = useT();
  const providers = useStore((state) => state.providers?.providers);
  const [name, setName] = useState(member?.name ?? '');
  const [profile, setProfile] = useState(member?.profile ?? defaultProfile);
  const [permission, setPermission] = useState<MemberPermission>(member?.permission ?? 'read');
  const [persona, setPersona] = useState(member?.persona ?? '');
  const [when, setWhen] = useState<When>(member ? whenOf(member) : 'always');
  const [touched, setTouched] = useState(false);
  const [error, setError] = useState('');
  const [saving, setSaving] = useState(false);
  const others = members.filter((item) => item.id !== member?.id);
  const problem = memberNameProblem(name, others);

  // The session's model may come from the environment rather than a saved configuration.
  const choices = useMemo(() => {
    const list = (providers ?? []).map((provider) => ({ value: provider.name, label: `${provider.name} · ${provider.model}` }));
    for (const extra of [defaultProfile, member?.profile ?? '']) {
      if (extra && !list.some((item) => item.value === extra)) list.unshift({ value: extra, label: extra });
    }
    return list;
  }, [providers, defaultProfile, member?.profile]);

  const pickRole = (role: (typeof ROLES)[number]) => {
    const roleName = t(`members.role.${role.id}`);
    // Leave a name that was typed alone; take over one a role filled in.
    const filled = ROLES.some((item) => t(`members.role.${item.id}`) === name);
    if (!name.trim() || filled) setName(memberNameProblem(roleName, others) === 'members.nameTaken' ? `${roleName}2` : roleName);
    setPersona(t(`members.role.${role.id}.persona`));
    setPermission(role.permission);
    if (role.id === 'reviewer') setWhen('review');
  };

  const submit = async () => {
    setTouched(true);
    if (problem || saving) return;
    if (!profile) {
      setError(t('members.noModel'));
      return;
    }
    setSaving(true);
    setError('');
    const input = { name: name.trim(), profile, permission, persona: persona.trim(), ...WHEN[when] };
    const failure = member ? await updateMember(member.id, input) : await addMember(input);
    setSaving(false);
    if (failure) setError(failure);
    else onDone();
  };

  return (
    <form
      className="fade-in space-y-3 rounded-xl border border-line-strong bg-elevated p-3 shadow-card"
      data-testid="member-form"
      onSubmit={(event) => {
        event.preventDefault();
        void submit();
      }}
      onKeyDown={(event) => {
        if (event.key === 'Escape') {
          event.stopPropagation();
          onDone();
        }
      }}
    >
      {!member && (
        <div className="flex flex-wrap gap-1.5">
          {ROLES.map((role) => (
            <button
              key={role.id}
              type="button"
              data-testid={`member-role-${role.id}`}
              onClick={() => pickRole(role)}
              className="rounded-full border border-line px-2.5 py-0.5 text-xs text-muted hover:border-line-strong hover:bg-hover hover:text-fg"
            >
              {t(`members.role.${role.id}`)}
            </button>
          ))}
        </div>
      )}
      <Field label={t('members.name')}>
        <input
          autoFocus
          value={name}
          maxLength={48}
          spellCheck={false}
          placeholder={t('members.namePlaceholder')}
          onChange={(event) => setName(event.target.value)}
          onBlur={() => setTouched(true)}
          className={inputClass}
          data-testid="member-name"
        />
        {touched && problem && <div className="mt-1 text-xs text-danger">{t(problem, { max: NAME_LIMIT })}</div>}
      </Field>
      <Field label={t('members.model')}>
        <select value={profile} onChange={(event) => setProfile(event.target.value)} className={inputClass} data-testid="member-model">
          {choices.map((choice) => (
            <option key={choice.value} value={choice.value}>
              {choice.label}
            </option>
          ))}
        </select>
      </Field>
      <Field label={t('members.permission')} hint={t(`members.permission.${permission}.hint`)}>
        <div className="grid grid-cols-3 gap-1 rounded-lg bg-subtle p-0.5" role="radiogroup">
          {PERMISSIONS.map(({ id, icon: Icon }) => (
            <button
              key={id}
              type="button"
              role="radio"
              aria-checked={permission === id}
              data-testid={`member-permission-${id}`}
              onClick={() => setPermission(id)}
              className={`flex items-center justify-center gap-1 rounded-md px-1.5 py-1 text-xs whitespace-nowrap ${
                permission === id ? 'bg-elevated font-medium text-fg shadow-card' : 'text-muted hover:text-fg'
              }`}
            >
              <Icon size={12} />
              {t(`members.permission.${id}`)}
            </button>
          ))}
        </div>
      </Field>
      <Field label={t('members.persona')}>
        <textarea
          value={persona}
          rows={2}
          maxLength={1300}
          placeholder={t('members.personaPlaceholder')}
          onChange={(event) => setPersona(event.target.value)}
          className={`${inputClass} resize-none leading-[1.5]`}
          data-testid="member-persona"
        />
      </Field>
      <Field label={t('members.when')}>
        <WhenChoice value={when} onChange={setWhen} />
      </Field>
      {error && (
        <div className="text-xs text-danger" data-testid="member-error">
          {error}
        </div>
      )}
      <div className="flex justify-end gap-2 pt-0.5">
        <button type="button" onClick={onDone} className="rounded-lg px-3 py-1.5 text-[13px] text-muted hover:bg-hover hover:text-fg">
          {t('common.cancel')}
        </button>
        <button
          type="submit"
          disabled={saving || (touched && !!problem)}
          data-testid="member-save"
          className="rounded-lg bg-accent px-3 py-1.5 text-[13px] font-medium text-accent-fg hover:opacity-90 disabled:opacity-50"
        >
          {member ? t('common.save') : t('members.invite')}
        </button>
      </div>
    </form>
  );
}

function MemberCard({
  member,
  status,
  onEdit,
}: {
  member: SessionMember;
  status: 'speaking' | 'queued' | null;
  onEdit: () => void;
}) {
  const t = useT();
  const provider = useStore((state) => state.providers?.providers.find((item) => item.name === member.profile));
  const [switching, setSwitching] = useState(false);
  const kept = useStore((state) => state.settings?.savedMembers.find((item) => item.name === member.name));
  const tokens = member.usage?.total ?? 0;
  const details: string[] = [];
  if (tokens > 0) details.push(t('thread.tokens', { count: formatTokens(tokens) }));
  if (member.cost_label) details.push(member.cost_label);
  const change = async (input: Parameters<typeof updateMember>[1]) => {
    const failure = await updateMember(member.id, input);
    if (failure) toast('error', failure);
  };

  const when = whenOf(member);
  const changeWhen = async (next: When) => {
    setSwitching(true);
    await change(WHEN[next]);
    setSwitching(false);
  };
  const keep = () => {
    if (kept) {
      void forgetMember(member.name);
      return;
    }
    const { name, persona, profile, permission, join } = member;
    void saveMember({ name, persona, profile, permission, join, review: !!member.review, autofix: !!member.autofix, auto: false }).then(() => toast('info', t('members.savedToast', { name })));
  };

  return (
    <div
      className={`group rounded-xl border bg-elevated px-3 pt-2.5 pb-2 transition-shadow ${status === 'speaking' ? 'member-ring border-transparent' : 'border-line'}`}
      style={{ ['--hue' as string]: memberHue(member.name) }}
      data-testid="member-card"
      data-member={member.name}
      data-status={status ?? 'idle'}
    >
      <div className="flex items-start gap-2.5">
        <MemberAvatar id={member.id} name={member.name} size={30} />
        <div className="min-w-0 flex-1">
          <div className="flex min-w-0 items-center gap-1.5">
            <span className="truncate text-[13.5px] font-medium" data-testid="member-name-label">
              {member.name}
            </span>
          </div>
          <div className="mt-1 flex min-w-0 flex-wrap items-center gap-1">
            <PermissionChip permission={member.permission} onChange={(permission) => void change({ permission })} />
            <ModelChip profile={member.profile} model={provider?.model || member.profile} onChange={(profile) => void change({ profile })} testId="member-model-chip" />
            {details.length > 0 && <span className="truncate text-[11px] text-faint">{details.join(' · ')}</span>}
          </div>
          {member.persona && (
            <div className="mt-1 line-clamp-2 text-xs text-faint" title={member.persona}>
              {member.persona}
            </div>
          )}
        </div>
        <div className={`flex shrink-0 items-center transition-opacity group-focus-within:opacity-100 group-hover:opacity-100 ${kept ? '' : 'opacity-0'}`}>
          <button
            type="button"
            title={t(kept ? 'members.forget' : 'members.save')}
            aria-label={t(kept ? 'members.forget' : 'members.save')}
            aria-pressed={!!kept}
            data-testid="member-keep"
            onClick={keep}
            className={`inline-flex h-6 w-6 items-center justify-center rounded-md hover:bg-hover ${kept ? 'text-accent' : 'text-muted hover:text-fg'}`}
          >
            <Bookmark size={13} fill={kept ? 'currentColor' : 'none'} />
          </button>
          <button
            type="button"
            title={t('members.edit')}
            aria-label={t('members.edit')}
            onClick={onEdit}
            data-testid="member-edit"
            className="inline-flex h-6 w-6 items-center justify-center rounded-md text-muted hover:bg-hover hover:text-fg"
          >
            <Pencil size={13} />
          </button>
          <button
            type="button"
            title={t('members.remove')}
            aria-label={t('members.remove')}
            data-testid="member-remove"
            onClick={() =>
              askConfirm({
                title: t('members.remove'),
                body: t('members.removeConfirm', { name: member.name }),
                confirm: t('members.remove'),
                danger: true,
                onConfirm: () => void removeMember(member.id),
              })
            }
            className="inline-flex h-6 w-6 items-center justify-center rounded-md text-muted hover:bg-hover hover:text-danger"
          >
            <Trash2 size={13} />
          </button>
        </div>
      </div>
      {status && (
        <div className="mt-2 flex items-center gap-2 text-xs" data-testid="member-status">
          <span className="member-accent flex items-center gap-1.5 font-medium">
            <span className={`h-1.5 w-1.5 rounded-full bg-current ${status === 'speaking' ? 'member-pulse' : 'opacity-50'}`} />
            {t(status === 'speaking' ? 'members.speaking' : 'members.queued')}
          </span>
          <button
            type="button"
            data-testid="member-skip"
            onClick={() => void skipMember(member.id)}
            className="ml-auto rounded-md px-1.5 py-0.5 text-muted hover:bg-hover hover:text-fg"
          >
            {t('members.skip')}
          </button>
        </div>
      )}
      <div className="mt-2 border-t border-line pt-2">
        <WhenChoice value={when} onChange={(next) => void changeWhen(next)} disabled={switching} />
        {when === 'review' && (
          <div className="fade-in mt-2 flex items-center gap-2" title={t('members.autofix.hint')}>
            <span className="min-w-0 flex-1 truncate text-xs text-muted">
              {t('members.autofix')}
              <span className="text-faint"> · {t('members.autofix.hint')}</span>
            </span>
            <Switch checked={!!member.autofix} onChange={(autofix) => void change({ autofix })} label={t('members.autofix')} testId="member-autofix" />
          </div>
        )}
      </div>
    </div>
  );
}

/** A member kept for later: one click brings it in, and it may join every new conversation. */
function KeptMember({ member, disabled }: { member: SavedMember; disabled: boolean }) {
  const t = useT();
  const model = useStore((state) => state.providers?.providers.find((item) => item.name === member.profile)?.model);
  const join = async () => {
    const { auto: _auto, ...input } = member;
    const failure = await addMember(input);
    if (failure) toast('error', failure);
  };
  return (
    <div className="group flex items-center gap-2 rounded-lg px-1.5 py-1.5 hover:bg-hover/60" data-testid="kept-member" data-member={member.name}>
      <MemberAvatar id={`new:${member.name}`} name={member.name} size={24} />
      <div className="min-w-0 flex-1">
        <div className="truncate text-[13px]">{member.name}</div>
        <div className="truncate text-[11px] text-faint">{model ?? member.profile}</div>
      </div>
      <span className="flex items-center gap-1.5 text-[11px] text-faint" title={t('members.auto')}>
        <span className="opacity-0 transition-opacity group-hover:opacity-100">{t('members.auto')}</span>
        <Switch checked={member.auto} onChange={(auto) => void saveMember({ ...member, auto })} label={t('members.auto')} testId="kept-auto" />
      </span>
      <button
        type="button"
        disabled={disabled}
        title={t('members.inviteSaved', { name: member.name })}
        aria-label={t('members.inviteSaved', { name: member.name })}
        data-testid="kept-invite"
        onClick={() => void join()}
        className="inline-flex h-6 w-6 items-center justify-center rounded-md text-muted hover:bg-hover hover:text-fg disabled:opacity-40"
      >
        <Plus size={14} />
      </button>
      <button
        type="button"
        title={t('members.forget')}
        aria-label={t('members.forget')}
        data-testid="kept-forget"
        onClick={() => void forgetMember(member.name)}
        className="inline-flex h-6 w-6 items-center justify-center rounded-md text-faint opacity-0 group-hover:opacity-100 hover:bg-hover hover:text-danger"
      >
        <X size={13} />
      </button>
    </div>
  );
}

/** The conversation's members: DeskCode, the AIs invited in, and the form to invite more. */
export function MembersPanel({ view }: { view: SessionView | null }) {
  const t = useT();
  const draft = useStore((state) => state.draft);
  const activeProfile = useStore((state) => state.providers?.active ?? '');
  const providers = useStore((state) => state.providers?.providers);
  const adding = useUi((state) => state.addingMember);
  const [form, setForm] = useState<string | null>(null);
  const members = view?.summary.members ?? [];
  const speaker = view?.summary.round?.speaker ?? '';
  const queue = view?.summary.round?.queue ?? [];
  const profile = view?.summary.profile || draft?.profile || activeProfile;
  const mode: Mode = view?.summary.mode ?? draft?.mode ?? 'ask';
  const mainModel = view?.summary.model || providers?.find((item) => item.name === profile)?.model || profile;
  const mainBusy = !!view && (view.running.length > 0 || view.summary.running) && !speaker && queue.length === 0;
  const canAdd = !!view || !!draft?.workspace;
  const saved = useStore((state) => state.settings?.savedMembers);
  const absent = (saved ?? []).filter((member) => !members.some((item) => item.name.toLowerCase() === member.name.toLowerCase()));

  // The palette's "Invite a member" opens the form here.
  useEffect(() => {
    if (!adding) return;
    useUi.setState({ addingMember: false });
    if (canAdd) setForm('new');
  }, [adding, canAdd]);

  // A member that left (removed elsewhere) closes its form.
  useEffect(() => {
    if (form && form !== 'new' && !members.some((member) => member.id === form)) setForm(null);
  }, [form, members]);

  return (
    <div className="h-full overflow-y-auto" data-testid="members-panel">
      <div className="space-y-2.5 p-3">
        <p className="px-0.5 text-xs leading-[1.6] text-muted">{t('members.intro')}</p>
        <div className="flex items-start gap-2.5 rounded-xl border border-line bg-elevated px-3 py-2.5" data-testid="member-main">
          <MemberAvatar name="DeskCode" main size={30} />
          <div className="min-w-0 flex-1">
            <div className="flex items-center gap-1.5">
              <span className="text-[13.5px] font-medium">DeskCode</span>
              {mainBusy && (
                <span className="ml-auto flex items-center gap-1.5 text-xs text-accent">
                  <span className="member-pulse h-1.5 w-1.5 rounded-full bg-current" />
                  {t('members.answering')}
                </span>
              )}
            </div>
            <div className="mt-1 flex min-w-0 flex-wrap items-center gap-1">
              <ModeChip mode={mode} onChange={(next) => void setMode(next)} />
              <ModelChip profile={profile} model={mainModel} onChange={(next) => void setModel(next)} testId="main-model" />
            </div>
          </div>
        </div>
        {members.map((member) =>
          form === member.id ? (
            <MemberForm key={member.id} member={member} members={members} defaultProfile={profile} onDone={() => setForm(null)} />
          ) : (
            <MemberCard
              key={member.id}
              member={member}
              status={speaker === member.id ? 'speaking' : queue.includes(member.id) ? 'queued' : null}
              onEdit={() => setForm(member.id)}
            />
          ),
        )}
        {form === 'new' ? (
          <MemberForm member={null} members={members} defaultProfile={profile} onDone={() => setForm(null)} />
        ) : (
          <button
            type="button"
            disabled={!canAdd || members.length >= 8}
            onClick={() => setForm('new')}
            data-testid="member-add"
            className="flex w-full items-center justify-center gap-1.5 rounded-xl border border-dashed border-line-strong px-3 py-2.5 text-[13px] text-muted hover:border-accent/60 hover:bg-hover hover:text-fg disabled:opacity-50"
          >
            <Plus size={14} />
            {members.length >= 8 ? t('members.full') : t('members.add')}
          </button>
        )}
        <button
          type="button"
          disabled={!canAdd}
          data-testid="members-discuss"
          onClick={() => openTable()}
          className="flex w-full items-center justify-center gap-1.5 rounded-xl bg-accent-soft px-3 py-2.5 text-[13px] font-medium text-accent hover:brightness-97 disabled:opacity-50"
        >
          <MessagesSquare size={14} />
          {t('members.discuss')}
        </button>
        {absent.length > 0 && (
          <div className="pt-1.5">
            <div className="px-1.5 pb-1 text-xs text-muted">{t('members.saved')}</div>
            {absent.map((member) => (
              <KeptMember key={member.name} member={member} disabled={!canAdd || members.length >= 8} />
            ))}
          </div>
        )}
        {members.length > 0 && <p className="px-0.5 pt-1 text-xs leading-[1.6] text-faint">{t('members.mentionHint')}</p>}
      </div>
    </div>
  );
}
