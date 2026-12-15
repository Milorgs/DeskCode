import { describe, expect, it } from 'vitest';
import { formatWindow, parseWindow, suggestName } from '../../src/renderer/lib/models';

describe('model form helpers', () => {
  it('suggests free names the way the terminal does', () => {
    expect(suggestName('deepseek', [])).toBe('deepseek');
    expect(suggestName('deepseek', ['deepseek', 'deepseek-2'])).toBe('deepseek-3');
    expect(suggestName('openai', [])).toBe('model-1');
    expect(suggestName('anthropic', ['model-1'])).toBe('model-2');
    expect(suggestName('', ['model-1', 'model-2'])).toBe('model-3');
  });

  it('reads context windows', () => {
    expect(parseWindow('')).toBeNull();
    expect(parseWindow('0')).toBeNull();
    expect(parseWindow('200K')).toBe(200_000);
    expect(parseWindow('1m')).toBe(1_000_000);
    expect(parseWindow(' 128,000 ')).toBe(128_000);
    expect(parseWindow('1.5M')).toBe(1_500_000);
    expect(parseWindow('lots')).toBeUndefined();
    expect(parseWindow('9999999999')).toBeUndefined();
    expect(formatWindow(200_000)).toBe('200K');
    expect(formatWindow(1_000_000)).toBe('1M');
    expect(formatWindow(131_072)).toBe('131072');
  });
});
