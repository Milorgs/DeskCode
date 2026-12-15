import { ArrowRight, MessagesSquare } from 'lucide-react';
import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import { MAIN_SEAT, type DiscussionStatement } from '../../../shared/protocol';
import type { Discussion } from '../../state/events';
import { useT } from '../../state/hooks';
import { followConclusion, skipMember } from '../../state/store';
import { MemberAvatar, memberHue } from '../members/MemberAvatar';
import { CopyButton } from '../thread/CopyButton';
import { Markdown } from '../thread/Markdown';

/** Where a long statement is cut until it is opened. */
const CARD_HEIGHT = 232;

/** What one of them said in one round. */
function Statement({ said, model, quiet }: { said: DiscussionStatement; model: string; quiet: boolean }) {
  const t = useT();
  const body = useRef<HTMLDivElement>(null);
  const [long, setLong] = useState(false);
  const [open, setOpen] = useState(false);
  const main = said.member_id === MAIN_SEAT;
  const speaking = said.status === 'speaking';

  useLayoutEffect(() => {
    const element = body.current;
    if (!element) return;
    setLong(element.scrollHeight > CARD_HEIGHT + 8);
    // While it speaks, the newest words stay in view.
    if (speaking) element.scrollTop = element.scrollHeight;
  }, [said.text, speaking]);

  return (
    <article
      className={`seat fade-in flex min-w-0 flex-col rounded-2xl border bg-elevated px-4 pt-3 pb-3 ${speaking ? 'seat-live' : 'border-line'}`}
      style={main ? undefined : { ['--hue' as string]: memberHue(said.name) }}
      data-main={main || undefined}
      data-testid="statement"
      data-member={said.name}
      data-round={said.round}
      data-status={said.status}
    >
      <header className="flex items-center gap-2">
        <MemberAvatar id={main ? undefined : said.member_id} name={said.name} main={main} size={22} />
        <span className="seat-name truncate text-[13px] font-semibold">{said.name}</span>
        <span className="min-w-0 flex-1 truncate text-right text-[11px] text-faint">{model}</span>
        {speaking && !quiet && (
          <button type="button" onClick={() => void skipMember(said.member_id)} className="-mr-1 rounded-md px-1 text-[11px] text-faint hover:bg-hover hover:text-fg">
            {t('members.skip')}
          </button>
        )}
      </header>
      <div
        ref={body}
        className={`seat-body relative mt-2 min-h-12 flex-1 text-[13.5px] ${open ? '' : 'overflow-hidden'} ${long && !open && !speaking ? 'seat-cut' : ''}`}
        style={open ? undefined : { maxHeight: CARD_HEIGHT }}
      >
        {said.text ? (
          <Markdown text={said.text} streaming={speaking} />
        ) : (
          <span className={speaking ? 'shimmer text-[13px]' : 'text-[13px] text-faint'}>
            {speaking ? said.activity || t('discussion.thinking') : said.status === 'skipped' ? t('discussion.skipped') : said.error || t('discussion.noAnswer')}
          </span>
        )}
      </div>
      {long && !speaking && (
        <button type="button" onClick={() => setOpen(!open)} className="mt-1 self-start text-xs text-muted hover:text-fg">
          {t(open ? 'discussion.less' : 'discussion.more')}
        </button>
      )}
    </article>
  );
}

/** The card is titled already, so a conclusion that opens with the same heading starts after it. */
function withoutTitle(text: string): string {
  return text.replace(/^\s*#{1,6}\s*(?:结论|Conclusion)\s*\n+/i, '');
}

/**
 * Several AIs on one question: everyone speaks at once in a card of their
 * own, round by round, and DeskCode closes with a conclusion to work from.
 */
export function DiscussionBoard({ item, idle, last }: { item: Discussion; idle: boolean; last: boolean }) {
  const t = useT();
  const board = useRef<HTMLElement>(null);
  const rounds = [...new Set(item.statements.map((said) => said.round))];
  const current = rounds[rounds.length - 1] ?? 0;
  const running = item.status === 'running' || item.status === 'concluding';
  const model = (id: string) => item.seats.find((seat) => seat.id === id)?.model ?? '';

  // The board is wider than the text column where the window allows it.
  const [wide, setWide] = useState(0);
  useEffect(() => {
    const scroller = board.current?.closest<HTMLElement>('[data-testid="thread"]');
    if (!scroller) return;
    const observer = new ResizeObserver(() => setWide(Math.min(scroller.clientWidth - 48, 1120)));
    observer.observe(scroller);
    return () => observer.disconnect();
  }, []);

  return (
    <section ref={board} className="relative left-1/2 -translate-x-1/2" style={{ width: wide > 720 ? wide : '100%' }} data-testid="discussion" data-status={item.status}>
      {rounds.map((round) => (
        <div key={round} className="mb-4">
          <div className="mb-2 flex items-center gap-2 text-xs text-muted">
            {round === 1 && <MessagesSquare size={14} className="text-accent" />}
            <span className="font-medium text-fg">{t(round === 1 ? 'discussion.round1' : round === 2 ? 'discussion.round2' : 'discussion.round3')}</span>
            <span className="text-faint">{t('discussion.progress', { round, rounds: Math.max(item.rounds, round) })}</span>
          </div>
          <div className="grid gap-3" style={{ gridTemplateColumns: 'repeat(auto-fit, minmax(min(100%, 250px), 1fr))' }}>
            {item.statements
              .filter((said) => said.round === round)
              .map((said) => (
                <Statement key={said.member_id} said={said} model={model(said.member_id)} quiet={!running || round !== current} />
              ))}
          </div>
        </div>
      ))}
      {(item.conclusion || item.status === 'concluding') && (
        <div className="conclusion fade-in rounded-2xl border border-accent/35 bg-accent-soft/45 px-5 pt-4 pb-4" data-testid="conclusion">
          <div className="mb-1.5 flex items-center gap-2">
            <MemberAvatar name="DeskCode" main size={22} />
            <span className="text-[13px] font-semibold">{t('discussion.conclusion')}</span>
            {!running && item.conclusion && (
              <span className="ml-auto">
                <CopyButton text={item.conclusion} />
              </span>
            )}
          </div>
          {item.conclusion ? (
            <Markdown text={withoutTitle(item.conclusion)} streaming={item.status === 'concluding'} />
          ) : (
            <span className="shimmer text-[13px]">{t('discussion.concluding')}</span>
          )}
          {!running && last && idle && (
            <button
              type="button"
              data-testid="follow-conclusion"
              onClick={() => void followConclusion()}
              className="mt-3 inline-flex items-center gap-1.5 rounded-xl bg-accent px-3.5 py-1.5 text-[13px] font-medium text-accent-fg hover:opacity-90"
            >
              {t('discussion.go')}
              <ArrowRight size={14} />
            </button>
          )}
        </div>
      )}
      {(item.status === 'cancelled' || (item.status === 'failed' && !item.conclusion)) && (
        <p className="text-xs text-muted">{t(item.status === 'cancelled' ? 'discussion.cancelled' : 'discussion.failed')}</p>
      )}
    </section>
  );
}
