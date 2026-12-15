import { Brain, ChevronRight } from 'lucide-react';
import { useEffect, useRef, useState } from 'react';
import { formatDuration } from '../../lib/format';
import type { TimelineItem } from '../../state/events';
import { useT } from '../../state/hooks';

type Thought = Extract<TimelineItem, { type: 'thought' }>;

export function ThoughtBlock({ item }: { item: Thought }) {
  const t = useT();
  const [open, setOpen] = useState(false);
  const body = useRef<HTMLDivElement>(null);
  const duration = item.startedAt !== null && item.endedAt !== null ? formatDuration(item.endedAt - item.startedAt) : '';
  const label = item.streaming ? t('thread.thinking') : duration ? t('thread.thought', { duration }) : t('thread.thoughtShort');
  const shown = open || item.streaming;
  useEffect(() => {
    if (item.streaming && body.current) body.current.scrollTop = body.current.scrollHeight;
  }, [item.text, item.streaming]);
  return (
    <div className="text-[13px]" data-testid="thought">
      <button type="button" onClick={() => setOpen(!open)} className="flex items-center gap-1.5 rounded-md py-0.5 text-muted hover:text-fg">
        <Brain size={14} />
        <span className={item.streaming ? 'shimmer' : ''}>{label}</span>
        <ChevronRight size={13} className={`transition-transform ${shown ? 'rotate-90' : ''}`} />
      </button>
      {shown && (
        <div ref={body} className="selectable mt-1 max-h-56 overflow-y-auto whitespace-pre-wrap border-l-2 border-line pl-3 text-muted">
          {item.text}
        </div>
      )}
    </div>
  );
}
