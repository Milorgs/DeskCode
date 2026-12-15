import { ChevronRight, Telescope } from 'lucide-react';
import { useState } from 'react';
import type { DisplayBlock } from '../../state/timeline';
import { useT } from '../../state/hooks';
import { Spinner } from '../common/Spinner';
import { ThoughtBlock } from './ThoughtBlock';
import { ToolCard } from './ToolCard';

type Explore = Extract<DisplayBlock, { type: 'explore' }>;

export function ExploreGroup({ block, workspace }: { block: Explore; workspace: string }) {
  const t = useT();
  const [open, setOpen] = useState(false);
  const parts: string[] = [];
  if (block.files > 0) parts.push(t('thread.files', { count: block.files }));
  if (block.searches > 0) parts.push(t('thread.searches', { count: block.searches }));
  const summary = parts.join(t('thread.listSep'));
  return (
    <div data-testid="explore-group">
      <button type="button" onClick={() => setOpen(!open)} className="flex items-center gap-2 rounded-lg px-2 py-1 text-[13px] text-muted hover:bg-subtle hover:text-fg">
        {block.running ? <Spinner size={14} className="text-accent" /> : <Telescope size={14} />}
        <span>{block.running ? t('thread.exploring', { summary }) : t('thread.explored', { summary })}</span>
        {block.failed > 0 && <span className="text-xs text-danger">{t('thread.failedCount', { count: block.failed })}</span>}
        <ChevronRight size={13} className={`transition-transform ${open ? 'rotate-90' : ''}`} />
      </button>
      {open && (
        <div className="ml-4 border-l border-line pl-2">
          {block.items.map((item) =>
            item.type === 'tool' ? (
              <ToolCard key={item.key} call={item.call} workspace={workspace} />
            ) : item.type === 'thought' ? (
              <div key={item.key} className="px-2 py-0.5">
                <ThoughtBlock item={item} />
              </div>
            ) : null,
          )}
        </div>
      )}
    </div>
  );
}
