import type { Element, ElementContent } from 'hast';
import { memo } from 'react';
import ReactMarkdown, { type Components } from 'react-markdown';
import remarkGfm from 'remark-gfm';
import { CodeBlock } from './CodeBlock';

function textOf(node: ElementContent | Element | undefined): string {
  if (!node) return '';
  if (node.type === 'text') return node.value;
  if (node.type === 'element') return node.children.map(textOf).join('');
  return '';
}

const components: Components = {
  a: ({ href, children }) => (
    <a
      href={href}
      title={href}
      onClick={(event) => {
        event.preventDefault();
        if (href) void window.desk.openExternal(href);
      }}
    >
      {children}
    </a>
  ),
  pre: ({ node }) => {
    const code = node?.children.find((child): child is Element => child.type === 'element' && child.tagName === 'code');
    const classes = code?.properties?.className;
    const language = Array.isArray(classes) ? classes.map(String).find((name) => name.startsWith('language-')) : undefined;
    return <CodeBlock code={textOf(code).replace(/\n$/, '')} lang={language ? language.slice(9) : ''} />;
  },
  // Remote images are never loaded; show what they are instead.
  img: ({ alt, src }) => <span className="text-muted">[{alt || src || 'image'}]</span>,
};

const plugins = [remarkGfm];

export const Markdown = memo(function Markdown({ text, streaming }: { text: string; streaming?: boolean }) {
  return (
    <div className={`markdown selectable ${streaming ? 'streaming-caret' : ''}`}>
      <ReactMarkdown remarkPlugins={plugins} components={components}>
        {text}
      </ReactMarkdown>
    </div>
  );
});
