import { Bot, ChevronRight } from 'lucide-react';
import { useState } from 'react';
import type { SubagentEvent } from '../../../shared/protocol';
import { clip, formatTokens } from '../../lib/format';
import { useT } from '../../state/hooks';
import { Spinner } from '../common/Spinner';
import { Markdown } from './Markdown';

export function SubagentCard({ agent }: { agent: SubagentEvent }) {
  const t = useT();
  const [open, setOpen] = useState(false);
  const active = agent.status === 'started' || agent.status === 'running';
  const status =
    agent.status === 'running' && agent.step
      ? t('subagent.running', { step: agent.step, title: clip(agent.title || agent.tool || '', 60) })
      : t(`subagent.${agent.status}`);
  const tone = agent.status === 'failed' ? 'text-danger' : agent.status === 'completed' ? 'text-success' : 'text-muted';
  return (
    <div className="rounded-xl border border-line bg-elevated" data-testid="subagent">
      <button type="button" onClick={() => setOpen(!open)} className="flex w-full items-center gap-2 px-3 py-2 text-left text-[13px]">
        {active ? <Spinner size={14} className="text-accent" /> : <Bot size={14} className={tone} />}
        <span className="font-medium">{t('subagent.label', { agent: agent.agent || 'agent' })}</span>
        {agent.background && <span className="rounded bg-subtle px-1.5 text-[11px] text-muted">{t('subagent.background')}</span>}
        <span className={`min-w-0 truncate text-xs ${tone}`}>{status}</span>
        {agent.tokens ? <span className="ml-auto shrink-0 text-xs text-faint">{t('thread.tokens', { count: formatTokens(agent.tokens) })}</span> : null}
        <ChevronRight size={13} className={`shrink-0 text-faint transition-transform ${open ? 'rotate-90' : ''} ${agent.tokens ? '' : 'ml-auto'}`} />
      </button>
      {open && (
        <div className="space-y-2 border-t border-line px-3 py-2 text-[13px]">
          {agent.prompt && <div className="selectable whitespace-pre-wrap text-muted">{agent.prompt}</div>}
          {agent.summary && <Markdown text={agent.summary} />}
        </div>
      )}
    </div>
  );
}
