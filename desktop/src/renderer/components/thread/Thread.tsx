import { ArrowDown, CircleAlert, Layers, SkipForward } from 'lucide-react';
import { useEffect, useLayoutEffect, useMemo, useRef, useState } from 'react';
import { basename } from '../../lib/format';
import type { SessionView, TimelineItem } from '../../state/events';
import { useT } from '../../state/hooks';
import { groupTimeline, speakerOf } from '../../state/timeline';
import { openRewind } from '../../state/ui';
import { changedFiles } from '../../state/changes';
import { opensAsReview } from '../../lib/review';
import { ApprovalCard } from '../approval/ApprovalCard';
import { DiscussionBoard } from '../discussion/DiscussionBoard';
import { ReviewCard } from '../review/ReviewCard';
import { MemberAvatar } from '../members/MemberAvatar';
import { RoundStatus, SpeakerLabel } from '../members/Speaker';
import { retryTurn } from '../../state/store';
import { ExploreGroup } from './ExploreGroup';
import { MessageActions } from './MessageActions';
import { Markdown } from './Markdown';
import { SubagentCard } from './SubagentCard';
import { ThoughtBlock } from './ThoughtBlock';
import { ToolCard } from './ToolCard';
import { TurnFooter } from './TurnFooter';
import { UserMessage } from './UserMessage';

function Item({ item, view, last, latest }: { item: TimelineItem; view: SessionView; last: boolean; latest: boolean }) {
  const t = useT();
  const workspace = view.summary.workspace;
  switch (item.type) {
    case 'user': {
      const idle = view.running.length === 0 && view.queue.length === 0;
      return (
        <UserMessage
          text={item.text}
          attachments={item.attachments}
          fixRound={item.fixRound}
          onRewind={idle && item.turnId && !view.closed ? () => openRewind(view.id, item.turnId) : undefined}
        />
      );
    }
    case 'discussion':
      return <DiscussionBoard item={item} last={last} idle={view.running.length === 0 && view.queue.length === 0 && !view.closed} />;
    case 'assistant':
      return (
        <div className="group/msg">
          <div data-testid="assistant-message">
            {item.author && (item.verdict || (item.streaming && opensAsReview(item.text))) ? (
              <ReviewCard
                text={item.text}
                streaming={item.streaming}
                verdict={item.verdict}
                author={item.authorName ?? ''}
                actionable={latest && view.running.length === 0 && view.queue.length === 0 && !view.closed}
              />
            ) : (
              <Markdown text={item.text} streaming={item.streaming} />
            )}
          </div>
          {!item.streaming && item.text.trim() && <MessageActions text={item.text} author={item.author ? item.authorName : undefined} always={latest} />}
        </div>
      );
    case 'thought':
      return <ThoughtBlock item={item} />;
    case 'tool':
      return <ToolCard call={item.call} workspace={workspace} />;
    case 'subagent':
      return <SubagentCard agent={item.agent} />;
    case 'compaction':
      return (
        <div className="flex items-center gap-3 py-1 text-xs text-faint" data-testid="compaction" title={item.text}>
          <div className="h-px flex-1 bg-line" />
          <Layers size={13} />
          <span>{t('thread.compaction')}</span>
          <div className="h-px flex-1 bg-line" />
        </div>
      );
    case 'member_note':
      return (
        <div className="flex min-w-0 items-center gap-2 text-xs text-muted" data-testid="member-note" data-status={item.status}>
          <MemberAvatar id={item.author} name={item.authorName} size={16} />
          {item.status === 'failed' ? <CircleAlert size={13} className="shrink-0 text-danger" /> : <SkipForward size={13} className="shrink-0 text-faint" />}
          <span className="shrink-0">{t(item.status === 'failed' ? 'members.failed' : 'members.skipped', { name: item.authorName })}</span>
          {item.error && (
            <span className="selectable min-w-0 truncate text-faint" title={item.error}>
              {item.error}
            </span>
          )}
        </div>
      );
    case 'turn_end': {
      const idle = view.running.length === 0 && view.queue.length === 0 && !view.closed;
      const retry = last && idle && (item.status === 'failed' || item.status === 'cancelled') && !!item.turnId;
      return (
        <TurnFooter
          status={item.status}
          tokens={item.tokens}
          durationMs={item.durationMs}
          error={item.error}
          last={last}
          files={turnFiles(view, item)}
          view={view}
          turnId={item.turnId}
          onRetry={retry ? () => void retryTurn(view.id, item.turnId) : undefined}
        />
      );
    }
  }
}

/** Files the turn that ended here changed. */
function turnFiles(view: SessionView, end: TimelineItem): number {
  const to = view.items.indexOf(end);
  const from = view.items.findLastIndex((item, index) => index < to && item.type === 'user');
  return from < 0 ? 0 : changedFiles(view.items.slice(from, to)).length;
}

/** The name an item's speaker had when it spoke. */
function authorName(item: TimelineItem): string {
  return 'authorName' in item && item.authorName ? item.authorName : '';
}

/** Changes whenever the conversation is laid out anew. */
function shapeOf(element: HTMLElement | null): string {
  return element ? `${element.scrollHeight} ${element.clientHeight} ${element.clientWidth}` : '';
}

/** Space between neighbours: more before a new turn, less between tool rows. */
function gap(prev: TimelineItem | undefined, item: TimelineItem): string {
  if (!prev) return '';
  if (item.type === 'user') return 'mt-8';
  if (item.type === 'turn_end') return 'mt-3';
  const compact = (entry: TimelineItem) => entry.type === 'tool' || entry.type === 'thought';
  if (compact(prev) && compact(item)) return 'mt-0.5';
  return 'mt-3';
}

export function Thread({ view }: { view: SessionView }) {
  const t = useT();
  const scroller = useRef<HTMLDivElement>(null);
  const content = useRef<HTMLDivElement>(null);
  const [pinned, setPinned] = useState(true);
  const pinnedRef = useRef(true);
  const shape = useRef('');
  const hand = useRef(-1000);
  const touched = () => (hand.current = performance.now());
  const blocks = useMemo(() => groupTimeline(view.items), [view.items]);

  // Follow new output while the view is at the bottom, and stay there when
  // a panel opens beside the conversation or the composer grows under it.
  useEffect(() => {
    if (!content.current || !scroller.current) return;
    const observer = new ResizeObserver(() => {
      if (pinnedRef.current && scroller.current) scroller.current.scrollTop = scroller.current.scrollHeight;
      shape.current = shapeOf(scroller.current);
    });
    observer.observe(content.current);
    observer.observe(scroller.current);
    return () => observer.disconnect();
  }, []);

  useLayoutEffect(() => {
    pinnedRef.current = true;
    setPinned(true);
    if (scroller.current) scroller.current.scrollTop = scroller.current.scrollHeight;
  }, [view.id]);

  // A request just sent is followed, wherever the view was.
  const requests = view.queue.length + view.items.reduce((count, item) => count + (item.type === 'user' ? 1 : 0), 0);
  const sent = useRef(requests);
  useLayoutEffect(() => {
    const more = requests > sent.current;
    sent.current = requests;
    if (!more) return;
    pinnedRef.current = true;
    setPinned(true);
    if (scroller.current) scroller.current.scrollTop = scroller.current.scrollHeight;
  }, [requests]);

  const onScroll = () => {
    const element = scroller.current;
    if (!element) return;
    const atBottom = element.scrollHeight - element.scrollTop - element.clientHeight < 48;
    // Text that reflows can move the view before the observer above sees it.
    // Only a reader's own hand takes the view away from the end.
    const now = shapeOf(element);
    if (!atBottom && pinnedRef.current && now !== shape.current && performance.now() - hand.current > 400) {
      shape.current = now;
      element.scrollTop = element.scrollHeight;
      return;
    }
    pinnedRef.current = atBottom;
    if (atBottom !== pinned) setPinned(atBottom);
  };

  const lastTurnEnd = [...view.items].reverse().find((item) => item.type === 'turn_end' || item.type === 'user');
  const lastDiscussion = view.items.findLast((item) => item.type === 'discussion' || item.type === 'user');
  // The latest reply keeps its copy and quote buttons in view once the session is idle.
  const idle = view.running.length === 0 && view.queue.length === 0;
  const latestReply = idle ? [...view.items].reverse().find((item) => item.type === 'assistant' || item.type === 'user') : undefined;
  // With members in the conversation, each change of speaker gets a name.
  const named = (view.summary.members?.length ?? 0) > 0 || view.items.some((item) => !!speakerOf(item) || item.type === 'member_note');
  let speaking: string | null = null;

  return (
    <div className="relative min-h-0 flex-1">
      {/* At the bottom, the browser must not hold on to what was in view: its own scrolling would look like the reader's. */}
      <div ref={scroller} onScroll={onScroll} onWheel={touched} onTouchMove={touched} onPointerDown={touched} onPointerMove={(event) => event.buttons && touched()} onKeyDown={touched} className="h-full overflow-y-auto" style={{ overflowAnchor: pinned ? 'none' : 'auto' }} data-testid="thread">
        <div ref={content} className="mx-auto w-full max-w-3xl px-6 pt-6 pb-10">
          {view.items.length === 0 && view.queue.length === 0 && (
            <div className="pt-[18vh] text-center text-muted">
              <div className="text-lg font-medium text-fg">{t('empty.title', { name: basename(view.summary.workspace) })}</div>
              <div className="mt-2 text-[13px]">{t('empty.subtitle')}</div>
            </div>
          )}
          {blocks.map((block, index) => {
            const prev = index > 0 ? blocks[index - 1] : undefined;
            const prevItem = prev ? (prev.type === 'item' ? prev.item : prev.items[prev.items.length - 1]) : undefined;
            const first = block.type === 'explore' ? block.items[0] : block.item;
            const speaker = named ? speakerOf(first) : null;
            if (first.type === 'user' || first.type === 'member_note') speaking = null;
            const label = speaker !== null && speaker !== speaking ? <SpeakerLabel author={speaker} name={authorName(first)} view={view} /> : null;
            if (speaker !== null) speaking = speaker;
            const indent = speaker !== null || first.type === 'member_note' ? 'pl-7' : '';
            return (
              <div key={block.key} className={label && prevItem && first.type !== 'user' ? 'mt-5' : gap(prevItem, first)}>
                {label}
                <div className={indent}>
                  {block.type === 'explore' ? (
                    <ExploreGroup block={block} workspace={view.summary.workspace} />
                  ) : (
                    <Item item={block.item} view={view} last={block.item === lastTurnEnd || block.item === lastDiscussion} latest={block.item === latestReply} />
                  )}
                </div>
              </div>
            );
          })}
          {view.summary.round && (
            <div className="mt-3">
              <RoundStatus view={view} />
            </div>
          )}
          {view.queue.map((prompt) => (
            <div key={prompt.turnId} className="mt-6">
              <UserMessage text={prompt.text} attachments={prompt.attachments} queued />
            </div>
          ))}
          {view.approval && (
            <div className="mt-4">
              <ApprovalCard request={view.approval} sessionId={view.id} />
            </div>
          )}
        </div>
      </div>
      {!pinned && (
        <button
          type="button"
          data-testid="scroll-bottom"
          onClick={() => {
            pinnedRef.current = true;
            setPinned(true);
            scroller.current?.scrollTo({ top: scroller.current.scrollHeight, behavior: 'smooth' });
          }}
          className="absolute bottom-3 left-1/2 inline-flex -translate-x-1/2 items-center gap-1 rounded-full border border-line bg-elevated px-3 py-1 text-xs text-muted shadow-card hover:text-fg"
        >
          <ArrowDown size={13} />
          {t('thread.jumpToBottom')}
        </button>
      )}
    </div>
  );
}
