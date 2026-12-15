import { Bot, Copy, Plug, Server } from 'lucide-react';
import { useEffect, useState, type ReactNode } from 'react';
import type { McpServerStatus, UsageCounts } from '../../../shared/protocol';
import { formatTokens, tildePath } from '../../lib/format';
import type { SessionView } from '../../state/events';
import { useT } from '../../state/hooks';
import { useStore } from '../../state/store';
import { Spinner } from '../common/Spinner';

function Section({ title, icon, children, testId }: { title: string; icon?: ReactNode; children: ReactNode; testId?: string }) {
  return (
    <section className="space-y-2 border-b border-line px-4 py-3.5" data-testid={testId}>
      <h3 className="flex items-center gap-1.5 text-xs font-semibold text-muted">
        {icon}
        {title}
      </h3>
      {children}
    </section>
  );
}

function Row({ label, children, copy }: { label: string; children: ReactNode; copy?: string }) {
  const t = useT();
  return (
    <div className="flex items-baseline gap-3 text-[13px]">
      <span className="w-20 shrink-0 text-muted">{label}</span>
      <span className="selectable min-w-0 flex-1 break-words">{children}</span>
      {copy && (
        <button type="button" title={t('common.copy')} onClick={() => void window.desk.copyText(copy)} className="shrink-0 text-faint hover:text-fg">
          <Copy size={12} />
        </button>
      )}
    </div>
  );
}

/** A path that may wrap after each slash rather than mid-name. */
function PathText({ path }: { path: string }) {
  const parts = path.split('/');
  return (
    <>
      {parts.map((part, index) => (
        <span key={index}>
          {part}
          {index < parts.length - 1 && (
            <>
              /<wbr />
            </>
          )}
        </span>
      ))}
    </>
  );
}

function UsageTable({ turn, session }: { turn: UsageCounts; session: UsageCounts }) {
  const t = useT();
  const rows: [string, keyof UsageCounts][] = [
    [t('inspector.input'), 'input'],
    [t('inspector.output'), 'output'],
    [t('inspector.cache'), 'cache_read'],
    [t('inspector.total'), 'total'],
  ];
  return (
    <table className="w-full text-[13px]">
      <thead>
        <tr className="text-xs text-faint">
          <th className="pb-1 text-left font-normal" />
          <th className="pb-1 text-right font-normal">{t('inspector.turn')}</th>
          <th className="pb-1 text-right font-normal">{t('inspector.sessionTotal')}</th>
        </tr>
      </thead>
      <tbody>
        {rows.map(([label, key]) => (
          <tr key={key}>
            <td className="py-0.5 text-muted">{label}</td>
            <td className="py-0.5 text-right font-mono text-[12px]">{formatTokens(Number(turn[key] ?? 0))}</td>
            <td className="py-0.5 text-right font-mono text-[12px]">{formatTokens(Number(session[key] ?? 0))}</td>
          </tr>
        ))}
      </tbody>
    </table>
  );
}

const MCP_STATE: Record<string, string> = {
  connected: 'bg-success',
  not_started: 'bg-faint',
  not_connected: 'bg-danger',
  disabled: 'bg-line-strong',
};

export function InspectorPanel({ view }: { view: SessionView | null }) {
  const t = useT();
  const home = useStore((state) => state.platform?.home ?? '');
  const daemon = useStore((state) => state.daemon);
  const providers = useStore((state) => state.providers);
  const [mcp, setMcp] = useState<McpServerStatus[] | null>(null);
  const [mcpError, setMcpError] = useState('');
  const id = view?.id;

  useEffect(() => {
    let cancelled = false;
    setMcp(null);
    void window.desk.mcpStatus(id).then((result) => {
      if (cancelled) return;
      if (result.ok) setMcp(result.data.servers);
      else {
        setMcp([]);
        setMcpError(result.error);
      }
    });
    return () => {
      cancelled = true;
    };
  }, [id]);

  const summary = view?.summary;
  const provider = providers?.providers.find((item) => item.name === summary?.profile);
  const subagents = view ? view.items.flatMap((item) => (item.type === 'subagent' ? [item.agent] : [])) : [];
  const context = summary?.context_percent ?? -1;

  return (
    <div className="h-full overflow-y-auto" data-testid="inspector-panel">
      {summary ? (
        <>
          <Section title={t('inspector.session')}>
            <Row label={t('inspector.title')}>{summary.title || t('sidebar.untitled')}</Row>
            {summary.conversation_id && (
              <Row label={t('inspector.conversation')} copy={summary.conversation_id}>
                <span className="font-mono text-[12px]">{summary.conversation_id}</span>
              </Row>
            )}
            <Row label={t('inspector.workspace')} copy={summary.workspace}>
              <PathText path={tildePath(summary.workspace, home)} />
            </Row>
            {summary.branch && <Row label={t('inspector.branch')}>{summary.branch}</Row>}
            <Row label={t('inspector.model')}>
              <span data-testid="inspector-model">{summary.model || provider?.model || summary.profile || '—'}</span>
              {summary.profile && <span className="ml-1.5 text-xs text-muted">{summary.profile}</span>}
              {summary.reasoning_effort && <span className="ml-1.5 text-xs text-muted">· {summary.reasoning_effort}</span>}
            </Row>
            <Row label={t('inspector.mode')}>
              {t(`mode.${summary.mode}`)} · {summary.no_net ? t('composer.noNet') : t('composer.net')}
            </Row>
          </Section>
          <Section title={t('inspector.usage')} testId="inspector-usage">
            <div className="space-y-1">
              <div className="flex justify-between text-[13px]">
                <span className="text-muted">{t('inspector.context')}</span>
                <span>{context >= 0 ? `${context}%` : t('inspector.contextUnknown')}</span>
              </div>
              {context >= 0 && (
                <div className="h-1.5 overflow-hidden rounded-full bg-subtle">
                  <div
                    className={`h-full rounded-full ${context >= 85 ? 'bg-danger' : context >= 60 ? 'bg-warning' : 'bg-accent'}`}
                    style={{ width: `${Math.min(100, context)}%` }}
                  />
                </div>
              )}
              {provider?.context_window ? (
                <div className="text-right text-xs text-faint">{t('inspector.window', { tokens: formatTokens(provider.context_window) })}</div>
              ) : null}
            </div>
            <UsageTable turn={summary.usage.turn} session={summary.usage.session} />
            {summary.usage.cost_label && <Row label={t('inspector.cost')}>{summary.usage.cost_label}</Row>}
          </Section>
          <Section title={t('inspector.subagents')} icon={<Bot size={13} />} testId="inspector-subagents">
            {subagents.length === 0 ? (
              <div className="text-[13px] text-faint">{t('inspector.noSubagents')}</div>
            ) : (
              <ul className="space-y-1.5">
                {subagents.map((agent) => (
                  <li key={agent.agent_id} className="text-[13px]">
                    <div className="flex items-center gap-2">
                      <span className="font-medium">{agent.agent}</span>
                      <span className="text-xs text-muted">
                        {agent.status === 'running' ? t('subagent.running', { step: agent.step ?? 0, title: agent.title ?? '' }) : t(`subagent.${agent.status}`)}
                      </span>
                      {agent.tokens ? <span className="ml-auto text-xs text-faint">{formatTokens(agent.tokens)}</span> : null}
                    </div>
                    {(agent.summary || agent.prompt) && <div className="line-clamp-2 text-xs text-muted">{agent.summary || agent.prompt}</div>}
                  </li>
                ))}
              </ul>
            )}
          </Section>
        </>
      ) : (
        <div className="border-b border-line p-6 text-center text-[13px] text-muted">{t('inspector.noSession')}</div>
      )}
      <Section title={t('inspector.mcp')} icon={<Plug size={13} />} testId="inspector-mcp">
        {mcp === null ? (
          <Spinner size={14} />
        ) : mcp.length === 0 ? (
          <div className="text-[13px] text-faint">{mcpError || t('inspector.noMcp')}</div>
        ) : (
          <ul className="space-y-1.5">
            {mcp.map((server) => (
              <li key={server.name} className="flex items-center gap-2 text-[13px]" title={server.host ?? ''}>
                <span className={`h-2 w-2 shrink-0 rounded-full ${MCP_STATE[server.status] ?? 'bg-faint'}`} />
                <span className="min-w-0 flex-1 truncate">{server.name}</span>
                <span className="shrink-0 text-xs text-muted">
                  {server.transport}
                  {server.tools !== undefined ? ` · ${t('inspector.tools', { count: server.tools })}` : ''}
                </span>
              </li>
            ))}
          </ul>
        )}
      </Section>
      <Section title={t('inspector.service')} icon={<Server size={13} />} testId="inspector-service">
        <Row label={t('inspector.connection')}>{daemon.mode === 'managed' ? t('inspector.managed') : t('inspector.external')}</Row>
        {daemon.url && <Row label={t('inspector.address')}>{daemon.url}</Row>}
        {daemon.version && (
          <Row label={t('inspector.version')}>
            desk {daemon.version}
            {daemon.protocol ? ` · ${t('inspector.protocol', { version: daemon.protocol })}` : ''}
          </Row>
        )}
        {daemon.bin && (
          <Row label={t('inspector.engine')}>
            <span data-testid="inspector-engine" data-source={daemon.source ?? ''}>
              <PathText path={tildePath(daemon.bin, home)} />
              {daemon.source && <span className="ml-1.5 text-xs text-muted">{t(`engine.${daemon.source}`)}</span>}
            </span>
          </Row>
        )}
      </Section>
    </div>
  );
}
