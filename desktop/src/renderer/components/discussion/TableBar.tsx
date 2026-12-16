import { Check, ChevronDown, Plus, UserPlus, X } from 'lucide-react';
import { useState } from 'react';
import { DISCUSSION_ROUNDS, MAIN_SEAT } from '../../../shared/protocol';
import { candidatesOf, SEAT_LIMIT, type Seat } from '../../lib/seats';
import { useT } from '../../state/hooks';
import { seat as invite, setModel, toast, updateMember, useStore } from '../../state/store';
import { inviteMember, useUi } from '../../state/ui';
import { MenuItem, Popover } from '../common/Popover';
import { MemberAvatar } from '../members/MemberAvatar';

/** Shared empty list: a new [] per render would make the store selectors unstable. */
const NONE: never[] = [];

/** Someone who takes part: which model it uses, and a way to leave it out. */
function SeatChip({ seat }: { seat: Seat }) {
  const t = useT();
  const providers = useStore((state) => state.providers?.providers ?? NONE);
  const [open, setOpen] = useState(false);
  const model = providers.find((provider) => provider.name === seat.profile)?.model ?? seat.profile;
  const main = seat.id === MAIN_SEAT;
  const choose = async (profile: string) => {
    setOpen(false);
    if (main) return void setModel(profile);
    const failure = await updateMember(seat.id, { profile });
    if (failure) toast('error', failure);
  };
  return (
    <span className="relative inline-flex h-8 min-w-0 items-center rounded-full border border-line-strong bg-elevated pr-1 pl-1 text-[12.5px]" data-testid="seat" data-seat={seat.name}>
      <span className="inline-flex min-w-0 items-center gap-1.5 pr-1">
        <MemberAvatar id={main ? undefined : seat.id} name={seat.name} main={main} size={22} />
        <span className="truncate font-medium">{seat.name}</span>
      </span>
      <button
        type="button"
        title={t('members.changeModel')}
        data-testid="seat-model"
        onClick={() => setOpen(!open)}
        className="inline-flex min-w-0 items-center gap-0.5 rounded-full px-1.5 py-0.5 text-[11.5px] text-muted hover:bg-hover hover:text-fg"
      >
        <span className="max-w-32 truncate">{model}</span>
        <ChevronDown size={10} className="shrink-0 opacity-60" />
      </button>
      <button
        type="button"
        title={t('discussion.seatRemove', { name: seat.name })}
        aria-label={t('discussion.seatRemove', { name: seat.name })}
        data-testid="seat-remove"
        onClick={() => void invite(seat, false)}
        className="inline-flex h-5 w-5 shrink-0 items-center justify-center rounded-full text-faint hover:bg-hover hover:text-fg"
      >
        <X size={12} />
      </button>
      <Popover open={open} onClose={() => setOpen(false)} className="max-h-72 w-60 overflow-y-auto">
        {providers.map((provider) => (
          <MenuItem key={provider.name} label={provider.model} hint={provider.name} active={provider.name === seat.profile} testId="seat-model-option" onSelect={() => void choose(provider.name)} />
        ))}
        {providers.length === 0 && <div className="px-2.5 py-1.5 text-xs text-muted">{t('members.noModel')}</div>}
      </Popover>
    </span>
  );
}

/** In the composer while the next message opens a discussion: who takes part, and for how many rounds. */
export function TableBar({ seats, rounds }: { seats: Seat[]; rounds: number }) {
  const t = useT();
  const providers = useStore((state) => state.providers?.providers ?? NONE);
  const saved = useStore((state) => state.settings?.savedMembers ?? NONE);
  const here = seats.filter((seat) => seat.on);
  // With nobody to talk to yet, choosing comes first.
  const [choosing, setChoosing] = useState(here.length < 2);
  const [timing, setTiming] = useState(false);
  const full = here.length >= SEAT_LIMIT;
  return (
    <div className="fade-in relative px-3 pt-3" data-testid="table">
      {/* Anchored to the bar, not to the button: that one moves with everyone picked. */}
      <Popover open={choosing} onClose={() => setChoosing(false)} className="ml-3 max-h-[min(20rem,34vh)] w-64 overflow-y-auto">
        {candidatesOf(seats, saved, providers, t).map((person) => (
          <button
            key={person.name}
            type="button"
            role="menuitemcheckbox"
            aria-checked={person.on}
            disabled={!person.on && (full || (!!person.invite && seats.length > SEAT_LIMIT))}
            data-testid="seat-candidate"
            data-member={person.name}
            onClick={() => void invite(person, !person.on)}
            className="flex w-full items-center gap-2.5 rounded-lg px-2.5 py-1.5 text-left hover:bg-hover disabled:opacity-40"
          >
            <MemberAvatar id={person.name === 'DeskCode' ? undefined : person.name} name={person.name} size={24} />
            <span className="min-w-0 flex-1">
              <span className="block truncate text-[13px]">{person.name}</span>
              <span className="block truncate text-xs text-muted">{providers.find((provider) => provider.name === person.profile)?.model ?? person.profile}</span>
            </span>
            <span className={`inline-flex h-4 w-4 shrink-0 items-center justify-center rounded border ${person.on ? 'border-accent bg-accent text-accent-fg' : 'border-line-strong'}`}>
              {person.on && <Check size={11} strokeWidth={3} />}
            </span>
          </button>
        ))}
        <div className="my-1 border-t border-line" />
        <MenuItem
          icon={<UserPlus size={14} />}
          label={t('discussion.custom')}
          testId="seat-custom"
          onSelect={() => {
            setChoosing(false);
            inviteMember();
          }}
        />
      </Popover>
      <div className="flex flex-wrap items-center gap-1.5">
        {here.map((seat) => (
          <SeatChip key={seat.id} seat={seat} />
        ))}
        <button
          type="button"
          aria-haspopup="menu"
          aria-expanded={choosing}
          data-testid="seat-add"
          onClick={() => setChoosing(!choosing)}
          className="inline-flex h-8 items-center gap-1 rounded-full border border-dashed border-line-strong px-2.5 text-[12.5px] text-muted hover:bg-hover hover:text-fg"
        >
          <Plus size={13} />
          {t('discussion.addSeat')}
        </button>
        <span className="flex-1" />
        <span className="relative">
          <button
            type="button"
            data-testid="table-rounds"
            onClick={() => setTiming(!timing)}
            className="inline-flex h-7 items-center gap-1 rounded-full px-2 text-[12px] text-muted hover:bg-hover hover:text-fg"
          >
            {t('discussion.rounds', { count: rounds })}
            <ChevronDown size={11} className="opacity-60" />
          </button>
          <Popover open={timing} onClose={() => setTiming(false)} placement="top-end" className="w-60">
            {Array.from({ length: DISCUSSION_ROUNDS }, (_, index) => index + 1).map((count) => (
              <MenuItem
                key={count}
                icon={<Check size={14} className={count === rounds ? 'text-accent' : 'opacity-0'} />}
                label={t('discussion.rounds', { count })}
                hint={t(`discussion.rounds.${count as 1 | 2 | 3}`)}
                testId={`table-rounds-${count}`}
                onSelect={() => {
                  setTiming(false);
                  useUi.setState(({ table }) => (table ? { table: { ...table, rounds: count } } : {}));
                }}
              />
            ))}
          </Popover>
        </span>
        <button
          type="button"
          title={t('discussion.leave')}
          aria-label={t('discussion.leave')}
          data-testid="table-close"
          onClick={() => useUi.setState({ table: null })}
          className="inline-flex h-7 w-7 items-center justify-center rounded-full text-faint hover:bg-hover hover:text-fg"
        >
          <X size={14} />
        </button>
      </div>
      {(here.length < 2 || here.length > SEAT_LIMIT) && <p className="mt-1.5 px-1 text-xs text-muted">{t(here.length < 2 ? 'discussion.needTwo' : 'members.full')}</p>}
    </div>
  );
}
