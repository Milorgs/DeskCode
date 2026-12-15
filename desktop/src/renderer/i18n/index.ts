import { en } from './en';
import { zh, type MessageKey } from './zh';

export type Lang = 'zh' | 'en';
export type { MessageKey };

const tables: Record<Lang, Record<MessageKey, string>> = { zh, en };

export function resolveLang(setting: 'system' | 'zh' | 'en', system: string): Lang {
  if (setting === 'zh' || setting === 'en') return setting;
  return system.toLowerCase().startsWith('zh') ? 'zh' : 'en';
}

/**
 * Fills {name} placeholders. English plurals use {name:one|other}, which
 * picks the first form when vars[name] is 1 ("{count} {count:file|files}").
 */
export function translate(lang: Lang, key: MessageKey, vars?: Record<string, string | number>): string {
  const template = tables[lang][key] ?? zh[key] ?? key;
  if (!vars) return template;
  return template
    .replace(/\{(\w+):([^|{}]*)\|([^{}]*)\}/g, (match, name: string, one: string, other: string) =>
      name in vars ? (Number(vars[name]) === 1 ? one : other) : match,
    )
    .replace(/\{(\w+)\}/g, (match, name: string) => (name in vars ? String(vars[name]) : match));
}

export type Translate = (key: MessageKey, vars?: Record<string, string | number>) => string;
