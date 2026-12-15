import { ChevronDown, ChevronUp, Search, X } from 'lucide-react';
import { useEffect, useRef, useState } from 'react';
import { clearMatches, findMatches, paintMatches } from '../../lib/find';
import { useT } from '../../state/hooks';
import { useUi } from '../../state/ui';
import { IconButton } from '../common/IconButton';

/** Ctrl+F: finds text in the conversation on screen and steps through the matches. */
export function FindBar({ revision }: { revision: unknown }) {
  const t = useT();
  const open = useUi((state) => state.finding);
  const [query, setQuery] = useState('');
  const [found, setFound] = useState<{ ranges: Range[]; current: number }>({ ranges: [], current: 0 });
  const input = useRef<HTMLInputElement>(null);
  const close = () => useUi.setState({ finding: false });

  useEffect(() => {
    if (open) input.current?.select();
    else clearMatches();
  }, [open]);
  useEffect(() => clearMatches, []);

  // Found again as the conversation grows; the place in the list is kept.
  useEffect(() => {
    if (!open) return;
    const timer = setTimeout(() => {
      const thread = document.querySelector('[data-testid="thread"]');
      const ranges = thread ? findMatches(thread, query) : [];
      setFound((before) => ({ ranges, current: Math.min(before.current, Math.max(0, ranges.length - 1)) }));
    }, 80);
    return () => clearTimeout(timer);
  }, [open, query, revision]);

  useEffect(() => {
    if (!open) return;
    paintMatches(found.ranges, found.current);
  }, [open, found]);

  const go = (step: number) => {
    if (found.ranges.length === 0) return;
    const current = (found.current + step + found.ranges.length) % found.ranges.length;
    setFound({ ...found, current });
    found.ranges[current].startContainer.parentElement?.scrollIntoView({ block: 'center' });
  };

  if (!open) return null;
  return (
    <div
      className="fade-in absolute top-2 right-4 z-20 flex items-center gap-1 rounded-xl border border-line bg-elevated py-1 pr-1 pl-2.5 shadow-card"
      data-testid="find-bar"
      onKeyDown={(event) => {
        if (event.key === 'Escape') {
          event.stopPropagation();
          close();
        } else if (event.key === 'Enter' && !event.nativeEvent.isComposing) {
          event.preventDefault();
          go(event.shiftKey ? -1 : 1);
        }
      }}
    >
      <Search size={13} className="text-faint" />
      <input
        ref={input}
        autoFocus
        value={query}
        spellCheck={false}
        placeholder={t('find.placeholder')}
        data-testid="find-input"
        onChange={(event) => {
          setQuery(event.target.value);
          setFound({ ranges: [], current: 0 });
        }}
        className="w-44 bg-transparent px-1 py-1 text-[13px] outline-none placeholder:text-faint"
      />
      <span className="min-w-14 text-right text-xs text-faint tabular-nums" data-testid="find-count">
        {query.trim() ? (found.ranges.length ? `${found.current + 1} / ${found.ranges.length}` : t('find.none')) : ''}
      </span>
      <IconButton label={t('find.previous')} className="h-6 w-6" onClick={() => go(-1)}>
        <ChevronUp size={14} />
      </IconButton>
      <IconButton label={t('find.next')} className="h-6 w-6" onClick={() => go(1)}>
        <ChevronDown size={14} />
      </IconButton>
      <IconButton label={t('common.close')} className="h-6 w-6" onClick={close}>
        <X size={14} />
      </IconButton>
    </div>
  );
}
