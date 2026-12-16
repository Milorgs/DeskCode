import path from 'node:path';
import { describe, expect, it, vi } from 'vitest';

vi.mock('electron', () => ({ app: { getAppPath: () => '/nowhere' }, net: {} }));
vi.mock('original-fs', async () => ({ default: (await import('node:fs')).default }));

const { compareVersions } = await import('../../../src/main/update');
const { pathFrom } = await import('../../../src/main/shell-path');
const { pickShell } = await import('../../../src/main/pty');

describe('versions', () => {
  it('compare by number, not by letter', () => {
    expect(compareVersions('2.10.0', '2.9.1')).toBe(1);
    expect(compareVersions('v2.0.0', '2.0.0')).toBe(0);
    expect(compareVersions('2.0', '2.0.1')).toBe(-1);
  });
});

describe('the PATH of a login shell', () => {
  it('is what stands between the marks, whatever the startup files print', () => {
    const mark = '__DESKCODE_PATH__';
    expect(pathFrom(`welcome!\n${mark}/opt/homebrew/bin:/usr/bin${mark}bye`)).toBe('/opt/homebrew/bin:/usr/bin');
    expect(pathFrom('nothing of the kind')).toBe('');
    expect(pathFrom(`${mark}${mark}`)).toBe('');
  });
});

describe('the shell of a terminal on Windows', () => {
  const env = { SystemRoot: 'C:\\Windows', ProgramFiles: 'C:\\Program Files', ComSpec: 'C:\\Windows\\System32\\cmd.exe' };
  it('is PowerShell 7, then the one Windows has, then cmd', () => {
    const seven = path.win32.join('C:\\Program Files', 'PowerShell', '7', 'pwsh.exe');
    expect(pickShell(env, () => true, undefined, 'win32')).toBe(seven);
    expect(pickShell(env, (file) => file !== seven, undefined, 'win32')).toMatch(/v1\.0\\powershell\.exe$/);
    expect(pickShell(env, () => false, undefined, 'win32')).toBe(env.ComSpec);
  });
});

describe('paths', () => {
  it('writes Windows folders the way desk does', async () => {
    const { plainPath } = await import('../../../src/main/settings');
    expect(plainPath('C:\\Users\\ada\\my project', 'win32')).toBe('C:/Users/ada/my project');
    expect(plainPath('/home/ada/a\\b', 'linux')).toBe('/home/ada/a\\b');
  });
});
