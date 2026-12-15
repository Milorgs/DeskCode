import { useEffect, useState } from 'react';
import { highlight } from '../../lib/highlight';
import { CopyButton } from './CopyButton';

export function CodeBlock({ code, lang }: { code: string; lang: string }) {
  const [rendered, setRendered] = useState<{ code: string; html: string } | null>(null);
  useEffect(() => {
    let cancelled = false;
    // Wait for a pause in streaming before highlighting.
    const timer = setTimeout(() => {
      highlight(code, lang)
        .then((html) => {
          if (!cancelled && html) setRendered({ code, html });
        })
        .catch(() => undefined);
    }, 120);
    return () => {
      cancelled = true;
      clearTimeout(timer);
    };
  }, [code, lang]);
  const html = rendered && rendered.code === code ? rendered.html : null;
  return (
    <div className="code-block group/code overflow-hidden rounded-lg border border-line bg-subtle">
      <div className="flex h-7 items-center justify-between border-b border-line px-3 text-[11px] text-faint">
        <span className="font-mono">{lang || 'text'}</span>
        <CopyButton text={code} className="opacity-0 group-hover/code:opacity-100 focus:opacity-100" />
      </div>
      {html ? (
        <div className="selectable" dangerouslySetInnerHTML={{ __html: html }} />
      ) : (
        <pre>
          <code>{code}</code>
        </pre>
      )}
    </div>
  );
}
