import { useMemo, useState, type ReactNode } from 'react';
import { changedSpan, diffLines, parseUnifiedDiff, splitLines, toHunks, toSplitRows, type DiffLine, type Hunk } from '../../lib/diff';
import { useT } from '../../state/hooks';

const LINE_LIMIT = 400;

export type DiffLayout = 'unified' | 'split';

function clean(text: string): string {
  return text.replace(/\r$/, '');
}

/** A line's text with the changed part marked, when its pair is similar enough. */
function Marked({ line, other }: { line?: DiffLine; other?: DiffLine }): ReactNode {
  if (!line) return null;
  const text = clean(line.text);
  if (!other || line.kind === 'equal') return text;
  const before = line.kind === 'delete' ? text : clean(other.text);
  const after = line.kind === 'delete' ? clean(other.text) : text;
  const span = changedSpan(before, after);
  if (!span) return text;
  const [start, endA, endB] = span;
  const end = line.kind === 'delete' ? endA : endB;
  if (end <= start) return text;
  return (
    <>
      {text.slice(0, start)}
      <span className="diff-mark">{text.slice(start, end)}</span>
      {text.slice(end)}
    </>
  );
}

function HunkHeader({ hunk, columns }: { hunk: Hunk; columns: number }) {
  return (
    <tr className="bg-subtle text-faint">
      <td colSpan={columns} className="px-3 py-0.5">
        @@ -{hunk.oldStart},{hunk.oldLines} +{hunk.newStart},{hunk.newLines} @@
      </td>
    </tr>
  );
}

/** Diff with line numbers, from both texts or from diff text; unified or side by side. */
export function DiffView({
  oldText,
  newText,
  unified,
  hunks: given,
  layout = 'unified',
  className = '',
}: {
  oldText?: string | null;
  newText?: string;
  unified?: string;
  hunks?: Hunk[];
  layout?: DiffLayout;
  className?: string;
}) {
  const t = useT();
  const [all, setAll] = useState(false);
  const hunks: Hunk[] = useMemo(
    () => given ?? (unified !== undefined ? parseUnifiedDiff(unified) : toHunks(diffLines(splitLines(oldText), splitLines(newText)), 3)),
    [given, oldText, newText, unified],
  );
  const total = hunks.reduce((sum, hunk) => sum + hunk.lines.length + 1, 0);
  let budget = all ? Number.POSITIVE_INFINITY : LINE_LIMIT;
  const rows: ReactNode[] = [];
  hunks.forEach((hunk, index) => {
    if (budget <= 0) return;
    budget -= 1;
    rows.push(<HunkHeader key={`h${index}`} hunk={hunk} columns={4} />);
    if (layout === 'split') {
      const pairs = toSplitRows(hunk.lines).slice(0, Math.max(0, budget));
      budget -= pairs.length;
      pairs.forEach((pair, row) => {
        const left = pair.left;
        const right = pair.right;
        rows.push(
          <tr key={`${index}-${row}`}>
            <td className={`w-10 select-none px-2 text-right align-top text-faint ${left && left.kind === 'delete' ? 'diff-del' : ''}`}>{left?.oldLine ?? ''}</td>
            <td className={`w-1/2 whitespace-pre-wrap break-all pr-3 align-top ${left ? (left.kind === 'delete' ? 'diff-del' : '') : 'diff-none'}`}>
              <Marked line={left} other={left?.kind === 'delete' ? right : undefined} />
            </td>
            <td className={`w-10 select-none border-l border-line px-2 text-right align-top text-faint ${right && right.kind === 'insert' ? 'diff-add' : ''}`}>
              {right?.newLine ?? ''}
            </td>
            <td className={`w-1/2 whitespace-pre-wrap break-all pr-3 align-top ${right ? (right.kind === 'insert' ? 'diff-add' : '') : 'diff-none'}`}>
              <Marked line={right} other={right?.kind === 'insert' ? left : undefined} />
            </td>
          </tr>,
        );
      });
      return;
    }
    const lines = hunk.lines.slice(0, Math.max(0, budget));
    budget -= lines.length;
    lines.forEach((line, row) => {
      rows.push(
        <tr key={`${index}-${row}`} className={line.kind === 'insert' ? 'diff-add' : line.kind === 'delete' ? 'diff-del' : ''}>
          <td className="w-10 select-none px-2 text-right text-faint">{line.oldLine ?? ''}</td>
          <td className="w-10 select-none px-2 text-right text-faint">{line.newLine ?? ''}</td>
          <td className="diff-sign w-4 select-none text-center">{line.kind === 'insert' ? '+' : line.kind === 'delete' ? '-' : ' '}</td>
          <td className="whitespace-pre pr-4">{clean(line.text)}</td>
        </tr>,
      );
    });
  });
  return (
    <div
      className={`selectable overflow-x-auto rounded-lg border border-line bg-elevated font-mono text-[12px] leading-[1.6] ${className}`}
      data-testid="diff"
      data-layout={layout}
    >
      <table className={`w-full border-collapse ${layout === 'split' ? 'table-fixed' : ''}`}>
        {layout === 'split' && (
          <colgroup>
            <col className="w-10" />
            <col />
            <col className="w-10" />
            <col />
          </colgroup>
        )}
        <tbody>{rows}</tbody>
      </table>
      {!all && total > LINE_LIMIT && (
        <button type="button" className="w-full border-t border-line py-1 text-center font-sans text-xs text-muted hover:bg-hover" onClick={() => setAll(true)}>
          {t('common.more')} ({total - LINE_LIMIT})
        </button>
      )}
    </div>
  );
}
