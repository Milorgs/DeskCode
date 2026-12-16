import { ArrowUp, AtSign, FileText, Globe, GlobeLock, MessagesSquare, Paperclip, Slash, Square, X } from 'lucide-react';
import { useEffect, useLayoutEffect, useMemo, useRef, useState, type ClipboardEvent, type KeyboardEvent } from 'react';
import type { Mode, PromptAttachment } from '../../../shared/protocol';
import { IMAGE_TYPES, insertWords, mentionOf } from '../../lib/attach';
import { formatTokens } from '../../lib/format';
import { SHORTCUTS } from '../../lib/shortcuts';
import { SEAT_LIMIT } from '../../lib/seats';
import { useSeats, useT } from '../../state/hooks';
import {
  activeView,
  activeWorkspace,
  cancel,
  compact,
  composerKey,
  ensureSession,
  openTable,
  sendPrompt,
  setComposer,
  setMode,
  startDiscussion,
  startDraft,
  toast,
  toggleNetwork,
  useStore,
} from '../../state/store';
import { openPalette, openRewind, useUi } from '../../state/ui';
import { TableBar } from '../discussion/TableBar';
import { MemberAvatar } from '../members/MemberAvatar';
import { MODE_CYCLE, ModeMenu } from './ModeMenu';
import { ModelMenu } from './ModelMenu';
import { PlanBar } from './PlanBar';

interface ImageAttachment {
  id: number;
  name: string;
  data: string;
  url: string;
}

interface Suggestion {
  kind: 'member' | 'file' | 'builtin' | 'skill' | 'command';
  name: string;
  detail: string;
  /** A member's id; '' for DeskCode. */
  id?: string;
}

type MenuState = { kind: 'file' | 'command'; query: string; start: number } | null;

/** Built-in commands the desktop app runs itself (serve lists them in /api/commands). */
const BUILTINS = ['compact', 'rewind', 'model', 'plan', 'clear'];

const IMAGE_LIMIT = 5 * 1024 * 1024;
let attachmentSeq = 0;

function readImage(file: File): Promise<ImageAttachment> {
  return new Promise((resolve, reject) => {
    const reader = new FileReader();
    reader.onerror = () => reject(reader.error);
    reader.onload = () => {
      const url = String(reader.result);
      resolve({ id: ++attachmentSeq, name: file.name || 'image', data: url.slice(url.indexOf(',') + 1), url });
    };
    reader.readAsDataURL(file);
  });
}

function ContextRing({ percent }: { percent: number }) {
  const value = Math.max(0, Math.min(100, percent));
  const radius = 7;
  const circumference = 2 * Math.PI * radius;
  const tone = value >= 85 ? 'var(--danger)' : value >= 65 ? 'var(--warning)' : 'var(--accent)';
  return (
    <svg width="18" height="18" viewBox="0 0 18 18" aria-hidden>
      <circle cx="9" cy="9" r={radius} fill="none" stroke="var(--line-strong)" strokeWidth="2" />
      <circle
        cx="9"
        cy="9"
        r={radius}
        fill="none"
        stroke={tone}
        strokeWidth="2"
        strokeDasharray={circumference}
        strokeDashoffset={circumference * (1 - value / 100)}
        strokeLinecap="round"
        transform="rotate(-90 9 9)"
      />
    </svg>
  );
}

/** hero: the start screen's composer, in the middle of the page, with room to write. */
export function Composer({ hero = false }: { hero?: boolean }) {
  const t = useT();
  const view = useStore(activeView);
  const draft = useStore((state) => state.draft);
  const key = useStore(composerKey);
  const text = useStore((state) => state.composer[key] ?? '');
  const commands = useStore((state) => state.commands);
  const ready = useStore((state) => state.daemon.state === 'ready');
  const [images, setImages] = useState<ImageAttachment[]>([]);
  const [menu, setMenu] = useState<MenuState>(null);
  const [files, setFiles] = useState<string[]>([]);
  const [selected, setSelected] = useState(0);
  const [sending, setSending] = useState(false);
  const [dropping, setDropping] = useState(false);
  const table = useUi((state) => state.table);
  const seats = useSeats();
  const taking = seats.filter((seat) => seat.on).length;
  const enough = taking >= 2 && taking <= SEAT_LIMIT;
  const input = useRef<HTMLTextAreaElement>(null);
  const picker = useRef<HTMLInputElement>(null);

  const mode: Mode = view?.summary.mode ?? draft?.mode ?? 'ask';
  const noNet = view?.summary.no_net ?? draft?.noNet ?? false;
  const running = !!view && (view.running.length > 0 || view.summary.running);
  const enabled = ready && (!!view ? !view.closed : !!draft?.workspace);
  const profile = view?.summary.profile || draft?.profile || '';

  useLayoutEffect(() => {
    const element = input.current;
    if (!element) return;
    element.style.height = 'auto';
    element.style.height = `${Math.min(element.scrollHeight, Math.round(window.innerHeight * 0.4))}px`;
  }, [text]);

  const previousKey = useRef(key);
  useEffect(() => {
    input.current?.focus();
    const promotion = useStore.getState().lastPromotion;
    const promoted = promotion && promotion.from === previousKey.current && promotion.to === key;
    previousKey.current = key;
    // A draft turning into its session keeps what is being typed.
    if (promoted) return;
    setImages([]);
    setMenu(null);
    useUi.setState({ table: null });
  }, [key]);

  // @ completes workspace files, which needs a session.
  useEffect(() => {
    if (menu?.kind !== 'file') return;
    let cancelled = false;
    const timer = setTimeout(async () => {
      const id = await ensureSession();
      if (!id || cancelled) return;
      const result = await window.desk.files(id, menu.query, 30);
      if (!cancelled && result.ok) {
        setFiles(result.data.files);
        setSelected(0);
      }
    }, 60);
    return () => {
      cancelled = true;
      clearTimeout(timer);
    };
  }, [menu?.kind, menu?.query, view?.id]);

  const members = view?.summary.members;
  const suggestions: Suggestion[] = useMemo(() => {
    if (!menu) return [];
    if (menu.kind === 'file') {
      // With members in the conversation, @ names them before files.
      const query = menu.query.toLowerCase();
      const people: Suggestion[] =
        members && members.length > 0
          ? [
              { kind: 'member' as const, name: 'DeskCode', detail: view?.summary.model ?? '', id: '' },
              ...members.map((member) => ({ kind: 'member' as const, name: member.name, detail: t(`members.permission.${member.permission}`), id: member.id })),
            ].filter((person) => person.name.toLowerCase().startsWith(query))
          : [];
      return [...people, ...files.map((name) => ({ kind: 'file' as const, name, detail: '' }))];
    }
    const query = menu.query.toLowerCase();
    const builtin: Suggestion[] = (commands?.builtin ?? BUILTINS).flatMap((entry) => {
      const name = typeof entry === 'string' ? entry : entry.name;
      if (!BUILTINS.includes(name)) return [];
      return [{ kind: 'builtin' as const, name, detail: t(`command.${name}` as 'command.compact') }];
    });
    const skills: Suggestion[] = (commands?.skills ?? [])
      .filter((skill) => !skill.shadowed)
      .map((skill) => ({ kind: 'skill' as const, name: skill.name, detail: skill.description ?? '' }));
    const custom: Suggestion[] = (commands?.commands ?? []).map((command) => ({
      kind: 'command' as const,
      name: command.name,
      detail: (command as { summary?: string }).summary ?? command.description ?? '',
    }));
    return [...builtin, ...custom, ...skills].filter((item) => item.name.toLowerCase().includes(query)).slice(0, 40);
  }, [menu, files, commands, members, view?.summary.model, t]);

  const update = (value: string, caret: number) => {
    setComposer(key, value);
    const before = value.slice(0, caret);
    const mention = /(^|\s)@([^\s@]*)$/.exec(before);
    if (mention) {
      setMenu({ kind: 'file', query: mention[2], start: caret - mention[2].length - 1 });
      return;
    }
    const slash = /^\/([^\s]*)$/.exec(before);
    if (slash && !value.slice(caret).trim()) {
      setMenu({ kind: 'command', query: slash[1], start: 0 });
      setSelected(0);
      return;
    }
    setMenu(null);
  };

  const runBuiltin = (name: string): boolean => {
    const state = useStore.getState();
    const current = activeView(state);
    switch (name) {
      case 'compact':
        if (current) void compact(current.id);
        return true;
      case 'plan':
        void setMode('plan');
        return true;
      case 'clear': {
        const workspace = current?.summary.workspace || state.draft?.workspace;
        if (workspace) startDraft(workspace);
        return true;
      }
      case 'rewind':
        if (current) openRewind(current.id, null);
        return true;
      case 'model':
        openPalette('model ');
        return true;
      default:
        return false;
    }
  };

  const accept = (item: Suggestion) => {
    const element = input.current;
    if (!menu || !element) return;
    if (item.kind === 'file' || item.kind === 'member') {
      const caret = element.selectionStart;
      const token = item.name.includes(' ') ? `@"${item.name}" ` : `@${item.name} `;
      const next = text.slice(0, menu.start) + token + text.slice(caret);
      setComposer(key, next);
      setMenu(null);
      requestAnimationFrame(() => {
        const position = menu.start + token.length;
        element.setSelectionRange(position, position);
      });
      return;
    }
    if (item.kind === 'builtin') {
      setComposer(key, '');
      setMenu(null);
      runBuiltin(item.name);
      return;
    }
    setComposer(key, `/${item.name} `);
    setMenu(null);
  };

  const submit = async () => {
    const value = text.trim();
    if ((!value && images.length === 0) || !enabled || sending) return;
    const builtin = /^\/(\w+)$/.exec(value);
    if (builtin && BUILTINS.includes(builtin[1]) && images.length === 0) {
      setComposer(key, '');
      runBuiltin(builtin[1]);
      return;
    }
    // A discussion needs at least two who speak.
    if (table && !enough) return;
    const attachments: PromptAttachment[] = images.map((image) => ({ type: 'image', data: image.data, name: image.name }));
    const sentKey = key;
    const sentImages = images;
    setComposer(sentKey, '');
    setImages([]);
    setMenu(null);
    setSending(true);
    const ok = table ? await startDiscussion(value, attachments, seats, table.rounds) : await sendPrompt(value, attachments);
    setSending(false);
    if (ok) {
      // What comes after the discussion goes to DeskCode again.
      if (table) useUi.setState({ table: null });
      return;
    }
    // Give the text back so nothing typed is lost; the new conversation may
    // have become a session meanwhile, with a composer of its own.
    const state = useStore.getState();
    const target = state.lastPromotion?.from === sentKey && composerKey(state) === state.lastPromotion.to ? state.lastPromotion.to : sentKey;
    if (!(state.composer[target] ?? '')) setComposer(target, value);
    setImages(sentImages);
  };

  /** Images are attached; files of the workspace become @mentions at the caret. */
  const attach = (list: readonly File[]) => {
    const workspace = activeWorkspace(useStore.getState());
    const mentions: string[] = [];
    for (const file of list) {
      if (IMAGE_TYPES.includes(file.type)) {
        if (file.size > IMAGE_LIMIT) {
          toast('error', t('composer.imageTooLarge'));
          continue;
        }
        void readImage(file).then((image) =>
          setImages((shown) => {
            if (shown.length >= 8) {
              toast('error', t('composer.attachmentLimit'));
              return shown;
            }
            return [...shown, image];
          }),
        );
        continue;
      }
      const mention = mentionOf(window.desk.pathOf(file), workspace);
      if (mention) mentions.push(mention);
      else toast('error', t('composer.fileOutside', { name: file.name }));
    }
    const element = input.current;
    if (mentions.length === 0 || !element) return;
    const typed = useStore.getState().composer[key] ?? '';
    const next = insertWords(typed, Math.min(element.selectionStart ?? typed.length, typed.length), mentions.join(' '));
    setComposer(key, next.text);
    requestAnimationFrame(() => {
      element.focus();
      element.setSelectionRange(next.caret, next.caret);
    });
  };

  // Files may be dropped anywhere on the window. The latest attach is kept in
  // a ref, so the listeners are set once.
  const attachLatest = useRef(attach);
  attachLatest.current = attach;
  useEffect(() => {
    if (!enabled) return;
    const carriesFiles = (event: DragEvent) => Array.from(event.dataTransfer?.types ?? []).includes('Files');
    const over = (event: DragEvent) => {
      if (!carriesFiles(event)) return;
      event.preventDefault();
      if (event.dataTransfer) event.dataTransfer.dropEffect = 'copy';
      setDropping(true);
    };
    const leave = (event: DragEvent) => {
      // Left the window rather than moved on to another element.
      if (event.relatedTarget === null) setDropping(false);
    };
    const drop = (event: DragEvent) => {
      setDropping(false);
      if (!carriesFiles(event)) return;
      event.preventDefault();
      attachLatest.current(Array.from(event.dataTransfer?.files ?? []).slice(0, 8));
    };
    window.addEventListener('dragover', over);
    window.addEventListener('dragleave', leave);
    window.addEventListener('drop', drop);
    return () => {
      window.removeEventListener('dragover', over);
      window.removeEventListener('dragleave', leave);
      window.removeEventListener('drop', drop);
    };
  }, [enabled]);

  const onKeyDown = (event: KeyboardEvent<HTMLTextAreaElement>) => {
    // Keys that confirm an input method's candidate belong to the IME.
    if (event.nativeEvent.isComposing || event.keyCode === 229) return;
    if (menu && suggestions.length > 0) {
      if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
        event.preventDefault();
        const step = event.key === 'ArrowDown' ? 1 : -1;
        setSelected((index) => (index + step + suggestions.length) % suggestions.length);
        return;
      }
      if (event.key === 'Enter' || event.key === 'Tab') {
        event.preventDefault();
        accept(suggestions[Math.min(selected, suggestions.length - 1)]);
        return;
      }
    }
    if (menu && event.key === 'Escape') {
      event.preventDefault();
      setMenu(null);
      return;
    }
    if (event.key === 'Tab' && event.shiftKey) {
      event.preventDefault();
      const index = MODE_CYCLE.indexOf(mode);
      void setMode(MODE_CYCLE[(index + 1) % MODE_CYCLE.length]);
      return;
    }
    if (event.key === 'Enter' && !event.shiftKey && !event.altKey && !event.ctrlKey) {
      event.preventDefault();
      void submit();
      return;
    }
    if (event.key === 'Escape' && running && !view?.approval) {
      event.preventDefault();
      void cancel();
    }
  };

  const onPaste = (event: ClipboardEvent<HTMLTextAreaElement>) => {
    const pasted = Array.from(event.clipboardData.items)
      .filter((item) => item.kind === 'file')
      .map((item) => item.getAsFile())
      .filter((file): file is File => !!file);
    if (pasted.length === 0) return;
    event.preventDefault();
    attach(pasted);
  };

  const usage = view?.summary.usage;
  const percent = view?.summary.context_percent ?? -1;

  return (
    <div className={`shrink-0 px-6 ${hero ? '' : 'pb-4'}`} data-testid="composer" data-hero={hero || undefined}>
      <div className="mx-auto w-full max-w-3xl">
        {view && <PlanBar entries={view.plan} />}
        <div
          className={`@container relative rounded-2xl border bg-elevated shadow-card ${dropping || table ? 'border-accent/60' : 'border-line-strong focus-within:border-accent/60'}`}
          data-tour="composer"
        >
          {dropping && (
            <div
              className="pointer-events-none absolute inset-0 z-20 flex items-center justify-center rounded-2xl border-2 border-dashed border-accent bg-elevated/90 text-[13.5px] font-medium text-accent"
              data-testid="drop-hint"
            >
              {t('composer.dropHere')}
            </div>
          )}
          {table && <TableBar seats={seats} rounds={table.rounds} />}
          {menu && (menu.kind === 'command' || suggestions.length > 0 || !!view) && (
            <div
              className={`absolute right-0 left-0 z-30 max-h-72 overflow-y-auto rounded-xl border border-line bg-elevated p-1 shadow-card ${hero ? 'top-full mt-2' : 'bottom-full mb-2'}`}
              data-testid="suggestions"
            >
              {suggestions.length === 0 && (
                <div className="px-3 py-2 text-[13px] text-muted">{menu.kind === 'file' ? t('composer.noFiles') : t('composer.noCommands')}</div>
              )}
              {suggestions.map((item, index) => (
                <button
                  key={`${item.kind}:${item.name}`}
                  type="button"
                  onMouseDown={(event) => {
                    event.preventDefault();
                    accept(item);
                  }}
                  onMouseEnter={() => setSelected(index)}
                  className={`flex w-full items-center gap-2.5 rounded-lg px-2.5 py-1.5 text-left text-[13px] ${index === selected ? 'bg-hover' : ''}`}
                >
                  {item.kind === 'member' ? (
                    <MemberAvatar id={item.id || undefined} name={item.name} size={18} main={!item.id} />
                  ) : item.kind === 'file' ? (
                    <FileText size={14} className="shrink-0 text-muted" />
                  ) : (
                    <Slash size={14} className="shrink-0 text-muted" />
                  )}
                  <span className={`shrink-0 ${item.kind === 'file' ? 'font-mono text-[12.5px]' : 'font-medium'}`} data-testid={item.kind === 'member' ? 'suggestion-member' : undefined}>
                    {item.kind === 'file' ? item.name : item.kind === 'member' ? `@${item.name}` : `/${item.name}`}
                  </span>
                  {item.kind === 'member' && <span className="min-w-0 flex-1 truncate text-xs text-muted">{item.detail}</span>}
                  {item.kind !== 'file' && item.kind !== 'member' && (
                    <span className="min-w-0 flex-1 truncate text-xs text-muted">
                      {item.kind === 'builtin' ? t('command.builtin') : item.kind === 'skill' ? t('command.skill') : t('command.custom')}
                      {item.detail ? ` · ${item.detail}` : ''}
                    </span>
                  )}
                </button>
              ))}
            </div>
          )}
          {images.length > 0 && (
            <div className="flex flex-wrap gap-2 px-3 pt-3">
              {images.map((image) => (
                <div key={image.id} className="group/img relative h-14 w-14 overflow-hidden rounded-lg border border-line">
                  <img src={image.url} alt={image.name} className="h-full w-full object-cover" />
                  <button
                    type="button"
                    aria-label={t('composer.removeAttachment')}
                    onClick={() => setImages((list) => list.filter((item) => item.id !== image.id))}
                    className="absolute top-0.5 right-0.5 rounded-full bg-black/55 p-0.5 text-white hover:bg-black/80"
                  >
                    <X size={11} />
                  </button>
                </div>
              ))}
            </div>
          )}
          <textarea
            ref={input}
            data-testid="composer-input"
            rows={1}
            value={text}
            disabled={!enabled}
            spellCheck={false}
            placeholder={table ? t('discussion.placeholder') : running ? t('composer.placeholderRunning') : t('composer.placeholder')}
            onChange={(event) => update(event.target.value, event.target.selectionStart)}
            onKeyDown={onKeyDown}
            onPaste={onPaste}
            onBlur={() => setTimeout(() => setMenu(null), 120)}
            className={`block max-h-[40vh] w-full resize-none bg-transparent px-4 pt-3.5 pb-1 text-[14.5px] leading-[1.6] outline-none placeholder:text-faint disabled:opacity-60 ${
              hero ? 'min-h-[76px]' : 'min-h-[52px]'
            }`}
          />
          <div className="flex items-center gap-1 px-2.5 pt-1 pb-2.5">
            <ModeMenu mode={mode} onChange={(next) => void setMode(next)} />
            <button
              type="button"
              data-testid="net-toggle"
              title={noNet ? `${t('composer.noNet')} · ${t('composer.noNetHint')}` : t('composer.net')}
              onClick={() => void toggleNetwork()}
              className={`inline-flex h-7 w-7 shrink-0 items-center justify-center rounded-full ${noNet ? 'bg-warning-soft text-warning' : 'text-muted hover:bg-hover hover:text-fg'}`}
            >
              {noNet ? <GlobeLock size={14} /> : <Globe size={14} />}
            </button>
            <ModelMenu profile={profile} model={view?.summary.model ?? ''} />
            <button
              type="button"
              title="@"
              onClick={() => {
                const element = input.current;
                if (!element) return;
                const caret = element.selectionStart;
                const prefix = caret > 0 && !/\s/.test(text[caret - 1]) ? ' @' : '@';
                const next = text.slice(0, caret) + prefix + text.slice(caret);
                update(next, caret + prefix.length);
                requestAnimationFrame(() => {
                  element.focus();
                  element.setSelectionRange(caret + prefix.length, caret + prefix.length);
                });
              }}
              className="inline-flex h-7 w-7 shrink-0 items-center justify-center rounded-full text-muted hover:bg-hover hover:text-fg @max-md:hidden"
            >
              <AtSign size={14} />
            </button>
            <button
              type="button"
              title={t('composer.attach')}
              aria-label={t('composer.attach')}
              data-testid="attach"
              disabled={!enabled}
              onClick={() => picker.current?.click()}
              className="inline-flex h-7 w-7 shrink-0 items-center justify-center rounded-full text-muted hover:bg-hover hover:text-fg disabled:opacity-50"
            >
              <Paperclip size={14} />
            </button>
            <input
              ref={picker}
              type="file"
              multiple
              hidden
              data-testid="attach-input"
              onChange={(event) => {
                attach(Array.from(event.target.files ?? []).slice(0, 8));
                event.target.value = '';
              }}
            />
            <button
              type="button"
              title={`${t('discussion.hint')} (${SHORTCUTS.discuss})`}
              aria-pressed={!!table}
              data-testid="discuss"
              data-tour="discuss"
              disabled={!enabled}
              onClick={() => openTable(true)}
              className={`inline-flex h-7 shrink-0 items-center gap-1.5 rounded-full px-2.5 text-[12.5px] font-medium whitespace-nowrap disabled:opacity-50 ${
                table ? 'bg-accent text-accent-fg' : 'bg-accent-soft text-accent hover:brightness-97'
              }`}
            >
              <MessagesSquare size={13} />
              <span className="@max-md:hidden">{t('discussion.button')}</span>
            </button>
            <div className="ml-auto flex shrink-0 items-center gap-2">
              {view && (
                <span
                  className="flex items-center gap-1.5 text-xs text-faint"
                  data-testid="context"
                  title={
                    usage
                      ? `${percent >= 0 ? t('composer.context', { percent }) : t('composer.contextUnknown')}\n${t('composer.usage', {
                          turn: formatTokens(usage.turn.total),
                          session: formatTokens(usage.session.total),
                        })}${usage.cost_label ? ` · ${usage.cost_label}` : ''}`
                      : ''
                  }
                >
                  {percent >= 0 && <ContextRing percent={percent} />}
                  <span className="@max-md:hidden">{percent >= 0 ? `${percent}%` : ''}</span>
                </span>
              )}
              {running && (
                <button
                  type="button"
                  data-testid="stop"
                  title={t('composer.stop')}
                  aria-label={t('composer.stop')}
                  onClick={() => void cancel()}
                  className="inline-flex h-8 w-8 items-center justify-center rounded-full bg-fg text-bg hover:opacity-85"
                >
                  <Square size={12} fill="currentColor" />
                </button>
              )}
              {(!running || text.trim() || images.length > 0) && (
                <button
                  type="button"
                  data-testid="send"
                  title={t('composer.send')}
                  aria-label={t('composer.send')}
                  disabled={!enabled || sending || (!text.trim() && images.length === 0) || (!!table && !enough)}
                  onClick={() => void submit()}
                  className="inline-flex h-8 w-8 items-center justify-center rounded-full bg-accent text-accent-fg hover:opacity-90 disabled:bg-subtle disabled:text-faint"
                >
                  <ArrowUp size={16} />
                </button>
              )}
            </div>
          </div>
        </div>
      </div>
    </div>
  );
}
