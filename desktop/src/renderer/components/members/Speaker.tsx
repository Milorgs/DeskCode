import type { SessionView } from '../../state/events';
import { useT } from '../../state/hooks';
import { skipMember, useStore } from '../../state/store';
import { Spinner } from '../common/Spinner';
import { MemberAvatar, memberHue } from './MemberAvatar';

/** Who speaks next in the thread: DeskCode, or a member with its model. */
export function SpeakerLabel({ author, name, view }: { author: string; name: string; view: SessionView }) {
  const member = author ? view.summary.members?.find((item) => item.id === author) : undefined;
  const model = useStore((state) => (member ? state.providers?.providers.find((item) => item.name === member.profile)?.model : undefined));
  const shown = author ? member?.name || name : 'DeskCode';
  return (
    <div className="mb-1.5 flex items-center gap-2 text-[12.5px]" data-testid="speaker" data-speaker={shown}>
      <MemberAvatar id={author || undefined} name={shown} size={20} main={!author} />
      <span
        className={`font-semibold ${author ? 'member-accent' : 'text-fg'}`}
        style={author ? { ['--hue' as string]: memberHue(shown) } : undefined}
      >
        {shown}
      </span>
      {member && <span className="truncate text-faint">{model || member.profile}</span>}
    </div>
  );
}

/** The members' round under way: who speaks, who waits, and a way to skip. */
export function RoundStatus({ view }: { view: SessionView }) {
  const t = useT();
  const round = view.summary.round;
  const members = view.summary.members ?? [];
  if (!round || (!round.speaker && round.queue.length === 0)) return null;
  const speaker = members.find((member) => member.id === round.speaker);
  const waiting = round.queue.map((id) => members.find((member) => member.id === id)).filter((member) => !!member);
  // Once its words stream in, the thread itself shows the member speaking.
  const last = view.items[view.items.length - 1];
  const talking = !!speaker && !!last && (last.type === 'assistant' || last.type === 'thought') && last.streaming && last.author === speaker.id;
  return (
    <div className="fade-in flex flex-wrap items-center gap-x-3 gap-y-1.5 pl-7 text-xs text-muted" data-testid="round-status">
      {speaker && !talking && (
        <span className="flex items-center gap-1.5" style={{ ['--hue' as string]: memberHue(speaker.name) }}>
          <Spinner size={12} />
          <span className="member-accent font-medium">{speaker.name}</span>
          {t('members.thinking')}
        </span>
      )}
      {waiting.length > 0 && (
        <span className="flex items-center gap-1.5" data-testid="round-queue">
          {t('members.next')}
          {waiting.map((member) => (
            <span key={member.id} className="flex items-center gap-1">
              <MemberAvatar id={member.id} name={member.name} size={16} />
              {member.name}
            </span>
          ))}
        </span>
      )}
      {speaker && (
        <button
          type="button"
          data-testid="round-skip"
          onClick={() => void skipMember(speaker.id)}
          className="rounded-md px-1.5 py-0.5 text-muted hover:bg-hover hover:text-fg"
        >
          {t('members.skipName', { name: speaker.name })}
        </button>
      )}
    </div>
  );
}
