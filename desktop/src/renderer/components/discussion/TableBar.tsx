import { Check, ChevronDown, Plus, X } from 'lucide-react';
import { useState } from 'react';
import { DISCUSSION_ROUNDS, MAIN_SEAT } from '../../../shared/protocol';
import { isNew, newSeat, nextProfile, ROLES, SEAT_LIMIT, type Seat } from '../../lib/seats';
import { useT } from '../../state/hooks';
import { setModel, updateMember, useStore } from '../../state/store';
import { useUi } from '../../state/ui';
import { MenuItem, Popover } from '../common/Popover';
import { MemberAvatar } from '../members/MemberAvatar';

function change(update: (seats: Seat[]) => Seat[]): void {
  useUi.setState(({ table }) => (table ? { table: { ...table, seats: update(table.seats) } } : {}));
}

function SeatChip({ seat }: { seat: Seat }) {
  const t = useT();
  const providers = useStore((state) => state.providers?.providers ?? []);
  const [open, setOpen] = useState(false);
  const model = providers.find((provider) => provider.name === seat.profile)?.model ?? seat.profile;
  const main = seat.id === MAIN_SEAT;
  const choose = (profile: string) => {
    setOpen(false);
    change((seats) => seats.map((item) => (item.id === seat.id ? { ...item, profile } : item)));
    if (main) void setModel(profile);
    else if (!isNew(seat)) void updateMember(seat.id, { profile });
  };
  return (
    <span
      className={`relative inline-flex h-8 min-w-0 items-center rounded-full border pr-1 pl-1 text-[12.5px] transition-colors ${
        seat.on ? 'border-line-strong bg-elevated' : 'border-dashed border-line text-faint'
      }`}
      data-testid="seat"
      data-seat={seat.name}
      data-on={seat.on}
    >
      <button
        type="button"
        aria-pressed={seat.on}
        title={t(seat.on ? 'discussion.seatOn' : 'discussion.seatOff', { name: seat.name })}
        onClick={() => change((seats) => seats.map((item) => (item.id === seat.id ? { ...item, on: !item.on } : item)))}
        className={`inline-flex min-w-0 items-center gap-1.5 rounded-full py-0.5 pr-1 ${seat.on ? '' : 'opacity-60 grayscale'}`}
      >
        <MemberAvatar id={main ? undefined : seat.id} name={seat.name} main={main} size={22} />
        <span className="truncate font-medium">{seat.name}</span>
      </button>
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
      <Popover open={open} onClose={() => setOpen(false)} className="w-60">
        {providers.map((provider) => (
          <MenuItem key={provider.name} label={provider.model} hint={provider.name} active={provider.name === seat.profile} testId="seat-model-option" onSelect={() => choose(provider.name)} />
        ))}
        {providers.length === 0 && <div className="px-2.5 py-1.5 text-xs text-muted">{t('members.noModel')}</div>}
      </Popover>
    </span>
  );
}

/** In the composer while the next message opens a discussion: who sits down, and for how many rounds. */
export function TableBar({ seats, rounds }: { seats: Seat[]; rounds: number }) {
  const t = useT();
  const providers = useStore((state) => state.providers?.providers ?? []);
  const saved = useStore((state) => state.settings?.savedMembers ?? []);
  const [adding, setAdding] = useState(false);
  const [timing, setTiming] = useState(false);
  const main = seats.find((seat) => seat.id === MAIN_SEAT)?.profile ?? '';
  const taken = (name: string) => seats.some((seat) => seat.name.toLowerCase() === name.toLowerCase());
  const candidates = [
    ...saved.filter((member) => !taken(member.name)),
    ...ROLES.map((role) => ({
      name: t(`members.role.${role.id}`),
      persona: t(`members.role.${role.id}.persona`),
      permission: role.permission,
      profile: nextProfile(seats, providers, main),
    })).filter((role) => !taken(role.name) && !saved.some((member) => member.name === role.name)),
  ];
  return (
    <div className="fade-in px-3 pt-3" data-testid="table">
      <div className="flex flex-wrap items-center gap-1.5">
        {seats.map((seat) => (
          <SeatChip key={seat.id} seat={seat} />
        ))}
        {seats.length < SEAT_LIMIT && (
          <span className="relative">
            <button
              type="button"
              title={t('discussion.addSeat')}
              aria-label={t('discussion.addSeat')}
              data-testid="seat-add"
              onClick={() => setAdding(!adding)}
              className="inline-flex h-8 w-8 items-center justify-center rounded-full border border-dashed border-line-strong text-muted hover:bg-hover hover:text-fg"
            >
              <Plus size={14} />
            </button>
            <Popover open={adding} onClose={() => setAdding(false)} className="w-64">
              {candidates.map((member) => (
                <MenuItem
                  key={member.name}
                  icon={<MemberAvatar id={`new:${member.name}`} name={member.name} size={18} />}
                  label={member.name}
                  hint={providers.find((provider) => provider.name === member.profile)?.model ?? member.profile}
                  testId="seat-candidate"
                  onSelect={() => {
                    setAdding(false);
                    change((list) => [...list, newSeat(member)]);
                  }}
                />
              ))}
            </Popover>
          </span>
        )}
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
      {seats.filter((seat) => seat.on).length < 2 && <p className="mt-1.5 px-1 text-xs text-warning">{t('discussion.needTwo')}</p>}
    </div>
  );
}
