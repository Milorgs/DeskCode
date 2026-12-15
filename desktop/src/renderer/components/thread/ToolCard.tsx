import {
  ChevronRight,
  CircleCheck,
  CircleX,
  FilePen,
  FileText,
  Globe,
  ListTodo,
  Search,
  SquareTerminal,
  Wrench,
  Bot,
  Monitor,
  Ban,
} from 'lucide-react';
import { memo, useMemo, useState, type ComponentType } from 'react';
import { looksLikeDiff, diffLines, splitLines, diffStat } from '../../lib/diff';
import { formatDuration } from '../../lib/format';
import { toolLabel, toolName, toolText } from '../../lib/tools';
import type { ToolCallView } from '../../state/events';
import { useT } from '../../state/hooks';
import { Spinner } from '../common/Spinner';
import { DiffView } from './DiffView';

type IconType = ComponentType<{ size?: number; className?: string }>;

function iconFor(call: ToolCallView): IconType {
  const tool = toolName(call);
  if (tool === 'todo_write' || tool === 'submit_plan') return ListTodo;
  if (tool.startsWith('delegate_') || tool === 'subagent_output') return Bot;
  if (tool.startsWith('desktop_')) return Monitor;
  switch (call.kind) {
    case 'read':
      return FileText;
    case 'search':
      return Search;
    case 'edit':
    case 'delete':
    case 'move':
      return FilePen;
    case 'execute':
      return SquareTerminal;
    case 'fetch':
      return Globe;
    default:
      return Wrench;
  }
}

function StatusIcon({ call }: { call: ToolCallView }) {
  if (call.meta.denied) return <Ban size={14} className="text-warning" />;
  if (call.status === 'in_progress' || call.status === 'pending') return <Spinner size={14} className="text-accent" />;
  if (call.status === 'failed') return <CircleX size={14} className="text-danger" />;
  return <CircleCheck size={14} className="text-success" />;
}

export const ToolCard = memo(function ToolCard({ call, workspace }: { call: ToolCallView; workspace: string }) {
  const t = useT();
  const diff = call.content.find((item) => item.type === 'diff');
  const output = toolText(call);
  const unified = !diff && call.kind === 'edit' && looksLikeDiff(output) ? output : undefined;
  const stat = useMemo(() => {
    if (call.meta.added !== undefined || call.meta.removed !== undefined) return { added: call.meta.added ?? 0, removed: call.meta.removed ?? 0 };
    if (diff && diff.type === 'diff') return diffStat(diffLines(splitLines(diff.oldText), splitLines(diff.newText)));
    return null;
  }, [call.meta.added, call.meta.removed, diff]);
  const small = !!stat && stat.added + stat.removed <= 60;
  const [open, setOpen] = useState<boolean | null>(null);
  const expanded = open ?? (!!diff && small && call.status !== 'failed');
  const command = typeof call.input?.command === 'string' ? call.input.command : '';
  const hasDetail = !!diff || !!unified || !!output || (call.kind === 'execute' && !!command);
  const label = toolLabel(call, workspace, t);
  const Icon = iconFor(call);
  const running = call.status === 'in_progress' || call.status === 'pending';

  return (
    <div className="group/tool" data-testid="tool-card" data-tool={toolName(call)} data-status={call.status}>
      <button
        type="button"
        onClick={() => hasDetail && setOpen(!expanded)}
        className={`flex w-full min-w-0 items-center gap-2 rounded-lg px-2 py-1 text-left text-[13px] ${hasDetail ? 'hover:bg-subtle' : ''}`}
      >
        <StatusIcon call={call} />
        <Icon size={14} className="shrink-0 text-muted" />
        <span className={`min-w-0 truncate ${label.mono ? 'font-mono text-[12.5px]' : ''} ${running ? 'text-fg' : 'text-fg/90'}`}>{label.text}</span>
        <span className="ml-auto flex shrink-0 items-center gap-2 pl-2 text-xs text-faint">
          {stat && (stat.added > 0 || stat.removed > 0) && (
            <span className="font-mono">
              <span className="text-diff-add">+{stat.added}</span> <span className="text-diff-del">−{stat.removed}</span>
            </span>
          )}
          {call.meta.denied && <span className="text-warning">{t('tool.denied')}</span>}
          {call.kind === 'execute' && call.meta.running && <span>{t('tool.background')}</span>}
          {call.kind === 'execute' && call.meta.exit_code !== undefined && !call.meta.denied && (
            <span className={call.meta.exit_code === 0 ? '' : 'text-danger'}>{t('tool.exit', { code: call.meta.exit_code })}</span>
          )}
          {call.meta.duration_ms !== undefined && call.meta.duration_ms >= 100 && <span>{formatDuration(call.meta.duration_ms)}</span>}
          {hasDetail && <ChevronRight size={13} className={`transition-transform ${expanded ? 'rotate-90' : ''}`} />}
        </span>
      </button>
      {expanded && (
        <div className="mt-1 mb-2 ml-7">
          {diff && diff.type === 'diff' ? (
            <DiffView oldText={diff.oldText} newText={diff.newText} />
          ) : unified ? (
            <DiffView unified={unified} />
          ) : (
            <div className="selectable overflow-hidden rounded-lg border border-line bg-subtle">
              {call.kind === 'execute' && command && (
                <div className="border-b border-line px-3 py-1.5 font-mono text-[12px] text-muted">$ {command}</div>
              )}
              <pre className="max-h-72 overflow-auto px-3 py-2 font-mono text-[12px] leading-[1.55] whitespace-pre-wrap text-fg/90">
                {output || t('tool.noOutput')}
              </pre>
            </div>
          )}
          {call.meta.truncated && <div className="mt-1 text-xs text-faint">{t('tool.truncated')}</div>}
        </div>
      )}
    </div>
  );
});
