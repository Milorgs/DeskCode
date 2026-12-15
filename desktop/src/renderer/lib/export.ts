// A conversation as a Markdown document: who said what, in order, with the
// tools each speaker used as short lists. Thoughts stay out.
import type { Translate } from '../i18n';
import type { SessionView, TimelineItem } from '../state/events';
import { toolLabel } from './tools';

function stamp(date: Date): string {
  const two = (value: number) => String(value).padStart(2, '0');
  return `${date.getFullYear()}-${two(date.getMonth() + 1)}-${two(date.getDate())} ${two(date.getHours())}:${two(date.getMinutes())}`;
}

/** Inline code that survives backticks in the text (CommonMark drops the padding spaces). */
function code(text: string): string {
  return text.includes('`') ? `\`\` ${text} \`\`` : `\`${text}\``;
}

export function conversationMarkdown(view: SessionView, t: Translate, now: Date, modelOf: (profile: string) => string = (profile) => profile): string {
  const summary = view.summary;
  const members = new Map((summary.members ?? []).map((member) => [member.id, member]));
  const out: string[] = [`# ${summary.title || t('sidebar.untitled')}`, ''];
  const facts = [summary.workspace, summary.model, t('export.exported', { time: stamp(now) })].filter(Boolean);
  out.push(`> ${facts.join(' · ')}`, '');
  let speaker: string | null = null;
  let listing = false;
  const block = (...lines: string[]) => {
    if (listing) out.push('');
    listing = false;
    out.push(...lines, '');
  };
  const item = (line: string) => {
    if (!listing && out[out.length - 1] !== '') out.push('');
    listing = true;
    out.push(`- ${line}`);
  };
  const heading = (entry: TimelineItem & { author?: string; authorName?: string }) => {
    const who = entry.author ?? '';
    if (who === speaker) return;
    speaker = who;
    if (!who) {
      block('### DeskCode');
      return;
    }
    const member = members.get(who);
    const name = member?.name || entry.authorName || who;
    const model = member ? modelOf(member.profile) : '';
    block(`### ${model ? t('export.memberHeading', { name, model }) : name}`);
  };
  for (const entry of view.items) {
    switch (entry.type) {
      case 'user': {
        speaker = null;
        block('---', '', `### ${t('export.you')}`, '', entry.text.trim() || '…');
        const files = entry.attachments.map((attachment) => attachment.name || attachment.path || attachment.type);
        if (files.length) block(`*${t('export.attachments', { list: files.join(t('thread.listSep')) })}*`);
        break;
      }
      case 'assistant':
        if (!entry.text.trim()) break;
        heading(entry);
        block(entry.text.trim());
        break;
      case 'tool': {
        heading(entry);
        const label = toolLabel(entry.call, summary.workspace, t);
        item(`${label.mono ? code(label.text) : label.text}${entry.call.status === 'failed' ? t('export.toolFailed') : ''}`);
        break;
      }
      case 'subagent':
        item(t('export.subagent', { agent: entry.agent.agent, summary: entry.agent.summary || entry.agent.prompt || '' }).trim());
        break;
      case 'member_note': {
        const text = t(entry.status === 'failed' ? 'members.failed' : 'members.skipped', { name: entry.authorName });
        block(`*${text}${entry.error ? ` · ${entry.error}` : ''}*`);
        speaker = null;
        break;
      }
      case 'compaction':
        block(`*${t('thread.compaction')}*`);
        break;
      case 'turn_end':
        if (entry.status === 'failed') block(`*${t('thread.turn.failed')}${entry.error ? ` · ${entry.error}` : ''}*`);
        else if (entry.status === 'cancelled') block(`*${t('thread.turn.cancelled')}*`);
        else if (entry.status === 'plan_ready') block(`*${t('thread.turn.plan_ready')}*`);
        break;
      case 'thought':
        break;
    }
  }
  return `${out.join('\n').replace(/\n{3,}/g, '\n\n').trim()}\n`;
}
