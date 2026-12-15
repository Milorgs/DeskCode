import { describe, expect, it } from 'vitest';
import { en } from '../../src/renderer/i18n/en';
import { zh } from '../../src/renderer/i18n/zh';
import { translate } from '../../src/renderer/i18n';
import { aroundMark, dayPart, initial, MARK } from '../../src/renderer/lib/greeting';

describe('dayPart', () => {
  it('divides the day as greetings do', () => {
    const parts = Array.from({ length: 24 }, (_, hour) => dayPart(hour));
    expect(parts.slice(0, 5)).toEqual(Array(5).fill('night'));
    expect(parts.slice(5, 9)).toEqual(Array(4).fill('morning'));
    expect(parts.slice(9, 12)).toEqual(Array(3).fill('forenoon'));
    expect(parts.slice(12, 14)).toEqual(Array(2).fill('noon'));
    expect(parts.slice(14, 18)).toEqual(Array(4).fill('afternoon'));
    expect(parts.slice(18, 23)).toEqual(Array(5).fill('evening'));
    expect(parts[23]).toBe('night');
  });

  it('has a greeting for every part in both languages', () => {
    for (let hour = 0; hour < 24; hour++) {
      const key = `start.greeting.${dayPart(hour)}` as const;
      expect(zh[key]).toBeTruthy();
      expect(en[key]).toBeTruthy();
    }
    expect(translate('zh', 'start.hello', { greeting: zh['start.greeting.evening'], name: 'ada' })).toBe('晚上好，ada');
    expect(translate('en', 'start.hello', { greeting: en['start.greeting.morning'], name: 'ada' })).toBe('Good morning, ada');
  });
});

describe('initial', () => {
  it('takes the first letter, upper-cased', () => {
    expect(initial('grace')).toBe('G');
    expect(initial('  ada ')).toBe('A');
    expect(initial('张三')).toBe('张');
    // A letter outside the basic plane stays whole.
    expect(initial('𝒜lice')).toBe('𝒜');
    expect(initial('')).toBe('');
  });
});

describe('aroundMark', () => {
  it('cuts a translated sentence where the control goes', () => {
    expect(aroundMark(translate('zh', 'empty.title', { name: MARK }))).toEqual(['想在 ', ' 里做什么？']);
    expect(aroundMark(translate('en', 'empty.title', { name: MARK }))).toEqual(['What should we do in ', '?']);
    expect(aroundMark('no mark')).toEqual(['no mark', '']);
  });
});
