import { CornerDownRight, FileText, Image as ImageIcon, RotateCcw } from 'lucide-react';
import type { AttachmentRecord } from '../../../shared/protocol';
import { useT } from '../../state/hooks';

export function Attachments({ items }: { items: AttachmentRecord[] }) {
  if (items.length === 0) return null;
  return (
    <div className="mb-1.5 flex flex-wrap justify-end gap-1.5">
      {items.map((item, index) => (
        <span key={index} className="inline-flex max-w-60 items-center gap-1 rounded-md border border-line bg-elevated px-1.5 py-0.5 text-xs text-muted">
          {item.type === 'image' ? <ImageIcon size={12} /> : <FileText size={12} />}
          <span className="truncate">{item.type === 'image' ? item.name || 'image' : item.path}</span>
        </span>
      ))}
    </div>
  );
}

export function UserMessage({
  text,
  attachments,
  queued,
  fixRound,
  onRewind,
}: {
  text: string;
  attachments: AttachmentRecord[];
  queued?: boolean;
  /** A review sent this by itself, the first or second time. */
  fixRound?: number;
  onRewind?: () => void;
}) {
  const t = useT();
  return (
    <div className="group/user flex flex-col items-end" data-testid="user-message">
      <Attachments items={attachments} />
      <div className="flex max-w-[85%] items-start gap-1.5">
        {onRewind && (
          <button
            type="button"
            title={t('thread.rewind')}
            aria-label={t('thread.rewind')}
            onClick={onRewind}
            className="mt-1.5 rounded-md p-1 text-faint opacity-0 group-hover/user:opacity-100 hover:bg-hover hover:text-fg"
          >
            <RotateCcw size={13} />
          </button>
        )}
        <div className={`selectable rounded-2xl rounded-tr-md bg-subtle px-3.5 py-2 whitespace-pre-wrap break-words ${queued ? 'opacity-60' : ''}`}>{text}</div>
      </div>
      {!!fixRound && (
        <span className="mt-1 inline-flex items-center gap-1 text-xs text-faint" data-testid="sent-back">
          <CornerDownRight size={12} />
          {t('review.sentBack', { round: fixRound })}
        </span>
      )}
      {queued && <span className="mt-1 text-xs text-faint">{t('thread.queued')}</span>}
    </div>
  );
}
