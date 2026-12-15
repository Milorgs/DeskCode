// Which events deserve a desktop notification, and what it says.
import type { StreamEvent, Verdict } from '../../shared/protocol';
import type { Translate } from '../i18n';
import type { SessionView } from '../state/events';

export interface Notice {
  title: string;
  body: string;
}

function firstLine(text: string, max = 160): string {
  const line = text.split('\n').find((part) => part.trim()) ?? '';
  return line.length > max ? `${line.slice(0, max - 1)}…` : line.trim();
}

/** What the last review of the turn that just ended said, if anyone reviewed it. */
function lastVerdict(view: SessionView | undefined): Verdict | undefined {
  const item = view?.items.findLast((entry) => entry.type === 'user' || (entry.type === 'assistant' && !!entry.verdict));
  return item?.type === 'assistant' ? item.verdict : undefined;
}

/**
 * The notification for an event: a turn that ended (except one the user
 * stopped) or an approval to give. Null for everything else.
 */
export function noticeFor(event: StreamEvent, view: SessionView | undefined, t: Translate): Notice | null {
  const data = (event.data ?? {}) as Record<string, unknown>;
  const title = view?.summary.title || t('app.name');
  const str = (value: unknown) => (typeof value === 'string' ? value : '');
  if (event.event === 'turn_done') {
    // Sent back by a review: the work goes on, so there is nothing to say yet.
    if (data.fix_round) return null;
    switch (data.status) {
      case 'completed': {
        const verdict = lastVerdict(view);
        if (verdict) return { title, body: t(verdict === 'pass' ? 'notify.reviewPassed' : 'notify.reviewChanges') };
        const table = view?.items.findLast((item) => item.type === 'discussion' || item.type === 'user');
        return { title, body: t(table?.type === 'discussion' ? 'notify.discussed' : 'notify.done') };
      }
      case 'plan_ready':
        return { title, body: t('notify.plan') };
      case 'failed': {
        const error = firstLine(str(data.error));
        return { title, body: error ? t('notify.failedWith', { error }) : t('notify.failed') };
      }
      default:
        return null;
    }
  }
  if (event.event === 'permission_request') {
    const what = firstLine(str(data.title) || str(data.description), 120) || t('approval.title.other');
    const name = str(data.author_name);
    return { title, body: name ? t('notify.approvalBy', { name, what }) : t('notify.approval', { what }) };
  }
  return null;
}
